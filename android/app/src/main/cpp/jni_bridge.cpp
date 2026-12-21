// JNI Bridge between Kotlin Launcher / GameActivity / TouchControlsView and native C++ engine
#include "android_perf.h"

#include <android/native_window_jni.h>
#include <jni.h>

#include <algorithm>
#include <cstdint>
#include <string>

#include "app/app.h"
#include "core/log.h"
#include "game/options.h"

namespace android_platform {
void Initialize(const std::string& files_dir, const std::string& cache_dir, const std::string& native_lib_dir);
void ScanGameFiles(const std::string& game_dir);
void SetCustomVulkanDriver(const std::string& driver_dir, const std::string& library_name, bool turbo);
std::string StatusJson();
std::string ReadLogsText();
void OnSurfaceCreated(ANativeWindow* window, int width, int height);
void OnSurfaceChanged(int width, int height);
void OnSurfaceDestroyed();
void OnPause();
void OnResume();
}  // namespace android_platform

namespace android_input {
void SetTouchState(uint16_t buttons, uint8_t lt, uint8_t rt, float lx, float ly, float rx, float ry);
void AddTouchLookDelta(float dx, float dy);
void AddGyroDelta(float dx, float dy);
void SetHardwarePad(bool connected, uint16_t buttons, uint8_t lt, uint8_t rt,
                    float lx, float ly, float rx, float ry);
void SetSensitivity(float look_sens, float gyro_sens, bool invert_y, bool haptics);
}  // namespace android_input

namespace audio {
void SetAndroidMasterVolume(float volume);
void SetAndroidLowLatency(bool low_latency);
void SetOutputMode(uint32_t mode);
void SetPaused(bool paused);
}  // namespace audio

namespace {
JavaVM* g_vm = nullptr;
jobject g_bridge_cls = nullptr;
jmethodID g_on_rumble = nullptr;

std::string JStr(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}
}  // namespace

