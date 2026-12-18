#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

#include "core/log.h"
#include "cpu/dispatch.h"
#include "game/guest_registry.h"
#include "game/options.h"
#include "xdk/hle.h"

namespace key_binds {
const Action kActions[kCount] = {
    {"MOVE_FORWARD", "Move forward", 0x11},
    {"MOVE_BACKWARD", "Move backward", 0x1F},
    {"MOVE_RIGHT", "Strafe right", 0x20},
    {"MOVE_LEFT", "Strafe left", 0x1E},
    {"JUMP", "Jump / Lightkiller (summoning)", 0x39},
    {"CROUCH", "Crouch", 0x2E},
    {"WALK", "Walk", 0x1D},
    {"USE", "Use / Gunner (summoning)", 0x12},
    {"JOURNAL", "Journal", 0x0F},
    {"PRIMARYFIRE", "Primary fire", 0xF0},
    {"SECONDARYFIRE", "Secondary fire", 0xF1},
    {"DARKNESS", "Darkness powers", 0x21},
    {"DARKNESSDRAIN", "Darkness drain, hold: summon", 0x2C},
    {"RELOAD", "Reload / Kamikaze (summoning)", 0x13},
    {"TOGGLEDARKLINGHUMAN", "Shapeshift", 0x10},
    {"CYCLEWEAPON", "Cycle weapons / Berserker (summoning)", 0x2F},
    {"DPAD_UP", "Darkness power (d-pad up)", 0xF8},
    {"DPAD_RIGHT", "Weapon (d-pad right)", 0x03},
    {"DPAD_DOWN", "Darkness power (d-pad down)", 0xF9},
    {"DPAD_LEFT", "Weapon (d-pad left)", 0x02},
    {"WEAPONZOOM", "Weapon aim", 0x2A},
    {"QUICKSAVE", "Quick save", 0x3F},
    {"QUICKLOAD", "Quick load", 0x43},
    {"SCREENSHOT", "Take screenshot", 0x58},
    {"HELP", "Help", 0x3B},
};

namespace {

using namespace guest_reg;

std::mutex g_lock;
std::atomic<uint16_t> g_key[kCount];  // each action's key as the game last read it (or this file last wrote it)
std::atomic<bool> g_ready{false};     // the game has bound its keys once
std::atomic<bool> g_pending{false};
std::atomic<bool> g_profile{false};  // a player's profile is loaded: the keys are its own, and kept in it
std::atomic<bool> g_save_settings{false};
std::vector<std::pair<int, uint16_t>> g_changes;  // keys to write, under g_lock
bool g_reset_all = false;
uint16_t g_migrate[kCount] = {};  // the settings file's [keys], to move into the profile
uint32_t g_registry = 0;          // the options registry 820E7CA0 reads
uint64_t g_reset[3] = {};         // 820E9D50's r3 to r5 when the game last ran it
bool g_have_reset = false;

int Find(const char* name) {
    for (int i = 0; i < kCount; i++)
        if (!std::strcmp(kActions[i].name, name)) return i;
    return -1;
}

void AddKeyboardButton(Guest& g, uint32_t root) {
    uint32_t menu = 0, index = 0;
    uint32_t count = g.Virtual(root, kRegChildCount);
    for (uint32_t i = 0; i < count && !menu; i++) {
        uint32_t window = g.Virtual(root, kRegChild, i);
        if (g.Value(window) == "options_controller") menu = window, index = i;
    }
    if (!menu) {
        LOGR("keys: no options_controller menu to add the keyboard button to");
        return;
    }
    static const char* const kButton[][2] = {
        {"CLASSNAME", "CubeButton"},
        {"ACCELLERATOR_3", "GUI_LEFT,,noop()"},
        {"ACCELLERATOR_4", "GUI_RIGHT,,noop()"},
        {"TEXT", "nc, \xA7LMENU_CONTROLS_KEYBOARD"},  // the game's own "KEYBOARD"
        {"SCRIPT_PRESSED", "cg_submenu(\"button_config\")"},
        {"RGN", "0, 9, 20, 1"},
    };
    uint32_t copy = NewChild(g, root, "WINDOW", "options_controller");
    if (!copy) return;
    bool added = false;
    uint32_t children = g.Virtual(menu, kRegChildCount);
    for (uint32_t i = 0; i < children; i++) {
        uint32_t child = g.Virtual(menu, kRegChild, i);
        Copy(g, child, copy);
        if (!added && HasText(g, child, "LMENU_CONTROLS_ADV")) {
            uint32_t button = NewChild(g, copy, "WINDOW", nullptr);
            for (const auto& [key, value] : kButton) NewChild(g, button, key, value);
            added = true;
        }
    }
    g.Virtual(root, kRegDeleteChild, index);  // the compiled menu, before the copy at the end
    LOGR("keys: Options > Controls has a Keyboard button%s", added ? "" : " (no Advanced controls found: none)");
}

uint32_t g_menu_id = 0xFFFFFFFF;  // the resource id of GUI\CubeWnd, the single player menus
uint32_t g_menu_root = 0;         // the menu registry the button was added to

}  // namespace

bool Ready() { return g_ready; }
uint16_t Key(int action) { return g_key[action]; }
uint16_t DefaultKey(int action) { return kActions[action].key; }

void Set(int action, uint16_t key) {
    std::lock_guard lock(g_lock);
    uint16_t old = g_key[action];
    if (old == key) return;
    // another action on the key takes this one's old key
    for (int i = 0; i < kCount; i++) {
        if (i != action && g_key[i] == key) {
            g_key[i] = old;
            g_changes.push_back({i, old});
        }
    }
    g_key[action] = key;
    g_changes.push_back({action, key});
    g_pending = true;
}

void ResetAll() {
    std::lock_guard lock(g_lock);
    g_reset_all = true;
    g_changes.clear();
    for (int i = 0; i < kCount; i++) g_key[i] = kActions[i].key;
    g_pending = true;
}

void Load(const void* table) {
    const auto& t = *static_cast<const toml::table*>(table);
    const toml::table* keys = t["keys"].as_table();
    if (!keys) return;
    std::lock_guard lock(g_lock);
    for (auto&& [name, value] : *keys) {
        int i = Find(std::string(name.str()).c_str());
        if (i >= 0 && value.is_integer()) g_migrate[i] = uint16_t(value.as_integer()->get());
    }
}

bool TakeSettingsSave() { return g_save_settings.exchange(false); }

std::string Name(uint16_t key) {
    switch (key) {
        case 0: return "-";
        case 0xF0: return "Mouse left";
        case 0xF1: return "Mouse right";
        case 0xF2: return "Mouse middle";
        case 0xF3: return "Mouse 4";
        case 0xF4: return "Mouse 5";
        case 0xF8: return "Wheel up";
        case 0xF9: return "Wheel down";
        case 0x145: return "Pause";
    }
    wchar_t w[64];
    LONG lp = LONG((key & 0xFF) << 16) | (key & 0x100 ? 1 << 24 : 0);
    int n = GetKeyNameTextW(lp, w, 64);
    if (n <= 0) return "Key " + std::to_string(key);
    char s[128];
    int m = WideCharToMultiByte(CP_UTF8, 0, w, n, s, sizeof(s) - 1, nullptr, nullptr);
    return std::string(s, m > 0 ? m : 0);
}

uint32_t Options() { return g_profile ? g_registry : 0; }

void ApplyPending(PPCContext& ctx, uint8_t* base) {
    if (!g_profile) return;
    if (g_ready && g_registry) {
        std::lock_guard lock(g_lock);
        bool any = false;
        for (int i = 0; i < kCount; i++) {
            if (!g_migrate[i]) continue;
            if (g_migrate[i] != g_key[i]) {
                g_key[i] = g_migrate[i];
                g_changes.push_back({i, g_migrate[i]});
            }
            g_migrate[i] = 0;
            any = true;
        }
        if (any) {
            g_pending = true;
            g_save_settings = true;  // without [keys]
        }
    }
    bool stale = key_glyphs::TakeTextsStale();  // the player went from the keyboard to a controller or back
    bool pending = g_pending.exchange(false);
    if (!pending && !stale) return;
    std::vector<std::pair<int, uint16_t>> changes;
    bool reset_all;
    uint64_t args[3];
    bool have_reset;
    uint32_t registry;
    {
        std::lock_guard lock(g_lock);
        changes.swap(g_changes);
        reset_all = std::exchange(g_reset_all, false);
        std::memcpy(args, g_reset, sizeof(args));
        have_reset = g_have_reset;
        registry = g_registry;
    }
    if (!have_reset || !registry) return;
    Guest g(ctx, base);
    if (!pending) {  // the prompts' texts only, for the other input
        g.Call(SYM_Binds_Reset, args[0], args[1], args[2]);
        return;
    }
    if (reset_all) g.Console("option_setdefaultbinds(1)");  // as the keyboard screen's Default Bindings
    for (auto [action, key] : changes) {
        std::string path = std::string("ACTION_") + kActions[action].name;
        g.Call(SYM_Registry_SetInt, registry, g.Str(path.c_str()), key, 5);  // as the keyboard screen sets one
        g.Release();
    }
    g.Call(SYM_Binds_Reset, args[0], args[1], args[2]);  // every bind made again, from the registry
    g.Console("saveprofile()");
    LOGR("keys: %zu key(s) changed%s, saved in the profile", changes.size(), reset_all ? " after the defaults" : "");
}

}  // namespace key_binds

