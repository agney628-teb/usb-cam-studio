package com.usbcamstudio.app

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Binder
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.util.Log
import android.view.Surface

/**
 * Visible Foreground Service hosting the USB TCP server & Camera2 encoder.
 * Never activates the camera secretly — always displays a persistent notification.
 * Runs telemetry and camera start/stop strictly off the Android main thread.
 */
class CameraStreamService : Service() {

    interface StatusListener {
        fun onStatusChanged(usbConnected: Boolean, streaming: Boolean, message: String, batteryPct: Int, tempC: Float)
    }

    inner class LocalBinder : Binder() {
        fun getService(): CameraStreamService = this@CameraStreamService
    }

    private val binder = LocalBinder()
    private val mainHandler = Handler(Looper.getMainLooper())
    private var workerThread: HandlerThread? = null
    private var workerHandler: Handler? = null

    private var encoder: CameraEncoder? = null
    private var server: StreamServer? = null
    private var wakeLock: PowerManager.WakeLock? = null

    var listener: StatusListener? = null
    @Volatile var isUsbConnected: Boolean = false; private set
    @Volatile var isStreaming: Boolean = false; private set
    @Volatile var lastStatus: String = "Waiting for USB connection..."

    private val telemetryRunnable = object : Runnable {
        override fun run() {
            pushTelemetry()
            workerHandler?.postDelayed(this, 1000L)
        }
    }

    override fun onCreate() {
        super.onCreate()
        createNotificationChannel()
        startForeground(NOTIF_ID, buildNotification("Ready — Waiting for Windows PC via USB"))

        workerThread = HandlerThread("UsbCamWorker").apply { start() }
        workerHandler = Handler(workerThread!!.looper)

        val pm = getSystemService(POWER_SERVICE) as PowerManager
        wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "UsbCamStudio::StreamLock").apply {
            setReferenceCounted(false)
            acquire(6 * 60 * 60 * 1000L)
        }

        encoder = CameraEncoder(
            context = this,
            onEncodedPacket = { data, tsUs, flags -> server?.sendVideoPacket(data, tsUs, flags) },
            onError = { msg ->
                Log.e(TAG, "Encoder error: $msg")
                isStreaming = false
                notifyUi("Error: $msg")
                workerHandler?.post { server?.sendError(msg) }
            }
        )

