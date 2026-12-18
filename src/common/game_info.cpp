#include "app/app.h"
#include "game/menu.h"
#include "game/options.h"

const app::GameInfo app::kGame = {
    .title = L"The Darkness",                 // window and splash
    .short_title = L"Darkness",               // message boxes
    .name = L"Darkness",                      // window classes, crash dumps, handover event
    .log = "Darkness",                        // log file prefix
    .settings = "settings.toml",              // settings file beside the exe
    .splash = L"splash",                      // optional splash.png or splash.bmp beside the exe
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xex with its folders beside it.",
    .images = {{"default.xex", "Darkness"}},
    .options = {
        {"motion_blur", &options::motion_blur, nullptr},
        {"skip_intro", &options::skip_intro, nullptr},
        {"fov", nullptr, &options::fov},
        {"fps_counter", &options::fps_counter, nullptr},
        {"mouse_sensitivity", nullptr, &options::mouse_sensitivity},
        {"aspect_ratio", nullptr, &options::aspect_ratio},
    },
    .load = key_binds::Load,
    .save = nullptr,
    .init = nullptr,
    .loaded = nullptr,
    .window = pc_controls::Start,
    .message = menu::Message,
    .ui = menu::Ui,
    .pad = menu::Pad,
    .rumble = nullptr,
    .compiler_colours = {},
    .shader_files = {"System\\Xenon\\ProgramCache.xpc"},  // Starbreeze's shader archive
    .display_aspect = aspect::DisplayAspect,  // the frame's shape, drawn wider or narrower than 16:9
};
