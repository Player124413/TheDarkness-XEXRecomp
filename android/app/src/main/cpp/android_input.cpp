// Android Hybrid Input Backend:
//   - Virtual touch gamepad state (buttons, triggers, left/right sticks)
//   - Raw FPS swipe look delta (touch look zone)
//   - Gyroscope aim delta fusion
//   - Physical Bluetooth/USB controller merge (Xbox / PS / Switch / Backbone / GameSir)
//   - Haptic rumble hook back to Android Vibrator
#include "core/input.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <utility>

namespace android_input_bridge {
void DispatchRumble(uint16_t left, uint16_t right);
}

namespace {

std::mutex g_lock;

// Touch virtual controller state
uint16_t g_touch_buttons = 0;
uint8_t g_touch_lt = 0;
uint8_t g_touch_rt = 0;
int16_t g_touch_lx = 0;
int16_t g_touch_ly = 0;
int16_t g_touch_rx = 0;
int16_t g_touch_ry = 0;

// Hardware gamepad state (slot 0)
bool g_hw_connected = false;
uint16_t g_hw_buttons = 0;
uint8_t g_hw_lt = 0;
uint8_t g_hw_rt = 0;
int16_t g_hw_lx = 0;
int16_t g_hw_ly = 0;
int16_t g_hw_rx = 0;
int16_t g_hw_ry = 0;

// Accumulated raw look deltas (touch swipe + gyro)
float g_look_dx = 0.0f;
float g_look_dy = 0.0f;
float g_gyro_dx = 0.0f;
float g_gyro_dy = 0.0f;

std::atomic<bool> g_pc_controls{false};
std::atomic<bool> g_free_mouse{false};
std::atomic<bool> g_cursor_shown{false};
std::atomic<float> g_look_sens{1.0f};
std::atomic<float> g_gyro_sens{1.0f};
std::atomic<bool> g_invert_y{false};
std::atomic<bool> g_haptics_enabled{true};

inline int16_t ClampStick(float v) {
    return int16_t(std::clamp(v * 32767.0f, -32768.0f, 32767.0f));
}

inline int16_t MixAxis(int16_t a, int16_t b) {
    int32_t s = int32_t(a) + int32_t(b);
    return int16_t(std::clamp(s, -32768, 32767));
}

}  // namespace

namespace android_input {

void SetTouchState(uint16_t buttons, uint8_t lt, uint8_t rt, float lx, float ly, float rx, float ry) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_touch_buttons = buttons;
    g_touch_lt = lt;
    g_touch_rt = rt;
    g_touch_lx = ClampStick(lx);
    g_touch_ly = ClampStick(ly);
    g_touch_rx = ClampStick(rx);
    g_touch_ry = ClampStick(ry);
}

void AddTouchLookDelta(float dx, float dy) {
    float s = g_look_sens.load(std::memory_order_relaxed);
    float inv = g_invert_y.load(std::memory_order_relaxed) ? -1.0f : 1.0f;
    std::lock_guard<std::mutex> lock(g_lock);
    g_look_dx += dx * s;
    g_look_dy += dy * s * inv;
}

void AddGyroDelta(float dx, float dy) {
    float s = g_gyro_sens.load(std::memory_order_relaxed);
    float inv = g_invert_y.load(std::memory_order_relaxed) ? -1.0f : 1.0f;
    std::lock_guard<std::mutex> lock(g_lock);
    g_gyro_dx += dx * s;
    g_gyro_dy += dy * s * inv;
}

void SetHardwarePad(bool connected, uint16_t buttons, uint8_t lt, uint8_t rt,
                    float lx, float ly, float rx, float ry) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_hw_connected = connected;
    g_hw_buttons = buttons;
    g_hw_lt = lt;
    g_hw_rt = rt;
    g_hw_lx = ClampStick(lx);
    g_hw_ly = ClampStick(ly);
    g_hw_rx = ClampStick(rx);
    g_hw_ry = ClampStick(ry);
}