        server = StreamServer(
            port = Protocol.DEFAULT_PORT,
            onClientChanged = { connected ->
                isUsbConnected = connected
                if (!connected) isStreaming = false
                val msg = if (connected) "Connected to Windows via USB" else "Waiting for USB connection..."
                updateNotification(msg)
                notifyUi(msg)
            },
            onStartStream = { req ->
                workerHandler?.post {
                    isStreaming = true
                    encoder?.start(req)
                    val msg = "Streaming ${req.width}x${req.height} @ ${req.fps} FPS"
                    updateNotification(msg)
                    notifyUi(msg)
                }
            },
            onStopStream = {
                workerHandler?.post {
                    isStreaming = false
                    encoder?.stop()
                    val msg = if (isUsbConnected) "Connected — Camera paused" else "Waiting for USB connection..."
                    updateNotification(msg)
                    notifyUi(msg)
                }
            },
            onControl = { id, value ->
                workerHandler?.post { encoder?.applyControl(id, value) }
            },
            onRequestKeyframe = {
                workerHandler?.post { encoder?.requestKeyframe() }
            },
            getHelloJson = {
                val (batt, temp) = readBatteryInfo()
                StreamServer.buildHelloJson(
                    encoder?.getSupportedResolutionsJson() ?: "[\"1280x720\"]",
                    batt, temp,
                    encoder?.maxZoomRatio ?: 1.0f,
                    encoder?.torchSupported ?: false
                )
            }
        )
        server?.start()
        workerHandler?.post(telemetryRunnable)
        Log.i(TAG, "CameraStreamService created")
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        return START_STICKY
    }

    override fun onBind(intent: Intent?): IBinder = binder

    override fun onDestroy() {
        workerHandler?.removeCallbacks(telemetryRunnable)
        isStreaming = false
        encoder?.stop()
        server?.stop()
        workerThread?.quitSafely()
        try { workerThread?.join(400) } catch (_: Exception) {}
        workerThread = null
        workerHandler = null
        try { wakeLock?.release() } catch (_: Exception) {}
        super.onDestroy()
    }

    fun setPreviewSurface(surface: Surface?) {
        encoder?.setLocalPreviewSurface(surface)
    }

    fun startLocalStream(width: Int, height: Int, fps: Int, facing: Int) {
        workerHandler?.post {
            val req = Protocol.StartStreamRequest(
                width = width, height = height, fps = fps, codec = 1,
                cameraFacing = facing, perfMode = Protocol.PERF_ULTRA_LOW_LATENCY,
                bitrateBps = if (width >= 1920) 10_000_000 else if (width >= 1280) 6_000_000 else 3_000_000,
                keyframeSec = 1
            )
            isStreaming = true
            encoder?.start(req)
            updateNotification("Streaming ${width}x${height} @ ${fps} FPS")
            notifyUi("Streaming ${width}x${height} @ ${fps} FPS")
        }
    }

    fun stopLocalStream() {
        workerHandler?.post {
            isStreaming = false
            encoder?.stop()
            updateNotification("Camera stopped")
            notifyUi("Camera stopped")
        }
    }

    fun switchCamera() {
        workerHandler?.post {
            val next = if (encoder?.currentFacing == Protocol.CAMERA_BACK) Protocol.CAMERA_FRONT else Protocol.CAMERA_BACK
            encoder?.applyControl(Protocol.CTRL_SWITCH_CAMERA, next)
        }
    }

    private fun readBatteryInfo(): Pair<Int, Int> {
        val intent = registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        val level = intent?.getIntExtra(BatteryManager.EXTRA_LEVEL, -1) ?: -1
        val scale = intent?.getIntExtra(BatteryManager.EXTRA_SCALE, 100) ?: 100
        val pct = if (level >= 0 && scale > 0) (level * 100) / scale else 0
        val tempTenths = intent?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0) ?: 0
        return Pair(pct, tempTenths)
    }

    // Runs strictly on workerThread (never main thread!)
    private fun pushTelemetry() {
        val (batt, tempTenths) = readBatteryInfo()
        val thermal = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            (getSystemService(POWER_SERVICE) as PowerManager).currentThermalStatus
        } else 0

        if (isUsbConnected) {
            val enc = encoder
            val payload = Protocol.encodeTelemetry(
                batteryPercent = batt,
                thermalStatus = thermal,
                batteryTempTenthsC = tempTenths,
                zoomHundredths = ((enc?.currentZoomRatio ?: 1.0f) * 100).toInt(),
                maxZoomHundredths = ((enc?.maxZoomRatio ?: 1.0f) * 100).toInt(),
                cameraFacing = enc?.currentFacing ?: Protocol.CAMERA_BACK,
                capabilitiesFlags = enc?.getCapabilitiesFlags() ?: 0,
                droppedFrames = enc?.droppedFrames?.get() ?: 0,
                encodedFpsTenths = enc?.encodedFpsTenths?.get() ?: 0,
                actualBitrateBps = enc?.actualBitrateBps?.get() ?: 0
            )
            server?.sendTelemetry(payload)
        }
        notifyUi(lastStatus)
    }

    private fun notifyUi(msg: String) {
        lastStatus = msg
        val (batt, tempTenths) = readBatteryInfo()
        mainHandler.post {
            listener?.onStatusChanged(isUsbConnected, isStreaming, msg, batt, tempTenths / 10.0f)
        }
    }

    private fun createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val ch = NotificationChannel(
                CHANNEL_ID, "USB Cam Studio Streaming", NotificationManager.IMPORTANCE_LOW
            ).apply {
                description = "Shows when USB Cam Studio is using the camera"
            }
            val nm = getSystemService(NotificationManager::class.java)
            nm.createNotificationChannel(ch)
        }
    }

    private fun buildNotification(text: String): Notification {
        val intent = Intent(this, MainActivity::class.java)
        val pi = PendingIntent.getActivity(
            this, 0, intent,
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        val builder = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            Notification.Builder(this, CHANNEL_ID)
        } else {
            @Suppress("DEPRECATION")
            Notification.Builder(this)
        }
        return builder
            .setContentTitle("USB Cam Studio")
            .setContentText(text)
            .setSmallIcon(android.R.drawable.presence_video_online)
            .setContentIntent(pi)
            .setOngoing(true)
            .build()
    }

    private fun updateNotification(text: String) {
        val nm = getSystemService(NotificationManager::class.java)
        nm.notify(NOTIF_ID, buildNotification(text))
    }

    companion object {
        private const val TAG = "UsbCamStudio"
        const val CHANNEL_ID = "usb_cam_studio_channel"
        const val NOTIF_ID = 1001
    }
}
