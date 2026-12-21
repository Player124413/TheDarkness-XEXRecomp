package com.thedarkness.recomp

import android.content.Context
import android.os.Build
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.view.Surface

object NativeBridge {
    private var vibrator: Vibrator? = null
    @Volatile
    var loaded: Boolean = false
        private set
    @Volatile
    var codeLoaded: Boolean = false
        private set
    @Volatile
    var codeLoadError: String = ""
        private set

    init {
        loaded = try {
            System.loadLibrary("darkness_android")
            true
        } catch (_: UnsatisfiedLinkError) {
            false
        }
        if (loaded) {
            try {
                // Must load via System.loadLibrary so Android resolves uncompressed .so inside base.apk
                // (useLegacyPackaging = false / Android 15 16 KB page alignment).
                System.loadLibrary("darkness_code")
                codeLoaded = true
            } catch (e: UnsatisfiedLinkError) {
                codeLoaded = false
                codeLoadError = e.message ?: "UnsatisfiedLinkError"
            }
        }
    }

    fun attachVibrator(context: Context) {
        vibrator = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val vm = context.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager
            vm?.defaultVibrator
        } else {
            @Suppress("DEPRECATION")
            context.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator
        }
    }

    @JvmStatic
    fun onNativeRumble(left: Int, right: Int) {
        val vib = vibrator ?: return
        val strength = ((left.coerceIn(0, 65535) * 0.6f + right.coerceIn(0, 65535) * 0.4f) / 65535f)
        if (strength < 0.05f) return
        val amp = (strength * 255f).toInt().coerceIn(1, 255)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            vib.vibrate(VibrationEffect.createOneShot(32L, amp))
        } else {
            @Suppress("DEPRECATION")
            vib.vibrate(32L)
        }
    }

    fun pulseClick() {
        val vib = vibrator ?: return
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            vib.vibrate(VibrationEffect.createPredefined(VibrationEffect.EFFECT_TICK))
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            vib.vibrate(VibrationEffect.createOneShot(12L, 70))
        }
    }

    external fun nativeInit(filesDir: String, cacheDir: String, nativeLibDir: String)
    external fun nativeScanGameFiles(gameDir: String)
    external fun nativeSetCustomDriver(driverDir: String, libraryName: String, turbo: Boolean)
    external fun nativeGetStatusJson(): String
    external fun nativeReadLogs(): String
    external fun nativeGetDiagnosticsJson(): String
    external fun nativeApplyPerfConfig(
        targetFps: Int,
        drsEnabled: Boolean,
        drsMinPct: Int,
        drsMaxPct: Int,
        baseRenderPct: Int,
        bigLittlePin: Boolean,
        adpfEnabled: Boolean,
        thermalGuard: Boolean,
        halfResTextures: Boolean,
        asyncShaders: Boolean
    )
    external fun nativeApplyGameConfig(
        skipIntro: Boolean,
        fov: Int,
        motionBlur: Boolean,
        aniso: Int,
        msaa: Int
    )
    external fun nativeApplyAudioConfig(outputMode: Int, masterVolume: Float, lowLatency: Boolean)
    external fun nativeSurfaceCreated(surface: Surface, width: Int, height: Int)
    external fun nativeSurfaceChanged(width: Int, height: Int)
    external fun nativeSurfaceDestroyed()
    external fun nativeOnPause()
    external fun nativeOnResume()
    external fun nativeOnThermalStatus(status: Int)
    external fun nativeOnTrimMemory(level: Int)
    external fun nativeSetTouchState(
        buttons: Int,
        lt: Int,
        rt: Int,
        lx: Float,
        ly: Float,
        rx: Float,
        ry: Float
    )
    external fun nativeAddTouchLookDelta(dx: Float, dy: Float)
    external fun nativeAddGyroDelta(dx: Float, dy: Float)
    external fun nativeSetHardwarePad(
        connected: Boolean,
        buttons: Int,
        lt: Int,
        rt: Int,
        lx: Float,
        ly: Float,
        rx: Float,
        ry: Float
    )
    external fun nativeSetSensitivity(
        lookSens: Float,
        gyroSens: Float,
        invertY: Boolean,
        haptics: Boolean
    )
    external fun nativeGetTelemetry(): FloatArray
}
