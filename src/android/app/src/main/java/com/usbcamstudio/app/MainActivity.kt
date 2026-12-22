package com.usbcamstudio.app

import android.Manifest
import android.app.Activity
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.os.IBinder
import android.view.View
import android.view.WindowManager
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast

/**
 * Minimal, low-overhead companion UI for USB Cam Studio.
 * Displays USB status, camera permissions, Start/Stop, lens switching,
 * resolution/FPS selection, battery/temperature warnings, and optional screen dimming.
 */
class MainActivity : Activity(), CameraStreamService.StatusListener {

    private var service: CameraStreamService? = null
    private var bound = false
    private var facing = Protocol.CAMERA_BACK

    private lateinit var tvStatus: TextView
    private lateinit var tvUsbBadge: TextView
    private lateinit var tvDeviceInfo: TextView
    private lateinit var tvBatteryTemp: TextView
    private lateinit var tvWarning: TextView
    private lateinit var btnStartStop: Button
    private lateinit var btnSwitchCam: Button
    private lateinit var spinnerRes: Spinner
    private lateinit var spinnerFps: Spinner
    private lateinit var cbDimScreen: CheckBox
    private lateinit var dimOverlay: View

    private val connection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, binder: IBinder?) {
            val svc = (binder as CameraStreamService.LocalBinder).getService()
            service = svc
            svc.listener = this@MainActivity
            bound = true
            onStatusChanged(svc.isUsbConnected, svc.isStreaming, svc.lastStatus, 0, 0f)
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            service?.listener = null
            service = null
            bound = false
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(R.layout.activity_main)

        tvStatus = findViewById(R.id.tvStatus)
        tvUsbBadge = findViewById(R.id.tvUsbBadge)
        tvDeviceInfo = findViewById(R.id.tvDeviceInfo)
        tvBatteryTemp = findViewById(R.id.tvBatteryTemp)
        tvWarning = findViewById(R.id.tvWarning)
        btnStartStop = findViewById(R.id.btnStartStop)
        btnSwitchCam = findViewById(R.id.btnSwitchCam)
        spinnerRes = findViewById(R.id.spinnerRes)
        spinnerFps = findViewById(R.id.spinnerFps)
        cbDimScreen = findViewById(R.id.cbDimScreen)
        dimOverlay = findViewById(R.id.dimOverlay)

        tvDeviceInfo.text = "${Build.MANUFACTURER} ${Build.MODEL}  •  Android ${Build.VERSION.RELEASE} (Port ${Protocol.DEFAULT_PORT})"

        spinnerRes.adapter = ArrayAdapter(
            this, android.R.layout.simple_spinner_dropdown_item,
            listOf("1280 × 720", "1920 × 1080", "640 × 480")
        )
        spinnerFps.adapter = ArrayAdapter(
            this, android.R.layout.simple_spinner_dropdown_item,
            listOf("30 FPS", "60 FPS", "24 FPS")
        )

        btnStartStop.setOnClickListener {
            if (!hasCameraPermission()) {
                requestNeededPermissions()
                return@setOnClickListener
            }
            val svc = service ?: return@setOnClickListener
            if (svc.isStreaming) {
                svc.stopLocalStream()
            } else {
                val (w, h) = when (spinnerRes.selectedItemPosition) {
                    1 -> Pair(1920, 1080)
                    2 -> Pair(640, 480)
                    else -> Pair(1280, 720)
                }
                val fps = when (spinnerFps.selectedItemPosition) {
                    1 -> 60
                    2 -> 24
                    else -> 30
                }
                svc.startLocalStream(w, h, fps, facing)
            }
        }

        btnSwitchCam.setOnClickListener {
            facing = if (facing == Protocol.CAMERA_BACK) Protocol.CAMERA_FRONT else Protocol.CAMERA_BACK
            btnSwitchCam.text = if (facing == Protocol.CAMERA_BACK) "Camera: Rear" else "Camera: Front"
            service?.switchCamera()
        }

        cbDimScreen.setOnCheckedChangeListener { _, checked ->
            applyScreenDim(checked)
        }
        dimOverlay.setOnClickListener {
            cbDimScreen.isChecked = false
            applyScreenDim(false)
        }

        if (hasCameraPermission()) {
            startAndBindService()
        } else {
            requestNeededPermissions()
        }
    }

    override fun onDestroy() {
        if (bound) {
            service?.listener = null
            unbindService(connection)
            bound = false
        }
        super.onDestroy()
    }

    private fun hasCameraPermission(): Boolean {
        return checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED
    }

    private fun requestNeededPermissions() {
        val perms = mutableListOf(Manifest.permission.CAMERA)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            perms.add(Manifest.permission.POST_NOTIFICATIONS)
        }
        requestPermissions(perms.toTypedArray(), REQ_PERMISSIONS)
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_PERMISSIONS) {
            if (hasCameraPermission()) {
                startAndBindService()
            } else {
                Toast.makeText(this, "Camera permission is required for USB Cam Studio.", Toast.LENGTH_LONG).show()
                tvStatus.text = "Camera permission denied — tap Start Camera to retry."
            }
        }
    }

    private fun startAndBindService() {
        val intent = Intent(this, CameraStreamService::class.java)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(intent)
        } else {
            startService(intent)
        }
        bindService(intent, connection, Context.BIND_AUTO_CREATE)
    }

    private fun applyScreenDim(dim: Boolean) {
        val lp = window.attributes
        lp.screenBrightness = if (dim) 0.02f else WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
        window.attributes = lp
        dimOverlay.visibility = if (dim) View.VISIBLE else View.GONE
    }

    override fun onStatusChanged(usbConnected: Boolean, streaming: Boolean, message: String, batteryPct: Int, tempC: Float) {
        tvStatus.text = message
        if (usbConnected) {
            tvUsbBadge.text = "● USB CONNECTED"
            tvUsbBadge.setTextColor(getColor(R.color.status_connected))
        } else {
            tvUsbBadge.text = "● WAITING FOR USB"
            tvUsbBadge.setTextColor(getColor(R.color.text_muted))
        }

        btnStartStop.text = if (streaming) "Stop Camera" else "Start Camera"
        btnStartStop.backgroundTintList = android.content.res.ColorStateList.valueOf(
            getColor(if (streaming) R.color.danger else R.color.accent)
        )

        if (batteryPct > 0) {
            tvBatteryTemp.text = String.format("Battery: %d%%  •  Temp: %.1f °C", batteryPct, tempC)
            when {
                tempC >= 43.0f -> {
                    tvWarning.text = "⚠ High temperature (${String.format("%.1f", tempC)} °C) — consider lowering FPS or resolution."
                    tvWarning.visibility = View.VISIBLE
                }
                batteryPct <= 15 -> {
                    tvWarning.text = "⚠ Low battery ($batteryPct%) — ensure USB cable is supplying charge."
                    tvWarning.visibility = View.VISIBLE
                }
                else -> tvWarning.visibility = View.GONE
            }
        }
    }

    companion object {
        private const val REQ_PERMISSIONS = 101
    }
}
