package com.usbcamstudio.app

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Rect
import android.hardware.camera2.*
import android.hardware.camera2.params.StreamConfigurationMap
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.util.Range
import android.util.Size
import android.view.Surface
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.abs

/**
 * Hardware-accelerated zero-copy Camera2 -> MediaCodec Surface -> Annex-B H.264 encoder.
 * Prioritizes ultra-low latency: disables B-frames, real-time priority, immediate IDR/CSD.
 */
class CameraEncoder(
    private val context: Context,
    private val onEncodedPacket: (data: ByteArray, timestampUs: Long, flags: Short) -> Unit,
    private val onError: (String) -> Unit
) {
    private val cameraManager = context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
    private var bgThread: HandlerThread? = null
    private var bgHandler: Handler? = null
    private var drainThread: Thread? = null

    private var cameraDevice: CameraDevice? = null
    private var captureSession: CameraCaptureSession? = null
    private var previewBuilder: CaptureRequest.Builder? = null
    private var mediaCodec: MediaCodec? = null
    private var inputSurface: Surface? = null
    private var previewSurface: Surface? = null

    private val running = AtomicBoolean(false)
    private var currentConfig = Protocol.StartStreamRequest(1280, 720, 30, 1, Protocol.CAMERA_BACK, 0, 6_000_000, 1)
    private var activeCameraId: String? = null
    private var activeCharacteristics: CameraCharacteristics? = null

    // Live control state
    var currentFacing: Int = Protocol.CAMERA_BACK; private set
    var maxZoomRatio: Float = 1.0f; private set
    var currentZoomRatio: Float = 1.0f; private set
    var torchSupported: Boolean = false; private set
    var manualFocusSupported: Boolean = false; private set
    var minFocusDistance: Float = 0.0f; private set
    var exposureRange: Range<Int> = Range(0, 0); private set
    private var autofocusEnabled: Boolean = true
    private var manualFocusNormalized: Float = 0.5f
    private var exposureComp: Int = 0
    private var awbMode: Int = CaptureRequest.CONTROL_AWB_MODE_AUTO
    private var torchEnabled: Boolean = false

    // Measured encoder stats
    val encodedFpsTenths = AtomicInteger(0)
    val actualBitrateBps = AtomicInteger(0)
    val droppedFrames = AtomicInteger(0)
    private val bytesInWindow = AtomicLong(0)
    private val framesInWindow = AtomicInteger(0)
    private var lastStatTickMs = 0L

    private var cachedConfigNal: ByteArray? = null

    fun setLocalPreviewSurface(surface: Surface?) {
        previewSurface = surface
    }

    fun start(config: Protocol.StartStreamRequest) {
        stop()
        currentConfig = config
        currentFacing = config.cameraFacing
        running.set(true)

        bgThread = HandlerThread("UsbCamCamera2").apply { start() }
        bgHandler = Handler(bgThread!!.looper)

        try {
            val camId = chooseCameraId(config.cameraFacing)
            if (camId == null) {
                onError("No matching camera found on this Android device.")
                stop()
                return
            }
            activeCameraId = camId
            activeCharacteristics = cameraManager.getCameraCharacteristics(camId)
            inspectCapabilities(activeCharacteristics!!)

            val size = chooseBestSize(activeCharacteristics!!, config.width, config.height)
            setupEncoder(size.width, size.height, config.fps, config.bitrateBps, config.keyframeSec, config.perfMode)
            openCamera(camId, config.fps)
        } catch (e: Exception) {
            onError("Failed to start camera: ${e.message}")
            stop()
        }
    }

    fun stop() {
        running.set(false)
        try { captureSession?.stopRepeating() } catch (_: Exception) {}
        try { captureSession?.close() } catch (_: Exception) {}
        captureSession = null
        try { cameraDevice?.close() } catch (_: Exception) {}
        cameraDevice = null
        previewBuilder = null

        try {
            mediaCodec?.signalEndOfInputStream()
        } catch (_: Exception) {}

        drainThread?.join(600)
        drainThread = null

        try { mediaCodec?.stop() } catch (_: Exception) {}
        try { mediaCodec?.release() } catch (_: Exception) {}
        mediaCodec = null
        try { inputSurface?.release() } catch (_: Exception) {}
        inputSurface = null

        bgThread?.quitSafely()
        try { bgThread?.join(400) } catch (_: Exception) {}
        bgThread = null
        bgHandler = null
        cachedConfigNal = null
        encodedFpsTenths.set(0)
        actualBitrateBps.set(0)
    }

    fun getCapabilitiesFlags(): Int {
        var flags = 0
        if (torchSupported) flags = flags or 1
        if (manualFocusSupported) flags = flags or 2
        flags = flags or 4 // AF supported
        return flags
    }

    fun getSupportedResolutionsJson(): String {
        val list = mutableListOf<String>()
        try {
            val id = chooseCameraId(Protocol.CAMERA_BACK) ?: cameraManager.cameraIdList.firstOrNull()
            if (id != null) {
                val chars = cameraManager.getCameraCharacteristics(id)
                val map = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
                val sizes = map?.getOutputSizes(MediaCodec::class.java) ?: emptyArray()
                for (s in sizes) {
                    if ((s.width == 640 && s.height == 480) ||
                        (s.width == 1280 && s.height == 720) ||
                        (s.width == 1920 && s.height == 1080)
                    ) {
                        list.add("\"${s.width}x${s.height}\"")
                    }
                }
            }
        } catch (_: Exception) {}
        if (list.isEmpty()) list.addAll(listOf("\"640x480\"", "\"1280x720\"", "\"1920x1080\""))
        return "[${list.distinct().joinToString(",")}]"
    }

    fun requestKeyframe() {
        try {
            val b = Bundle().apply { putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0) }
            mediaCodec?.setParameters(b)
        } catch (_: Exception) {}
    }

    fun applyControl(controlId: Int, value: Int) {
        when (controlId) {
            Protocol.CTRL_SWITCH_CAMERA -> {
                val target = if (value == 1) Protocol.CAMERA_FRONT else Protocol.CAMERA_BACK
                if (target != currentFacing && running.get()) {
                    start(currentConfig.copy(cameraFacing = target))
                }
            }
            Protocol.CTRL_AUTOFOCUS -> {
                autofocusEnabled = (value != 0)
                updateRepeatingRequest()
            }
            Protocol.CTRL_MANUAL_FOCUS -> {
                autofocusEnabled = false
                manualFocusNormalized = (value.coerceIn(0, 1000)) / 1000f
                updateRepeatingRequest()
            }
            Protocol.CTRL_EXPOSURE_COMP -> {
                exposureComp = value.coerceIn(exposureRange.lower, exposureRange.upper)
                updateRepeatingRequest()
            }
            Protocol.CTRL_WHITE_BALANCE -> {
                awbMode = when (value) {
                    1 -> CaptureRequest.CONTROL_AWB_MODE_INCANDESCENT
                    2 -> CaptureRequest.CONTROL_AWB_MODE_FLUORESCENT
                    3 -> CaptureRequest.CONTROL_AWB_MODE_DAYLIGHT
                    4 -> CaptureRequest.CONTROL_AWB_MODE_CLOUDY_DAYLIGHT
                    5 -> CaptureRequest.CONTROL_AWB_MODE_SHADE
                    else -> CaptureRequest.CONTROL_AWB_MODE_AUTO
                }
                updateRepeatingRequest()
            }
            Protocol.CTRL_ZOOM -> {
                val ratio = (value / 100f).coerceIn(1.0f, maxZoomRatio)
                currentZoomRatio = ratio
                updateRepeatingRequest()
            }
            Protocol.CTRL_FLASHLIGHT -> {
                torchEnabled = (value != 0) && torchSupported
                updateRepeatingRequest()
            }
            Protocol.CTRL_BITRATE -> {
                try {
                    val b = Bundle().apply {
                        putInt(MediaCodec.PARAMETER_KEY_VIDEO_BITRATE, value.coerceIn(500_000, 30_000_000))
                    }
                    mediaCodec?.setParameters(b)
                } catch (_: Exception) {}
            }
            Protocol.CTRL_TRIGGER_AF -> {
                triggerAutofocus()
            }
        }
    }

    private fun chooseCameraId(facing: Int): String? {
        val target = if (facing == Protocol.CAMERA_FRONT) {
            CameraCharacteristics.LENS_FACING_FRONT
        } else {
            CameraCharacteristics.LENS_FACING_BACK
        }
        return cameraManager.cameraIdList.firstOrNull { id ->
            cameraManager.getCameraCharacteristics(id).get(CameraCharacteristics.LENS_FACING) == target
        } ?: cameraManager.cameraIdList.firstOrNull()
    }

    private fun inspectCapabilities(chars: CameraCharacteristics) {
        torchSupported = chars.get(CameraCharacteristics.FLASH_INFO_AVAILABLE) == true
        minFocusDistance = chars.get(CameraCharacteristics.LENS_INFO_MINIMUM_FOCUS_DISTANCE) ?: 0f
        manualFocusSupported = minFocusDistance > 0f
        exposureRange = chars.get(CameraCharacteristics.CONTROL_AE_COMPENSATION_RANGE) ?: Range(0, 0)
        maxZoomRatio = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            chars.get(CameraCharacteristics.CONTROL_ZOOM_RATIO_RANGE)?.upper ?: 1.0f
        } else {
            chars.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM) ?: 1.0f
        }.coerceAtLeast(1.0f)
        currentZoomRatio = 1.0f
    }

    private fun chooseBestSize(chars: CameraCharacteristics, reqW: Int, reqH: Int): Size {
        val map: StreamConfigurationMap? = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)
        val sizes = map?.getOutputSizes(MediaCodec::class.java) ?: return Size(reqW, reqH)
        return sizes.minByOrNull { abs(it.width - reqW) + abs(it.height - reqH) } ?: Size(reqW, reqH)
    }

    private fun setupEncoder(width: Int, height: Int, fps: Int, bitrateBps: Int, keyframeSec: Int, perfMode: Int) {
        val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            setInteger(MediaFormat.KEY_BIT_RATE, bitrateBps.coerceIn(500_000, 30_000_000))
            setInteger(MediaFormat.KEY_FRAME_RATE, fps.coerceIn(15, 60))
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, keyframeSec.coerceIn(1, 5))
            setInteger(MediaFormat.KEY_OPERATING_RATE, fps)
            setInteger(MediaFormat.KEY_PRIORITY, 0) // real-time priority

            // CBR gives lowest queuing delay for live USB streaming
            val bitrateMode = if (perfMode == Protocol.PERF_HIGH_QUALITY) {
                MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR
            } else {
                MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_CBR
            }
            setInteger(MediaFormat.KEY_BITRATE_MODE, bitrateMode)

            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0) // disable B-frames!
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                setInteger(MediaFormat.KEY_LATENCY, 0) // zero encoder frame buffering
            }
            // Prefer baseline/constrained profile for zero reordering latency
            setInteger(MediaFormat.KEY_PROFILE, MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline)
        }

        val codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
        try {
            codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        } catch (e: Exception) {
            android.util.Log.w("UsbCamStudio", "Primary encoder config failed (${e.message}), retrying safe config")
            // Fallback without strict profile/operating_rate on older vendor encoders
            val safeFormat = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height).apply {
                setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
                setInteger(MediaFormat.KEY_BIT_RATE, bitrateBps.coerceIn(500_000, 20_000_000))
                setInteger(MediaFormat.KEY_FRAME_RATE, fps.coerceIn(15, 60))
                setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
            }
            codec.reset()
            codec.configure(safeFormat, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        }
        android.util.Log.i("UsbCamStudio", "MediaCodec configured: ${codec.name} ${width}x${height}@${fps} bitrate=$bitrateBps")

        inputSurface = codec.createInputSurface()
        codec.start()
        mediaCodec = codec
        lastStatTickMs = SystemClock.elapsedRealtime()
        bytesInWindow.set(0)
        framesInWindow.set(0)

        drainThread = Thread({ drainEncoderLoop() }, "UsbCamEncoderDrain").apply {
            priority = Thread.MAX_PRIORITY
            start()
        }
    }

    @SuppressLint("MissingPermission")
    private fun openCamera(cameraId: String, fps: Int) {
        cameraManager.openCamera(cameraId, object : CameraDevice.StateCallback() {
            override fun onOpened(camera: CameraDevice) {
                android.util.Log.i("UsbCamStudio", "Camera opened: ${camera.id}")
                cameraDevice = camera
                createCaptureSession(camera, fps)
            }

            override fun onDisconnected(camera: CameraDevice) {
                camera.close()
                cameraDevice = null
                onError("Camera was disconnected.")
            }

            override fun onError(camera: CameraDevice, error: Int) {
                camera.close()
                cameraDevice = null
                onError("Camera2 error code: $error")
            }
        }, bgHandler)
    }

    private fun createCaptureSession(camera: CameraDevice, fps: Int) {
        val encSurf = inputSurface ?: return
        val targets = mutableListOf(encSurf)
        previewSurface?.takeIf { it.isValid }?.let { targets.add(it) }

        val builder = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
            addTarget(encSurf)
            previewSurface?.takeIf { it.isValid }?.let { addTarget(it) }
            set(CaptureRequest.CONTROL_MODE, CaptureRequest.CONTROL_MODE_AUTO)
            set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, chooseFpsRange(fps))
        }
        previewBuilder = builder
        applyRequestControls(builder)

        @Suppress("DEPRECATION")
        camera.createCaptureSession(targets, object : CameraCaptureSession.StateCallback() {
            override fun onConfigured(session: CameraCaptureSession) {
                if (!running.get()) return
                captureSession = session
                try {
                    session.setRepeatingRequest(builder.build(), null, bgHandler)
                    android.util.Log.i("UsbCamStudio", "Camera2 repeating capture started")
                } catch (e: Exception) {
                    onError("Failed to start capture session: ${e.message}")
                }
            }

            override fun onConfigureFailed(session: CameraCaptureSession) {
                onError("Failed to configure Camera2 capture session.")
            }
        }, bgHandler)
    }

    private fun chooseFpsRange(targetFps: Int): Range<Int> {
        val ranges = activeCharacteristics?.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)
            ?: return Range(targetFps, targetFps)
        return ranges.firstOrNull { it.lower == targetFps && it.upper == targetFps }
            ?: ranges.filter { it.upper >= targetFps }.minByOrNull { abs(it.upper - targetFps) + abs(it.lower - targetFps) }
            ?: ranges.maxByOrNull { it.upper }
            ?: Range(targetFps, targetFps)
    }

    private fun applyRequestControls(builder: CaptureRequest.Builder) {
        if (autofocusEnabled) {
            builder.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
        } else if (manualFocusSupported) {
            builder.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_OFF)
            builder.set(CaptureRequest.LENS_FOCUS_DISTANCE, manualFocusNormalized * minFocusDistance)
        }
        builder.set(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, exposureComp)
        builder.set(CaptureRequest.CONTROL_AWB_MODE, awbMode)
        if (torchSupported) {
            builder.set(
                CaptureRequest.FLASH_MODE,
                if (torchEnabled) CaptureRequest.FLASH_MODE_TORCH else CaptureRequest.FLASH_MODE_OFF
            )
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            builder.set(CaptureRequest.CONTROL_ZOOM_RATIO, currentZoomRatio)
        } else {
            val activeRect = activeCharacteristics?.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
            if (activeRect != null && currentZoomRatio > 1.0f) {
                val cropW = (activeRect.width() / currentZoomRatio).toInt()
                val cropH = (activeRect.height() / currentZoomRatio).toInt()
                val dx = (activeRect.width() - cropW) / 2
                val dy = (activeRect.height() - cropH) / 2
                builder.set(CaptureRequest.SCALER_CROP_REGION, Rect(dx, dy, dx + cropW, dy + cropH))
            } else if (activeRect != null) {
                builder.set(CaptureRequest.SCALER_CROP_REGION, activeRect)
            }
        }
    }

    private fun updateRepeatingRequest() {
        val session = captureSession ?: return
        val builder = previewBuilder ?: return
        try {
            applyRequestControls(builder)
            session.setRepeatingRequest(builder.build(), null, bgHandler)
        } catch (_: Exception) {}
    }

    private fun triggerAutofocus() {
        val session = captureSession ?: return
        val builder = previewBuilder ?: return
        try {
            builder.set(CaptureRequest.CONTROL_AF_TRIGGER, CameraMetadata.CONTROL_AF_TRIGGER_START)
            session.capture(builder.build(), null, bgHandler)
            builder.set(CaptureRequest.CONTROL_AF_TRIGGER, CameraMetadata.CONTROL_AF_TRIGGER_IDLE)
        } catch (_: Exception) {}
    }

    private fun drainEncoderLoop() {
        val info = MediaCodec.BufferInfo()
        while (running.get()) {
            val codec = mediaCodec ?: break
            val outIndex = try {
                codec.dequeueOutputBuffer(info, 15_000)
            } catch (_: Exception) {
                break
            }
            when {
                outIndex >= 0 -> {
                    val outBuf = codec.getOutputBuffer(outIndex)
                    if (outBuf != null && info.size > 0) {
                        outBuf.position(info.offset)
                        outBuf.limit(info.offset + info.size)
                        val data = ByteArray(info.size)
                        outBuf.get(data)

                        val isConfig = (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0
                        val isKey = (info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0
                        val tsUs = SystemClock.elapsedRealtimeNanos() / 1000L

                        if (isConfig) {
                            cachedConfigNal = data
                            onEncodedPacket(data, tsUs, Protocol.FLAG_CODEC_CONFIG)
                        } else if (isKey) {
                            val csd = cachedConfigNal
                            val payload = if (csd != null) csd + data else data
                            onEncodedPacket(payload, tsUs, Protocol.FLAG_KEYFRAME)
                        } else {
                            onEncodedPacket(data, tsUs, Protocol.FLAG_NONE)
                        }

                        // Update real encoder telemetry
                        bytesInWindow.addAndGet(data.size.toLong())
                        if (!isConfig) framesInWindow.incrementAndGet()
                        val nowMs = SystemClock.elapsedRealtime()
                        val dt = nowMs - lastStatTickMs
                        if (dt >= 500L) {
                            encodedFpsTenths.set(((framesInWindow.getAndSet(0) * 10000L) / dt).toInt())
                            actualBitrateBps.set(((bytesInWindow.getAndSet(0) * 8000L) / dt).toInt())
                            lastStatTickMs = nowMs
                        }
                    }
                    codec.releaseOutputBuffer(outIndex, false)
                    if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break
                }
                outIndex == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    val fmt = codec.outputFormat
                    val csd0 = fmt.getByteBuffer("csd-0")
                    val csd1 = fmt.getByteBuffer("csd-1")
                    if (csd0 != null) {
                        val b0 = ByteArray(csd0.remaining()).also { csd0.get(it) }
                        val b1 = if (csd1 != null) ByteArray(csd1.remaining()).also { csd1.get(it) } else ByteArray(0)
                        val merged = b0 + b1
                        cachedConfigNal = merged
                        onEncodedPacket(merged, SystemClock.elapsedRealtimeNanos() / 1000L, Protocol.FLAG_CODEC_CONFIG)
                    }
                }
            }
        }
    }
}