namespace key_binds {
static bool g_defaults = false;
}

PPC_EXTERN_FUNC(__imp__sub_820E8A10);
PPC_FUNC(sub_820E8A10) {
    key_binds::g_defaults = true;
    __imp__sub_820E8A10(ctx, base);
    key_binds::g_defaults = false;
}

PPC_EXTERN_FUNC(__imp__sub_8275D498);
PPC_FUNC(sub_8275D498) {
    if (key_binds::g_defaults && ctx.r[4]) {
        const char* name = reinterpret_cast<const char*>(base + uint32_t(ctx.r[4]));
        if (!std::strncmp(name, "ACTION_", 7)) {
            int i = key_binds::Find(name + 7);
            if (i >= 0) ctx.r[5] = key_binds::kActions[i].key;
        }
    }
    __imp__sub_8275D498(ctx, base);
}

PPC_EXTERN_FUNC(__imp__sub_820E7CA0);
PPC_FUNC(sub_820E7CA0) {
    std::string name = key_binds::Text(base, uint32_t(ctx.r[4]));
    uint32_t registry = uint32_t(ctx.r[5]);
    uint32_t table = uint32_t(ctx.r[6]);  // the string table for its texts, or 0
    __imp__sub_820E7CA0(ctx, base);
    const uint64_t result = ctx.r[3];
    key_glyphs::BindingRead(ctx, base, name, table, uint16_t(result));
    ctx.r[3] = result;
    int i = key_binds::Find(name.c_str());
    if (i < 0) return;
    std::lock_guard lock(key_binds::g_lock);
    key_binds::g_registry = registry;
    key_binds::g_key[i] = uint16_t(ctx.r[3]);
    if (i == key_binds::kCount - 1) key_binds::g_ready = true;
}

