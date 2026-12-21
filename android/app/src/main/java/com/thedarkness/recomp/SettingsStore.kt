package com.thedarkness.recomp

import android.content.Context
import android.content.SharedPreferences

enum class PerfPreset(val id: Int) {
    POTATO_60(0),
    PERFORMANCE_60(1),
    BALANCED_60(2),
    ULTRA_60(3)
}

data class AppSettings(
    var preset: Int = PerfPreset.PERFORMANCE_60.id,
    var targetFps: Int = 60,           // 30, 60, 90, 120, 0 = uncapped
    var renderScalePct: Int = 80,      // 40..100
    var drsEnabled: Boolean = true,
    var drsMinPct: Int = 50,           // 40..100
    var drsMaxPct: Int = 100,          // 50..100
    var bigLittlePin: Boolean = true,
    var adpfEnabled: Boolean = true,
    var thermalGuard: Boolean = true,
    var halfResTextures: Boolean = false,
    var asyncShaders: Boolean = true,
    var fov: Int = 75,                 // 50..110
    var motionBlur: Boolean = false,
    var skipIntro: Boolean = true,
    var hudMode: Int = 1,              // 0=Off, 1=Compact FPS, 2=Full Telemetry
    var aniso: Int = 4,                // 0, 2, 4, 8, 16
    var msaa: Int = 0,                 // 0, 2, 4
    // Controls
    var touchLookSens: Float = 1.25f,
    var gyroEnabled: Boolean = false,
    var gyroSens: Float = 1.0f,
    var invertY: Boolean = false,
    var haptics: Boolean = true,
    var autoHideTouch: Boolean = true,
    var activeLayoutName: String = "Default FPS",
    // Audio
    var audioOutputMode: Int = 0,      // 0=Auto, 1=Stereo, 2=Surround, 3=Mono
    var masterVolume: Float = 1.0f,
    var lowLatencyAudio: Boolean = true,
    // System Link
    var joinIp: String = "",
    var customDriverId: String = "",
    var gpuTurbo: Boolean = false,
    // Imported game folder path / URI
    var gameDirUri: String = ""
)

class SettingsStore(context: Context) {
    private val prefs: SharedPreferences =
        context.getSharedPreferences("darkness_settings_v1", Context.MODE_PRIVATE)

    fun load(): AppSettings = AppSettings(
        preset = prefs.getInt("preset", PerfPreset.PERFORMANCE_60.id),
        targetFps = prefs.getInt("targetFps", 60),
        renderScalePct = prefs.getInt("renderScalePct", 80),
        drsEnabled = prefs.getBoolean("drsEnabled", true),
        drsMinPct = prefs.getInt("drsMinPct", 50),
        drsMaxPct = prefs.getInt("drsMaxPct", 100),
        bigLittlePin = prefs.getBoolean("bigLittlePin", true),
        adpfEnabled = prefs.getBoolean("adpfEnabled", true),
        thermalGuard = prefs.getBoolean("thermalGuard", true),
        halfResTextures = prefs.getBoolean("halfResTextures", false),
        asyncShaders = prefs.getBoolean("asyncShaders", true),
        fov = prefs.getInt("fov", 75),
        motionBlur = prefs.getBoolean("motionBlur", false),
        skipIntro = prefs.getBoolean("skipIntro", true),
        hudMode = prefs.getInt("hudMode", 1),
        aniso = prefs.getInt("aniso", 4),
        msaa = prefs.getInt("msaa", 0),
        touchLookSens = prefs.getFloat("touchLookSens", 1.25f),
        gyroEnabled = prefs.getBoolean("gyroEnabled", false),
        gyroSens = prefs.getFloat("gyroSens", 1.0f),
        invertY = prefs.getBoolean("invertY", false),
        haptics = prefs.getBoolean("haptics", true),
        autoHideTouch = prefs.getBoolean("autoHideTouch", true),
        activeLayoutName = prefs.getString("activeLayoutName", "Default FPS") ?: "Default FPS",
        audioOutputMode = prefs.getInt("audioOutputMode", 0),
        masterVolume = prefs.getFloat("masterVolume", 1.0f),
        lowLatencyAudio = prefs.getBoolean("lowLatencyAudio", true),
        joinIp = prefs.getString("joinIp", "") ?: "",
        customDriverId = prefs.getString("customDriverId", "") ?: "",
        gpuTurbo = prefs.getBoolean("gpuTurbo", false),
        gameDirUri = prefs.getString("gameDirUri", "") ?: ""
    )

