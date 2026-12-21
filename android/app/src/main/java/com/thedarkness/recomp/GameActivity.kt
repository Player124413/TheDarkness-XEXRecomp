package com.thedarkness.recomp

import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.widget.Button
import android.widget.FrameLayout
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import kotlin.math.abs

class GameActivity : AppCompatActivity(), SurfaceHolder.Callback, SensorEventListener {

    private lateinit var settingsStore: SettingsStore
    private lateinit var settings: AppSettings
    private lateinit var layoutStore: TouchLayoutStore
    private lateinit var surfaceView: SurfaceView
    private lateinit var touchView: TouchControlsView
    private lateinit var hudText: TextView

    private val handler = Handler(Looper.getMainLooper())
    private var sensorManager: SensorManager? = null
    private var gyroSensor: Sensor? = null
    private var powerManager: PowerManager? = null

    private var hwPadButtons = 0
    private var hwPadConnected = false
    private var lastGyroNs = 0L

    private val thermalListener = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
        PowerManager.OnThermalStatusChangedListener { status ->
            if (NativeBridge.loaded) NativeBridge.nativeOnThermalStatus(status)
        }
    } else null

    private val hudTick = object : Runnable {
        override fun run() {
            if (settings.hudMode > 0 && NativeBridge.loaded) {
                val t = NativeBridge.nativeGetTelemetry()
                if (t.size >= 10) {
                    val fps = t[0]
                    val low1 = t[1]
                    val ms = t[2]
                    val resPct = t[4].toInt()
                    val thermal = t[5].toInt()
                    val ramUsed = t[6].toInt()
                    val ramTot = t[7].toInt()
                    val adpf = if (t[9] > 0.5f) "ADPF" else "STD"
                    hudText.text = if (settings.hudMode == 1) {
                        if (fps > 0f && fps < 10f) {
                            String.format("%.1f FPS  ·  %d%%", fps, resPct)
                        } else {
                            String.format("%.0f FPS  ·  %d%%", fps, resPct)
                        }
                    } else {
                        String.format(
                            "%.1f FPS (1%% low: %.0f)  ·  %.2f ms\nDRS: %d%%  ·  RAM: %d/%d MB  ·  T%d  ·  %s",
                            fps, low1, ms, resPct, ramUsed, ramTot, thermal, adpf
                        )
                    }
                    hudText.setTextColor(
                        when {
                            fps >= 55f -> 0xFF2EB872.toInt()
                            fps >= 40f -> 0xFFE8A838.toInt()
                            else -> 0xFFFF5252.toInt()
                        }
                    )
                }
            }
            handler.postDelayed(this, 350L)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        settingsStore = SettingsStore(this)
        settings = settingsStore.load()
        layoutStore = TouchLayoutStore(this)
        NativeBridge.attachVibrator(this)

        if (NativeBridge.loaded) {
            val info = GpuDriverManager.getDriverById(this, settings.customDriverId)
            NativeBridge.nativeSetCustomDriver(info?.dirPath ?: "", info?.libraryName ?: "", settings.gpuTurbo)
            settingsStore.pushToNative(settings)
        }

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.BLACK)
        }

        surfaceView = SurfaceView(this).apply {
            holder.addCallback(this@GameActivity)
        }
        root.addView(surfaceView, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ))

        // Touch controls layer
        touchView = TouchControlsView(this).apply {
            layout = layoutStore.loadByName(settings.activeLayoutName)
            hapticsEnabled = settings.haptics
        }
        root.addView(touchView, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ))

        // Telemetry HUD overlay
        hudText = TextView(this).apply {
            typeface = Typeface.MONOSPACE
            textSize = 11.5f
            setBackgroundColor(0x880B0B10.toInt())
            setPadding(dp(8), dp(4), dp(8), dp(4))
            visibility = if (settings.hudMode > 0) View.VISIBLE else View.GONE
        }
        root.addView(hudText, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.TOP or Gravity.START
        ).apply {
            leftMargin = dp(10)
            topMargin = dp(8)
        })

        // Floating quick-menu button (top right)
        val menuBtn = Button(this).apply {
            text = "⋮"
            textSize = 18f
            setTextColor(Color.WHITE)
            setBackgroundColor(0x7714141E.toInt())
            setPadding(dp(10), dp(2), dp(10), dp(2))
            minWidth = 0
            minimumWidth = 0
            minHeight = 0
            minimumHeight = 0
            setOnClickListener { showQuickMenu() }
        }
        root.addView(menuBtn, FrameLayout.LayoutParams(
            dp(42), dp(36),
            Gravity.TOP or Gravity.END
        ).apply {
            rightMargin = dp(10)
            topMargin = dp(8)
        })

        setContentView(root)
        enableImmersive()

        sensorManager = getSystemService(Context.SENSOR_SERVICE) as? SensorManager
        gyroSensor = sensorManager?.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
        powerManager = getSystemService(Context.POWER_SERVICE) as? PowerManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q && thermalListener != null) {
            powerManager?.addThermalStatusListener(mainExecutor, thermalListener)
        }
    }

    private fun showQuickMenu() {
        val items = arrayOf(
            "Resume",
            "Edit Touch Controls",
            "Preset: Potato 60 (Max FPS)",
            "Preset: Performance 60",
            "Preset: Balanced 60",
            "Preset: Ultra 60",
            "HUD: Cycle (Off / FPS / Full)",
            "Toggle Gyro (${if (settings.gyroEnabled) "ON" else "OFF"})",
            "Return to Launcher"
        )
        AlertDialog.Builder(this)
            .setTitle("The Darkness · Quick Menu")
            .setItems(items) { _, which ->
                when (which) {
                    1 -> startActivity(Intent(this, TouchEditorActivity::class.java))
                    2 -> applyQuickPreset(PerfPreset.POTATO_60)
                    3 -> applyQuickPreset(PerfPreset.PERFORMANCE_60)
                    4 -> applyQuickPreset(PerfPreset.BALANCED_60)
                    5 -> applyQuickPreset(PerfPreset.ULTRA_60)
                    6 -> {
                        settings.hudMode = (settings.hudMode + 1) % 3
                        hudText.visibility = if (settings.hudMode > 0) View.VISIBLE else View.GONE
                        settingsStore.save(settings)
                    }
                    7 -> {
                        settings.gyroEnabled = !settings.gyroEnabled
                        settingsStore.save(settings)
                        updateGyroRegistration()
                    }
                    8 -> finish()
                }
            }
            .show()
    }

    private fun applyQuickPreset(preset: PerfPreset) {
        settingsStore.applyPreset(settings, preset)
        settingsStore.save(settings)
        settingsStore.pushToNative(settings)
    }

    override fun onResume() {
        super.onResume()
        settings = settingsStore.load()
        touchView.layout = layoutStore.loadByName(settings.activeLayoutName)
        touchView.hapticsEnabled = settings.haptics
        hudText.visibility = if (settings.hudMode > 0) View.VISIBLE else View.GONE
        settingsStore.pushToNative(settings)
        if (NativeBridge.loaded) NativeBridge.nativeOnResume()
        updateGyroRegistration()
        handler.post(hudTick)
        enableImmersive()
    }

    override fun onPause() {
        handler.removeCallbacks(hudTick)
        sensorManager?.unregisterListener(this)
        if (NativeBridge.loaded) NativeBridge.nativeOnPause()
        super.onPause()
    }

    override fun onDestroy() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q && thermalListener != null) {
            powerManager?.removeThermalStatusListener(thermalListener)
        }
        super.onDestroy()
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (NativeBridge.loaded) NativeBridge.nativeOnTrimMemory(level)
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        val f = holder.surfaceFrame
        if (NativeBridge.loaded) {
            NativeBridge.nativeSurfaceCreated(holder.surface, f.width(), f.height())
        }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        if (NativeBridge.loaded) NativeBridge.nativeSurfaceChanged(width, height)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        if (NativeBridge.loaded) NativeBridge.nativeSurfaceDestroyed()
    }

    private fun updateGyroRegistration() {
        sensorManager?.unregisterListener(this)
        lastGyroNs = 0L
        if (settings.gyroEnabled && gyroSensor != null) {
            sensorManager?.registerListener(this, gyroSensor, SensorManager.SENSOR_DELAY_GAME)
        }
    }

    override fun onSensorChanged(event: SensorEvent) {
        if (event.sensor.type != Sensor.TYPE_GYROSCOPE || !NativeBridge.loaded) return
        if (lastGyroNs != 0L) {
            val dt = (event.timestamp - lastGyroNs) / 1_000_000_000f
            if (dt in 0.0001f..0.1f) {
                // Landscape gyro mapping: pitch -> dy, yaw -> dx
                val dx = -event.values[0] * dt * 120f
                val dy = event.values[1] * dt * 120f
                if (abs(dx) > 0.05f || abs(dy) > 0.05f) {
                    NativeBridge.nativeAddGyroDelta(dx, dy)
                }
            }
        }
        lastGyroNs = event.timestamp
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}

    // Hardware Bluetooth / USB Gamepad support (Xbox, DualSense, DS4, Switch Pro, Backbone, GameSir)
    private fun isGamepad(device: InputDevice?): Boolean {
        val src = device?.sources ?: return false
        return (src and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (src and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (keyCode == KeyEvent.KEYCODE_BACK && !isGamepad(event.device)) {
            showQuickMenu()
            return true
        }
        val bit = keyToPadMask(keyCode)
        if (bit != 0 && isGamepad(event.device)) {
            hwPadButtons = hwPadButtons or bit
            onHardwarePadActive()
            pushHwPad(0, 0, 0f, 0f, 0f, 0f)
            return true
        }
        return super.onKeyDown(keyCode, event)
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        val bit = keyToPadMask(keyCode)
        if (bit != 0 && isGamepad(event.device)) {
            hwPadButtons = hwPadButtons and bit.inv()
            pushHwPad(0, 0, 0f, 0f, 0f, 0f)
            return true
        }
        return super.onKeyUp(keyCode, event)
    }

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if (!isGamepad(event.device)) return super.onGenericMotionEvent(event)
        onHardwarePadActive()
        val lx = deadzone(event.getAxisValue(MotionEvent.AXIS_X))
        val ly = deadzone(-event.getAxisValue(MotionEvent.AXIS_Y))
        val rx = deadzone(event.getAxisValue(MotionEvent.AXIS_Z))
        val ry = deadzone(-event.getAxisValue(MotionEvent.AXIS_RZ))
        val lt = (event.getAxisValue(MotionEvent.AXIS_LTRIGGER).coerceIn(0f, 1f) * 255f).toInt()
        val rt = (event.getAxisValue(MotionEvent.AXIS_RTRIGGER).coerceIn(0f, 1f) * 255f).toInt()
        val hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X)
        val hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
        hwPadButtons = hwPadButtons and (PadMask.DPAD_LEFT or PadMask.DPAD_RIGHT or PadMask.DPAD_UP or PadMask.DPAD_DOWN).inv()
        if (hatX < -0.5f) hwPadButtons = hwPadButtons or PadMask.DPAD_LEFT
        if (hatX > 0.5f) hwPadButtons = hwPadButtons or PadMask.DPAD_RIGHT
        if (hatY < -0.5f) hwPadButtons = hwPadButtons or PadMask.DPAD_UP
        if (hatY > 0.5f) hwPadButtons = hwPadButtons or PadMask.DPAD_DOWN
        pushHwPad(lt, rt, lx, ly, rx, ry)
        return true
    }

    private fun onHardwarePadActive() {
        if (!hwPadConnected) {
            hwPadConnected = true
            if (settings.autoHideTouch) touchView.visibility = View.GONE
        }
    }

    private fun pushHwPad(lt: Int, rt: Int, lx: Float, ly: Float, rx: Float, ry: Float) {
        if (NativeBridge.loaded) {
            NativeBridge.nativeSetHardwarePad(true, hwPadButtons, lt, rt, lx, ly, rx, ry)
        }
    }

    private fun deadzone(v: Float): Float = if (abs(v) < 0.12f) 0f else v

    private fun keyToPadMask(code: Int): Int = when (code) {
        KeyEvent.KEYCODE_BUTTON_A -> PadMask.A
        KeyEvent.KEYCODE_BUTTON_B -> PadMask.B
        KeyEvent.KEYCODE_BUTTON_X -> PadMask.X
        KeyEvent.KEYCODE_BUTTON_Y -> PadMask.Y
        KeyEvent.KEYCODE_BUTTON_L1 -> PadMask.LB
        KeyEvent.KEYCODE_BUTTON_R1 -> PadMask.RB
        KeyEvent.KEYCODE_BUTTON_THUMBL -> PadMask.LS
        KeyEvent.KEYCODE_BUTTON_THUMBR -> PadMask.RS
        KeyEvent.KEYCODE_BUTTON_START -> PadMask.START
        KeyEvent.KEYCODE_BUTTON_SELECT -> PadMask.BACK
        KeyEvent.KEYCODE_DPAD_UP -> PadMask.DPAD_UP
        KeyEvent.KEYCODE_DPAD_DOWN -> PadMask.DPAD_DOWN
        KeyEvent.KEYCODE_DPAD_LEFT -> PadMask.DPAD_LEFT
        KeyEvent.KEYCODE_DPAD_RIGHT -> PadMask.DPAD_RIGHT
        else -> 0
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun enableImmersive() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false)
            window.insetsController?.let {
                it.hide(WindowInsets.Type.statusBars() or WindowInsets.Type.navigationBars())
                it.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = (
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                    View.SYSTEM_UI_FLAG_FULLSCREEN or
                    View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                )
        }
    }
}