PPC_EXTERN_FUNC(__imp__sub_820E9D50);
PPC_FUNC(sub_820E9D50) {
    {
        std::lock_guard lock(key_binds::g_lock);
        key_binds::g_reset[0] = ctx.r[3];
        key_binds::g_reset[1] = ctx.r[4];
        key_binds::g_reset[2] = ctx.r[5];
        key_binds::g_have_reset = true;
    }
    __imp__sub_820E9D50(ctx, base);
}

// 820FE3B0 signs the player in at Press Start: their profile (_profile) is loaded into the options registry
PPC_EXTERN_FUNC(__imp__sub_820FE3B0);
PPC_FUNC(sub_820FE3B0) {
    __imp__sub_820FE3B0(ctx, base);
    key_binds::g_profile = true;
    key_binds::g_pending = true;  // keys waiting for it
    recomp_menu::ProfileLoaded();
}

// 82343E18 (resource manager, name) -> the resource's id; 823448D0 (manager, id) -> its registry
PPC_EXTERN_FUNC(__imp__sub_82343E18);
PPC_FUNC(sub_82343E18) {
    uint32_t name = uint32_t(ctx.r[4]);
    __imp__sub_82343E18(ctx, base);
    if (key_binds::g_menu_id == 0xFFFFFFFF && name &&
        !std::strcmp(reinterpret_cast<const char*>(base + name), "GUI\\CubeWnd"))
        key_binds::g_menu_id = uint32_t(ctx.r[3]);
}

PPC_EXTERN_FUNC(__imp__sub_823448D0);
PPC_FUNC(sub_823448D0) {
    uint32_t id = uint32_t(ctx.r[4]);
    __imp__sub_823448D0(ctx, base);
    uint32_t root = uint32_t(ctx.r[3]);
    if (id != key_binds::g_menu_id || !root || root == key_binds::g_menu_root) return;
    key_binds::g_menu_root = root;  // a registry loaded again is a new one
    key_binds::Guest g(ctx, base);
    key_binds::AddKeyboardButton(g, root);
    recomp_menu::AddMenus(g, root);
}

PPC_EXTERN_FUNC(__imp__sub_82788968);
PPC_FUNC(sub_82788968) {
    static const std::pair<const char*, const char*> kNames[] = {{"\xA7LMENU_BINDING_DPAD_UP", "DARKNESS POWER UP"},
                                                                 {"\xA7LMENU_BINDING_DPAD_DOWN", "DARKNESS POWER DOWN"},
                                                                 {"\xA7LMENU_BINDING_DPAD_LEFT", "WEAPON LEFT"},
                                                                 {"\xA7LMENU_BINDING_DPAD_RIGHT", "WEAPON RIGHT"},
                                                                 {"\xA7LMOUSE_BUTTON WHEELUP", "Mouse wheel up"},
                                                                 {"\xA7LMOUSE_BUTTON WHEELDOWN", "Mouse wheel down"}};
    uint32_t text = uint32_t(ctx.r[3]), out = uint32_t(ctx.r[4]), size = uint32_t(ctx.r[5]);
    if (text && out && size) {
        const char* name = reinterpret_cast<const char*>(base + text);
        for (auto& [binding, shown] : kNames) {
            if (std::strcmp(name, binding)) continue;
            size_t n = std::min<size_t>(std::strlen(shown), size - 1);  // out is UTF-16, big-endian
            for (size_t i = 0; i <= n; i++) {
                base[out + i * 2] = 0;
                base[out + i * 2 + 1] = i < n ? uint8_t(shown[i]) : 0;
            }
            return;
        }
    }
    __imp__sub_82788968(ctx, base);
}