    fun save(s: AppSettings) {
        prefs.edit()
            .putInt("preset", s.preset)
            .putInt("targetFps", s.targetFps)
            .putInt("renderScalePct", s.renderScalePct)
            .putBoolean("drsEnabled", s.drsEnabled)
            .putInt("drsMinPct", s.drsMinPct)
            .putInt("drsMaxPct", s.drsMaxPct)
            .putBoolean("bigLittlePin", s.bigLittlePin)
            .putBoolean("adpfEnabled", s.adpfEnabled)
            .putBoolean("thermalGuard", s.thermalGuard)
            .putBoolean("halfResTextures", s.halfResTextures)
            .putBoolean("asyncShaders", s.asyncShaders)
            .putInt("fov", s.fov)
            .putBoolean("motionBlur", s.motionBlur)
            .putBoolean("skipIntro", s.skipIntro)
            .putInt("hudMode", s.hudMode)
            .putInt("aniso", s.aniso)
            .putInt("msaa", s.msaa)
            .putFloat("touchLookSens", s.touchLookSens)
            .putBoolean("gyroEnabled", s.gyroEnabled)
            .putFloat("gyroSens", s.gyroSens)
            .putBoolean("invertY", s.invertY)
            .putBoolean("haptics", s.haptics)
            .putBoolean("autoHideTouch", s.autoHideTouch)
            .putString("activeLayoutName", s.activeLayoutName)
            .putInt("audioOutputMode", s.audioOutputMode)
            .putFloat("masterVolume", s.masterVolume)
            .putBoolean("lowLatencyAudio", s.lowLatencyAudio)
            .putString("joinIp", s.joinIp)
            .putString("customDriverId", s.customDriverId)
            .putBoolean("gpuTurbo", s.gpuTurbo)
            .putString("gameDirUri", s.gameDirUri)
            .apply()
    }

    fun applyPreset(s: AppSettings, preset: PerfPreset): AppSettings {
        s.preset = preset.id
        when (preset) {
            PerfPreset.POTATO_60 -> {
                s.targetFps = 60
                s.renderScalePct = 55
                s.drsEnabled = true
                s.drsMinPct = 40
                s.drsMaxPct = 65
                s.halfResTextures = true
                s.motionBlur = false
                s.aniso = 0
                s.msaa = 0
                s.bigLittlePin = true
                s.adpfEnabled = true
                s.thermalGuard = true
            }
            PerfPreset.PERFORMANCE_60 -> {
                s.targetFps = 60
                s.renderScalePct = 75
                s.drsEnabled = true
                s.drsMinPct = 50
                s.drsMaxPct = 85
                s.halfResTextures = false
                s.motionBlur = false
                s.aniso = 2
                s.msaa = 0
                s.bigLittlePin = true
                s.adpfEnabled = true
                s.thermalGuard = true
            }
            PerfPreset.BALANCED_60 -> {
                s.targetFps = 60
                s.renderScalePct = 85
                s.drsEnabled = true
                s.drsMinPct = 60
                s.drsMaxPct = 100
                s.halfResTextures = false
                s.motionBlur = false
                s.aniso = 4
                s.msaa = 0
                s.bigLittlePin = true
                s.adpfEnabled = true
                s.thermalGuard = true
            }
            PerfPreset.ULTRA_60 -> {
                s.targetFps = 60
                s.renderScalePct = 100
                s.drsEnabled = false
                s.drsMinPct = 75
                s.drsMaxPct = 100
                s.halfResTextures = false
                s.motionBlur = false
                s.aniso = 16
                s.msaa = 2
                s.bigLittlePin = true
                s.adpfEnabled = true
                s.thermalGuard = true
            }
        }
        return s
    }

    fun pushToNative(s: AppSettings) {
        if (!NativeBridge.loaded) return
        NativeBridge.nativeApplyPerfConfig(
            s.targetFps,
            s.drsEnabled,
            s.drsMinPct,
            s.drsMaxPct,
            s.renderScalePct,
            s.bigLittlePin,
            s.adpfEnabled,
            s.thermalGuard,
            s.halfResTextures,
            s.asyncShaders
        )
        NativeBridge.nativeApplyGameConfig(
            s.skipIntro,
            s.fov,
            s.motionBlur,
            s.aniso,
            s.msaa
        )
        NativeBridge.nativeApplyAudioConfig(s.audioOutputMode, s.masterVolume, s.lowLatencyAudio)
        NativeBridge.nativeSetSensitivity(s.touchLookSens, s.gyroSens, s.invertY, s.haptics)
    }
}