namespace android_input_bridge {
void DispatchRumble(uint16_t left, uint16_t right) {
    if (!g_vm || !g_bridge_cls || !g_on_rumble) return;
    JNIEnv* env = nullptr;
    bool detach = false;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED) {
        if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        detach = true;
    }
    if (env) {
        env->CallStaticVoidMethod(static_cast<jclass>(g_bridge_cls), g_on_rumble, int(left), int(right));
    }
    if (detach) g_vm->DetachCurrentThread();
}
}  // namespace android_input_bridge

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK && env) {
        jclass cls = env->FindClass("com/thedarkness/recomp/NativeBridge");
        if (cls) {
            g_bridge_cls = env->NewGlobalRef(cls);
            g_on_rumble = env->GetStaticMethodID(cls, "onNativeRumble", "(II)V");
            env->DeleteLocalRef(cls);
        }
    }
    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeInit(JNIEnv* env, jclass, jstring files_dir, jstring cache_dir, jstring native_lib_dir) {
    android_platform::Initialize(JStr(env, files_dir), JStr(env, cache_dir), JStr(env, native_lib_dir));
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeScanGameFiles(JNIEnv* env, jclass, jstring game_dir) {
    android_platform::ScanGameFiles(JStr(env, game_dir));
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeSetCustomDriver(
    JNIEnv* env, jclass, jstring driver_dir, jstring library_name, jboolean turbo) {
    android_platform::SetCustomVulkanDriver(JStr(env, driver_dir), JStr(env, library_name), turbo == JNI_TRUE);
}

JNIEXPORT jstring JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeGetStatusJson(JNIEnv* env, jclass) {
    return env->NewStringUTF(android_platform::StatusJson().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeReadLogs(JNIEnv* env, jclass) {
    return env->NewStringUTF(android_platform::ReadLogsText().c_str());
}

JNIEXPORT jstring JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeGetDiagnosticsJson(JNIEnv* env, jclass) {
    return env->NewStringUTF(android_perf::GetDiagnosticsJson().c_str());
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeApplyPerfConfig(
    JNIEnv*, jclass, jint target_fps, jboolean drs_enabled, jint drs_min_pct, jint drs_max_pct,
    jint base_render_pct, jboolean big_little_pin, jboolean adpf_enabled, jboolean thermal_guard,
    jboolean half_res_textures, jboolean async_shaders) {
    android_perf::PerfConfig cfg;
    cfg.target_fps = target_fps;
    cfg.drs_enabled = drs_enabled == JNI_TRUE;
    cfg.drs_min_percent = drs_min_pct;
    cfg.drs_max_percent = drs_max_pct;
    cfg.base_render_percent = base_render_pct;
    cfg.big_little_pin = big_little_pin == JNI_TRUE;
    cfg.adpf_enabled = adpf_enabled == JNI_TRUE;
    cfg.thermal_guard = thermal_guard == JNI_TRUE;
    cfg.half_res_textures = half_res_textures == JNI_TRUE;
    cfg.async_shaders = async_shaders == JNI_TRUE;
    android_perf::ApplyConfig(cfg);
    app::Get().async_shaders = cfg.async_shaders;
    app::Get().render_percent = uint32_t(std::clamp(int(cfg.base_render_percent), 40, 100));
    app::Get().fps_cap = uint32_t(std::max(0, int(target_fps)));
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeApplyGameConfig(
    JNIEnv*, jclass, jboolean skip_intro, jint fov, jboolean motion_blur, jint aniso, jint msaa) {
    options::skip_intro = (skip_intro == JNI_TRUE);
    options::fov = uint32_t(std::clamp(int(fov), 50, 110));
    options::motion_blur = (motion_blur == JNI_TRUE);
    app::Get().aniso = uint32_t(std::clamp(int(aniso), 0, 16));
    app::Get().msaa = uint32_t(std::clamp(int(msaa), 0, 4));
    LOGR("app: game config skip_intro=%d fov=%u motion_blur=%d aniso=%u msaa=%u",
         int(options::skip_intro), options::fov, int(options::motion_blur),
         app::Get().aniso, app::Get().msaa);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeApplyAudioConfig(
    JNIEnv*, jclass, jint output_mode, jfloat master_volume, jboolean low_latency) {
    audio::SetOutputMode(uint32_t(output_mode));
    audio::SetAndroidMasterVolume(master_volume);
    audio::SetAndroidLowLatency(low_latency == JNI_TRUE);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeSurfaceCreated(JNIEnv* env, jclass, jobject surface, jint w, jint h) {
    ANativeWindow* win = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    if (win) {
        android_platform::OnSurfaceCreated(win, w, h);
        ANativeWindow_release(win);
    }
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeSurfaceChanged(JNIEnv*, jclass, jint w, jint h) {
    android_platform::OnSurfaceChanged(w, h);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeSurfaceDestroyed(JNIEnv*, jclass) {
    android_platform::OnSurfaceDestroyed();
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeOnPause(JNIEnv*, jclass) {
    android_platform::OnPause();
    audio::SetPaused(true);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeOnResume(JNIEnv*, jclass) {
    android_platform::OnResume();
    audio::SetPaused(false);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeOnThermalStatus(JNIEnv*, jclass, jint status) {
    android_perf::OnThermalStatusChanged(status);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeOnTrimMemory(JNIEnv*, jclass, jint level) {
    android_perf::OnTrimMemory(level);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeSetTouchState(
    JNIEnv*, jclass, jint buttons, jint lt, jint rt, jfloat lx, jfloat ly, jfloat rx, jfloat ry) {
    android_input::SetTouchState(uint16_t(buttons), uint8_t(lt), uint8_t(rt), lx, ly, rx, ry);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeAddTouchLookDelta(JNIEnv*, jclass, jfloat dx, jfloat dy) {
    android_input::AddTouchLookDelta(dx, dy);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeAddGyroDelta(JNIEnv*, jclass, jfloat dx, jfloat dy) {
    android_input::AddGyroDelta(dx, dy);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeSetHardwarePad(
    JNIEnv*, jclass, jboolean connected, jint buttons, jint lt, jint rt,
    jfloat lx, jfloat ly, jfloat rx, jfloat ry) {
    android_input::SetHardwarePad(connected == JNI_TRUE, uint16_t(buttons), uint8_t(lt), uint8_t(rt), lx, ly, rx, ry);
}

JNIEXPORT void JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeSetSensitivity(
    JNIEnv*, jclass, jfloat look_sens, jfloat gyro_sens, jboolean invert_y, jboolean haptics) {
    android_input::SetSensitivity(look_sens, gyro_sens, invert_y == JNI_TRUE, haptics == JNI_TRUE);
}

JNIEXPORT jfloatArray JNICALL
Java_com_thedarkness_recomp_NativeBridge_nativeGetTelemetry(JNIEnv* env, jclass) {
    android_perf::Telemetry t = android_perf::GetTelemetry();
    float vals[10] = {
        t.fps,
        t.fps_1pct_low,
        t.frame_time_ms,
        t.frame_time_p99_ms,
        t.render_scale_pct,
        float(t.thermal_status),
        float(t.ram_used_mb),
        float(t.ram_total_mb),
        float(t.device_tier),
        t.adpf_active ? 1.0f : 0.0f,
    };
    jfloatArray out = env->NewFloatArray(10);
    if (out) env->SetFloatArrayRegion(out, 0, 10, vals);
    return out;
}

}  // extern "C"