void SetSensitivity(float look_sens, float gyro_sens, bool invert_y, bool haptics) {
    g_look_sens.store(std::clamp(look_sens, 0.1f, 5.0f), std::memory_order_relaxed);
    g_gyro_sens.store(std::clamp(gyro_sens, 0.0f, 5.0f), std::memory_order_relaxed);
    g_invert_y.store(invert_y, std::memory_order_relaxed);
    g_haptics_enabled.store(haptics, std::memory_order_relaxed);
}

}  // namespace android_input

namespace input {

void Init() {}

uint16_t HeldOnAnyController() {
    std::lock_guard<std::mutex> lock(g_lock);
    return uint16_t(g_touch_buttons | g_hw_buttons);
}

Pad HeldOnAnyControllerPad() {
    std::lock_guard<std::mutex> lock(g_lock);
    Pad p;
    p.connected = true;
    p.buttons = uint16_t(g_touch_buttons | g_hw_buttons);
    p.left_trigger = std::max(g_touch_lt, g_hw_lt);
    p.right_trigger = std::max(g_touch_rt, g_hw_rt);
    return p;
}

bool AnyConnected() { return true; }

bool PadConnected(int slot) { return slot == 0; }

Pad Poll(int port) {
    Pad p;
    if (port != 0) return p;
    std::lock_guard<std::mutex> lock(g_lock);
    p.connected = true;
    p.buttons = uint16_t(g_touch_buttons | g_hw_buttons);
    p.left_trigger = std::max(g_touch_lt, g_hw_lt);
    p.right_trigger = std::max(g_touch_rt, g_hw_rt);
    p.lx = MixAxis(g_touch_lx, g_hw_lx);
    p.ly = MixAxis(g_touch_ly, g_hw_ly);

    // Blend touch right stick + swipe look + gyro smoothly onto right stick when PC mouse isn't active
    int16_t rx = MixAxis(g_touch_rx, g_hw_rx);
    int16_t ry = MixAxis(g_touch_ry, g_hw_ry);
    if (!g_pc_controls.load(std::memory_order_relaxed)) {
        float extra_x = std::exchange(g_look_dx, 0.0f) + std::exchange(g_gyro_dx, 0.0f);
        float extra_y = std::exchange(g_look_dy, 0.0f) + std::exchange(g_gyro_dy, 0.0f);
        rx = MixAxis(rx, ClampStick(extra_x * 0.045f));
        ry = MixAxis(ry, ClampStick(-extra_y * 0.045f));
    }
    p.rx = rx;
    p.ry = ry;
    return p;
}

int KeyboardPort() { return -1; }

void Rumble(int port, uint16_t left, uint16_t right) {
    if (port != 0 || !g_haptics_enabled.load(std::memory_order_relaxed)) return;
    android_input_bridge::DispatchRumble(left, right);
}

void NoteKey(uint32_t, uintptr_t, intptr_t) {}
bool TakeKeystroke(Keystroke&) { return false; }

void UsePcControls(bool on) { g_pc_controls.store(on, std::memory_order_relaxed); }
void FreeMouse(bool free) { g_free_mouse.store(free, std::memory_order_relaxed); }
bool MouseHeld() { return !g_free_mouse.load(std::memory_order_relaxed); }
void ShowCursor(bool show) { g_cursor_shown.store(show, std::memory_order_relaxed); }
bool CursorShown() { return g_cursor_shown.load(std::memory_order_relaxed); }
bool CursorInWindow(float&, float&) { return false; }
float WindowAspect() { return 16.0f / 9.0f; }
bool TakePcEvent(PcEvent&) { return false; }

void TakeMouseMotion(int32_t& dx, int32_t& dy) {
    std::lock_guard<std::mutex> lock(g_lock);
    dx = int32_t(g_look_dx + g_gyro_dx);
    dy = int32_t(g_look_dy + g_gyro_dy);
    g_look_dx = g_look_dy = g_gyro_dx = g_gyro_dy = 0.0f;
}

bool PcMessage(void*, uint32_t, uintptr_t, intptr_t, intptr_t*) { return false; }
void AttachWindow(void*) {}

}  // namespace input
