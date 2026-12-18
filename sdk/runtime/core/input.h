#pragma once
#include <cstdint>

namespace input {

// the console controller's report: XINPUT_GAMEPAD buttons, triggers 0-255, sticks with y up
struct Pad {
    bool connected = false;
    uint16_t buttons = 0;
    uint8_t left_trigger = 0;
    uint8_t right_trigger = 0;
    int16_t lx = 0;
    int16_t ly = 0;
    int16_t rx = 0;
    int16_t ry = 0;
};

// XINPUT_GAMEPAD button masks
enum Button : uint16_t {
    kDpadUp = 0x0001,
    kDpadDown = 0x0002,
    kDpadLeft = 0x0004,
    kDpadRight = 0x0008,
    kStart = 0x0010,
    kBack = 0x0020,
    kLeftThumb = 0x0040,
    kRightThumb = 0x0080,
    kLeftShoulder = 0x0100,
    kRightShoulder = 0x0200,
    kA = 0x1000,
    kB = 0x2000,
    kX = 0x4000,
    kY = 0x8000,
};

void Init();  // window thread, before boot; the game code window starts it earlier
uint16_t HeldOnAnyController();  // face buttons as kA/kB/kX/kY masks, GameInfo::pad left out
Pad HeldOnAnyControllerPad();  // every controller's buttons and triggers together, sticks and GameInfo::pad left out
bool AnyConnected();
bool PadConnected(int slot);  // controller slot 0-3, as the settings name them
// the controller the settings put on that port, then GameInfo::pad
Pad Poll(int port);
int KeyboardPort();  // the port the settings give the keyboard and mouse, -1 for none
void Rumble(int port, uint16_t left, uint16_t right);

// XINPUT_KEYSTROKE flags
enum KeyFlag : uint16_t { kKeyDown = 0x1, kKeyUp = 0x2, kKeyRepeat = 0x4 };

// a key going down or up in the game window, as XInput hands keystrokes to titles
struct Keystroke {
    uint16_t vk = 0;
    uint16_t unicode = 0;
    uint16_t flags = 0;
};

void NoteKey(uint32_t msg, uintptr_t wp, intptr_t lp);  // window thread, every message
bool TakeKeystroke(Keystroke& out);  // the oldest, false when none wait

// The PC's own keyboard and mouse, for a title that reads them natively (its PC controls kept in the console build):
// keys as set 1 scan codes and the mouse's raw counts, never the controller the keyboard stands in for. Off until
// the game asks; the cursor is then held hidden in the window while the window is active and the mouse not freed.
enum PcKey : uint16_t {
    kExtended = 0x100,  // with a key's scan code: right Ctrl and Alt, the arrows, Insert to Page Down
    kMouseLeft = 0x1000,
    kMouseRight,
    kMouseMiddle,
    kMouse4,
    kMouse5,
    kWheelUp,  // down alone: a notch
    kWheelDown,
};
struct PcEvent {
    uint16_t key = 0;  // scan code, kExtended | scan code, or a kMouse / kWheel
    bool down = false;
    uint16_t unicode = 0;  // the character a key down types, 0 for none
};
void UsePcControls(bool on);  // any thread
void FreeMouse(bool free);    // any thread: the cursor shown and let go, as for an overlay menu
bool MouseHeld();             // the cursor is held: the game window active and the mouse not freed
// any thread: while held, the cursor shown and free to move (a game's own menu): keys, buttons and counts still go
// to the game
void ShowCursor(bool show);
bool CursorShown();
// the cursor in the game window's client area, 0 to 1 each way (outside it beyond); false without a window
bool CursorInWindow(float& x, float& y);
float WindowAspect();  // the client area's width over its height, 0 without a window
bool TakePcEvent(PcEvent& out);  // oldest first; each key held is let go when the window loses the focus
void TakeMouseMotion(int32_t& dx, int32_t& dy);  // raw counts since the last take, right and down positive
// window thread, each message; true takes it, with result
bool PcMessage(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);
void AttachWindow(void* hwnd);  // the game window, once it is made

}  // namespace input
