#pragma once

#include <cstdint>
#include <string>

struct PPCContext;

namespace options {

extern bool motion_blur;
extern uint32_t fov;
extern bool fps_counter;
extern bool skip_intro;
extern uint32_t mouse_sensitivity;
extern uint32_t aspect_ratio;

}

namespace aspect {

float DisplayAspect();
void Apply();
float FrameAspect();
void WindowToFrame(float& x, float& y);
void FrameToBox(float& x, float& y);
float ViewWidening();

}

namespace pc_controls {

void Start(void* hwnd);  // the game window is up: the PC keyboard and mouse on, with the keyboard on a port

}

namespace fps_counter {

void SetFps(double fps);  // the frame rate the presenter measured, each frame

}

namespace key_binds {

struct Action {
    const char* name;
    const char* label;
    uint16_t key;
};
constexpr int kCount = 25;
extern const Action kActions[kCount];

bool Ready();  // the game has bound its keys
uint16_t Key(int action);
uint16_t DefaultKey(int action);
void Set(int action, uint16_t key);  // another action on the key takes this one's old key
void ResetAll();
std::string Name(uint16_t key);
void Load(const void* table);
bool TakeSettingsSave();
void ApplyPending(PPCContext& ctx, uint8_t* base);
uint32_t Options();

}

namespace input {
struct Pad;
}

namespace guest_reg {
struct Guest;
}

namespace recomp_menu {

void AddMenus(guest_reg::Guest& g, uint32_t root);  // the menus' registry, as the game loads it
void Sync(PPCContext& ctx, uint8_t* base, uint32_t opt);  // each input update: the options registry and the settings
void ProfileLoaded();

}

namespace key_glyphs {

bool Keyboard();
void NoteKeyboard();
void NotePad(const input::Pad& pad);  // each poll of a controller
bool TakeTextsStale();  // the prompts' texts are for the other kind of input: bind again
void Start();
void BindingRead(PPCContext& ctx, uint8_t* base, const std::string& name, uint32_t table, uint16_t key);

}
