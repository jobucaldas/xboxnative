// SPDX-License-Identifier: GPL-3.0-or-later
// Native PC frontend for pc_ui_session.h using SDL3 (with SDL2 fallback) and
// supporting headless scripted screenshot generation without a display server

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "pc_ui_session.h"

#if defined(UI_PC_USE_SDL2)
#define SDL_MAIN_HANDLED
#include <SDL.h>
#else
#include <SDL3/SDL.h>
#endif

namespace {

void print_usage(const char* prog) {
    std::printf(
        "usage: %s [options]\n"
        "\n"
        "options:\n"
        "  --headless            Render frames without opening a window\n"
        "  --script <actions>    Comma/space-separated actions (e.g. \"down,right,a,g,b\")\n"
        "  --steam-local         Load local Steam library read-only (no account data)\n"
        "  --steam-root <path>   Explicit Steam root path to load read-only\n"
        "  --out-dir <dir>       Output directory for headless PNG frames\n"
        "  --width <w>           Initial window width (default 1280)\n"
        "  --height <h>          Initial window height (default 720)\n"
        "  --assets-dir <dir>    Directory with stb_truetype.h and selawk*.ttf\n"
        "  -h, --help            Show this help message\n"
        "\n"
        "controls:\n"
        "  Arrows / WASD         D-pad navigation\n"
        "  Enter / Z             A (Select / Confirm)\n"
        "  Esc / X               B (Back / Cancel)\n"
        "  C / V                 X / Y\n"
        "  Q / E                 LB / RB\n"
        "  Tab / M               Menu (Manage)\n"
        "  Backspace / G / F1    Toggle in-game Guide overlay (Backspace edits Search)\n"
        "  F12                   Save a PNG screenshot to --out-dir\n",
        prog);
}

bool parse_positive_int(const char* s, int& out) {
    if (!s || !*s) return false;
    char* end = nullptr;
    long v = std::strtol(s, &end, 10);
    if (!end || *end || v <= 0 || v > 16384) return false;
    out = int(v);
    return true;
}

std::string sanitize_step(const std::string& step) {
    std::string out;
    out.reserve(step.size());
    for (unsigned char c : step) {
        if (std::isalnum(c) || c == '-' || c == '_') out += char(c);
        else if (c == ':' || c == ' ') out += '_';
    }
    if (out.empty()) out = "step";
    if (out.size() > 32) out.resize(32);
    return out;
}

const char* screen_label(pc_ui::Screen s) {
    switch (s) {
    case pc_ui::Screen::Library: return "library";
    case pc_ui::Screen::Detail: return "detail";
    case pc_ui::Screen::Queue: return "queue";
    case pc_ui::Screen::Storage: return "storage";
    case pc_ui::Screen::SignIn: return "signin";
    }
    return "unknown";
}

struct Options {
    bool headless = false;
    bool steam_local = false;
    bool steam_root_set = false;
    bool help = false;
    std::string script;
    std::string steam_root;
    std::string out_dir = "out/ui-pc-headless";
    std::string assets_dir;
    int width = 1280;
    int height = 720;
    bool width_set = false;
    bool height_set = false;
};

bool parse_args(int argc, char** argv, Options& opt) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need_val = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "ui-pc: %s requires an argument\n", flag);
                return nullptr;
            }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            opt.help = true;
            return true;
        } else if (a == "--headless") {
            opt.headless = true;
        } else if (a == "--steam-local") {
            opt.steam_local = true;
        } else if (a == "--script") {
            const char* v = need_val("--script");
            if (!v) return false;
            opt.script = v;
        } else if (a == "--steam-root") {
            const char* v = need_val("--steam-root");
            if (!v) return false;
            if (!*v) {
                std::fprintf(stderr, "ui-pc: --steam-root requires a non-empty path\n");
                return false;
            }
            opt.steam_root_set = true;
            opt.steam_root = v;
        } else if (a == "--out-dir") {
            const char* v = need_val("--out-dir");
            if (!v) return false;
            opt.out_dir = v;
        } else if (a == "--assets-dir") {
            const char* v = need_val("--assets-dir");
            if (!v) return false;
            opt.assets_dir = v;
        } else if (a == "--width") {
            const char* v = need_val("--width");
            if (!v || !parse_positive_int(v, opt.width)) {
                std::fprintf(stderr, "ui-pc: invalid --width\n");
                return false;
            }
            opt.width_set = true;
        } else if (a == "--height") {
            const char* v = need_val("--height");
            if (!v || !parse_positive_int(v, opt.height)) {
                std::fprintf(stderr, "ui-pc: invalid --height\n");
                return false;
            }
            opt.height_set = true;
        } else {
            std::fprintf(stderr, "ui-pc: unknown option %s\n", a.c_str());
            return false;
        }
    }
    if (opt.width_set && !opt.height_set) opt.height = std::max(1, opt.width * 9 / 16);
    if (opt.height_set && !opt.width_set) opt.width = std::max(1, opt.height * 16 / 9);
    if (opt.assets_dir.empty()) {
        const char* env_assets = std::getenv("UI_PC_ASSETS");
        opt.assets_dir = (env_assets && *env_assets) ? env_assets : "out/ui-assets";
    }
    return true;
}

int run_headless(pc_ui::Session& session, const Options& opt) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(opt.out_dir, ec);
    if (ec) {
        std::fprintf(stderr, "ui-pc: cannot create %s: %s\n", opt.out_dir.c_str(), ec.message().c_str());
        return 1;
    }

    std::vector<uint32_t> fb;
    if (!session.render(fb)) {
        std::fprintf(stderr, "ui-pc: render failed\n");
        return 1;
    }

    int written = 0;
    const std::string initial_png = (fs::path(opt.out_dir) / "frame-000.png").string();
    if (!pc_ui::write_png(initial_png, fb.data(), pc_ui::kWidth, pc_ui::kHeight)) {
        std::fprintf(stderr, "ui-pc: failed writing %s\n", initial_png.c_str());
        return 1;
    }
    ++written;

    const auto steps = pc_ui::Session::parse_script(opt.script);
    for (size_t i = 0; i < steps.size(); ++i) {
        if (!session.dispatch(steps[i])) {
            std::fprintf(stderr, "ui-pc: unknown script action '%s'\n", steps[i].c_str());
            return 2;
        }
        session.tick(0.05);
        if (!session.render(fb)) {
            std::fprintf(stderr, "ui-pc: render failed after '%s'\n", steps[i].c_str());
            return 1;
        }
        char fname[96];
        std::snprintf(fname, sizeof fname, "frame-%03zu-%s.png", i + 1, sanitize_step(steps[i]).c_str());
        const std::string p = (fs::path(opt.out_dir) / fname).string();
        if (!pc_ui::write_png(p, fb.data(), pc_ui::kWidth, pc_ui::kHeight)) {
            std::fprintf(stderr, "ui-pc: failed writing %s\n", p.c_str());
            return 1;
        }
        ++written;
        if (session.should_quit()) break;
    }

    const std::string final_png = (fs::path(opt.out_dir) / "final.png").string();
    if (!pc_ui::write_png(final_png, fb.data(), pc_ui::kWidth, pc_ui::kHeight)) {
        std::fprintf(stderr, "ui-pc: failed writing %s\n", final_png.c_str());
        return 1;
    }
    ++written;

    std::printf("ui-pc headless: %d png(s) in %s (screen=%s games=%zu guide=%s)\n",
                written, opt.out_dir.c_str(), screen_label(session.screen()),
                session.all_games().size(), session.guide_open() ? "on" : "off");
    return 0;
}

struct StickState {
    int dx = 0;
    int dy = 0;
    double held_since = 0.0;
    double last_rep = 0.0;

    void update(int raw_x, int raw_y, double now_s, pc_ui::Session& session) {
        constexpr int kDeadzone = 16000;
        const int ndx = raw_x > kDeadzone ? 1 : raw_x < -kDeadzone ? -1 : 0;
        const int ndy = raw_y > kDeadzone ? 1 : raw_y < -kDeadzone ? -1 : 0;
        auto fire = [&](int x, int y) {
            if (x < 0) session.dispatch("left");
            if (x > 0) session.dispatch("right");
            if (y < 0) session.dispatch("up");
            if (y > 0) session.dispatch("down");
        };
        if (ndx != dx || ndy != dy) {
            dx = ndx;
            dy = ndy;
            held_since = now_s;
            last_rep = now_s;
            if (dx != 0 || dy != 0) fire(dx, dy);
        } else if ((dx != 0 || dy != 0) && (now_s - held_since) > 0.40 && (now_s - last_rep) > 0.12) {
            last_rep = now_s;
            fire(dx, dy);
        }
    }
};

void dispatch_key(pc_ui::Session& session, int key, bool& take_shot) {
    const bool searching = session.search_open() && !session.guide_open();
    switch (key) {
    case SDLK_UP: session.dispatch("up"); return;
    case SDLK_DOWN: session.dispatch("down"); return;
    case SDLK_LEFT: session.dispatch("left"); return;
    case SDLK_RIGHT: session.dispatch("right"); return;
    case SDLK_RETURN:
    case SDLK_KP_ENTER: session.dispatch("a"); return;
    case SDLK_ESCAPE: session.dispatch("b"); return;
    case SDLK_TAB: session.dispatch("menu"); return;
    case SDLK_F1: session.dispatch("guide"); return;
    case SDLK_F12: take_shot = true; return;
    case SDLK_BACKSPACE:
        session.dispatch(searching ? "backspace" : "guide");
        return;
    default: break;
    }
    if (searching) return;

#if defined(UI_PC_USE_SDL2)
#define UI_PC_LETTER(lo, hi) lo
#else
#define UI_PC_LETTER(lo, hi) hi
#endif
    switch (key) {
    case UI_PC_LETTER(SDLK_w, SDLK_W): session.dispatch("up"); break;
    case UI_PC_LETTER(SDLK_s, SDLK_S): session.dispatch("down"); break;
    case UI_PC_LETTER(SDLK_a, SDLK_A): session.dispatch("left"); break;
    case UI_PC_LETTER(SDLK_d, SDLK_D): session.dispatch("right"); break;
    case UI_PC_LETTER(SDLK_z, SDLK_Z): session.dispatch("a"); break;
    case UI_PC_LETTER(SDLK_x, SDLK_X): session.dispatch("b"); break;
    case UI_PC_LETTER(SDLK_c, SDLK_C): session.dispatch("x"); break;
    case UI_PC_LETTER(SDLK_v, SDLK_V): session.dispatch("y"); break;
    case UI_PC_LETTER(SDLK_q, SDLK_Q): session.dispatch("lb"); break;
    case UI_PC_LETTER(SDLK_e, SDLK_E): session.dispatch("rb"); break;
    case UI_PC_LETTER(SDLK_m, SDLK_M): session.dispatch("menu"); break;
    case UI_PC_LETTER(SDLK_g, SDLK_G): session.dispatch("guide"); break;
    default: break;
    }
#undef UI_PC_LETTER
}

#if defined(UI_PC_USE_SDL2)
bool has_pad_id(const std::vector<SDL_GameController*>& pads, SDL_JoystickID id) {
    for (SDL_GameController* gc : pads) {
        if (SDL_Joystick* js = SDL_GameControllerGetJoystick(gc)) {
            if (SDL_JoystickInstanceID(js) == id) return true;
        }
    }
    return false;
}

void try_open_pad(std::vector<SDL_GameController*>& pads, int device_index) {
    if (!SDL_IsGameController(device_index)) return;
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device_index);
    if (id < 0 || has_pad_id(pads, id)) return;
    if (SDL_GameController* gc = SDL_GameControllerOpen(device_index)) pads.push_back(gc);
}

void close_all_pads(std::vector<SDL_GameController*>& pads) {
    for (SDL_GameController* gc : pads) SDL_GameControllerClose(gc);
    pads.clear();
}
#else
bool has_pad_id(const std::vector<SDL_Gamepad*>& pads, SDL_JoystickID id) {
    for (SDL_Gamepad* gp : pads) {
        if (SDL_GetGamepadID(gp) == id) return true;
    }
    return false;
}

void try_open_pad(std::vector<SDL_Gamepad*>& pads, SDL_JoystickID id) {
    if (id == 0 || has_pad_id(pads, id)) return;
    if (SDL_Gamepad* gp = SDL_OpenGamepad(id)) pads.push_back(gp);
}

void close_all_pads(std::vector<SDL_Gamepad*>& pads) {
    for (SDL_Gamepad* gp : pads) SDL_CloseGamepad(gp);
    pads.clear();
}
#endif

int run_interactive(pc_ui::Session& session, const Options& opt) {
    if (!opt.script.empty() && !session.run_script(opt.script)) {
        std::fprintf(stderr, "ui-pc: unknown action in --script\n");
        return 2;
    }

#if defined(UI_PC_USE_SDL2)
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "ui-pc: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow("Xbox Native UI Runner", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                          opt.width, opt.height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        std::fprintf(stderr, "ui-pc: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        std::fprintf(stderr, "ui-pc: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_RenderSetLogicalSize(renderer, pc_ui::kWidth, pc_ui::kHeight);
    SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                         pc_ui::kWidth, pc_ui::kHeight);
    std::vector<SDL_GameController*> pads;
    auto open_initial_pads = [&]() {
        for (int i = 0; i < SDL_NumJoysticks(); ++i) try_open_pad(pads, i);
        SDL_StopTextInput();
    };
#else
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "ui-pc: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow("Xbox Native UI Runner", opt.width, opt.height,
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        std::fprintf(stderr, "ui-pc: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        std::fprintf(stderr, "ui-pc: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    SDL_SetRenderLogicalPresentation(renderer, pc_ui::kWidth, pc_ui::kHeight, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                         pc_ui::kWidth, pc_ui::kHeight);
    std::vector<SDL_Gamepad*> pads;
    auto open_initial_pads = [&]() {
        int joy_count = 0;
        if (SDL_JoystickID* jids = SDL_GetGamepads(&joy_count)) {
            for (int i = 0; i < joy_count; ++i) try_open_pad(pads, jids[i]);
            SDL_free(jids);
        }
        SDL_StopTextInput(window);
    };
#endif

    if (!tex) {
        std::fprintf(stderr, "ui-pc: SDL_CreateTexture failed: %s\n", SDL_GetError());
        close_all_pads(pads);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    open_initial_pads();

    std::vector<uint32_t> fb(size_t(pc_ui::kWidth) * size_t(pc_ui::kHeight), ui::theme::page);
    StickState stick;
    int raw_x = 0, raw_y = 0;
    bool text_active = false;
    int shot_seq = 0;
    uint64_t last_ms = SDL_GetTicks();

    while (!session.should_quit()) {
        bool take_shot = false;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
#if defined(UI_PC_USE_SDL2)
            if (ev.type == SDL_QUIT) {
                session.dispatch("quit");
            } else if (ev.type == SDL_KEYDOWN) {
                dispatch_key(session, int(ev.key.keysym.sym), take_shot);
            } else if (ev.type == SDL_TEXTINPUT) {
                if (session.search_open() && !session.guide_open() && ev.text.text[0]) {
                    session.dispatch(std::string("text:") + ev.text.text);
                }
            } else if (ev.type == SDL_CONTROLLERDEVICEADDED) {
                try_open_pad(pads, ev.cdevice.which);
            } else if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
                if (SDL_GameController* gc = SDL_GameControllerFromInstanceID(ev.cdevice.which)) {
                    pads.erase(std::remove(pads.begin(), pads.end(), gc), pads.end());
                    SDL_GameControllerClose(gc);
                }
                raw_x = 0;
                raw_y = 0;
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                switch (ev.cbutton.button) {
                case SDL_CONTROLLER_BUTTON_DPAD_UP: session.dispatch("up"); break;
                case SDL_CONTROLLER_BUTTON_DPAD_DOWN: session.dispatch("down"); break;
                case SDL_CONTROLLER_BUTTON_DPAD_LEFT: session.dispatch("left"); break;
                case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: session.dispatch("right"); break;
                case SDL_CONTROLLER_BUTTON_A: session.dispatch("a"); break;
                case SDL_CONTROLLER_BUTTON_B: session.dispatch("b"); break;
                case SDL_CONTROLLER_BUTTON_X: session.dispatch("x"); break;
                case SDL_CONTROLLER_BUTTON_Y: session.dispatch("y"); break;
                case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: session.dispatch("lb"); break;
                case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: session.dispatch("rb"); break;
                case SDL_CONTROLLER_BUTTON_LEFTSTICK: session.dispatch("l3"); break;
                case SDL_CONTROLLER_BUTTON_START: session.dispatch("menu"); break;
                case SDL_CONTROLLER_BUTTON_BACK: session.dispatch("view"); break;
                case SDL_CONTROLLER_BUTTON_GUIDE: session.dispatch("guide"); break;
                default: break;
                }
            } else if (ev.type == SDL_CONTROLLERAXISMOTION) {
                if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) raw_x = ev.caxis.value;
                else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) raw_y = ev.caxis.value;
            }
#else
            if (ev.type == SDL_EVENT_QUIT) {
                session.dispatch("quit");
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                dispatch_key(session, int(ev.key.key), take_shot);
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (session.search_open() && !session.guide_open() && ev.text.text && *ev.text.text) {
                    session.dispatch(std::string("text:") + ev.text.text);
                }
            } else if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
                try_open_pad(pads, ev.gdevice.which);
            } else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
                if (SDL_Gamepad* gp = SDL_GetGamepadFromID(ev.gdevice.which)) {
                    pads.erase(std::remove(pads.begin(), pads.end(), gp), pads.end());
                    SDL_CloseGamepad(gp);
                }
                raw_x = 0;
                raw_y = 0;
            } else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                switch (ev.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: session.dispatch("up"); break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: session.dispatch("down"); break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: session.dispatch("left"); break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: session.dispatch("right"); break;
                case SDL_GAMEPAD_BUTTON_SOUTH: session.dispatch("a"); break;
                case SDL_GAMEPAD_BUTTON_EAST: session.dispatch("b"); break;
                case SDL_GAMEPAD_BUTTON_WEST: session.dispatch("x"); break;
                case SDL_GAMEPAD_BUTTON_NORTH: session.dispatch("y"); break;
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: session.dispatch("lb"); break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: session.dispatch("rb"); break;
                case SDL_GAMEPAD_BUTTON_LEFT_STICK: session.dispatch("l3"); break;
                case SDL_GAMEPAD_BUTTON_START: session.dispatch("menu"); break;
                case SDL_GAMEPAD_BUTTON_BACK: session.dispatch("view"); break;
                case SDL_GAMEPAD_BUTTON_GUIDE: session.dispatch("guide"); break;
                default: break;
                }
            } else if (ev.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
                if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) raw_x = ev.gaxis.value;
                else if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) raw_y = ev.gaxis.value;
            }
#endif
        }

        const bool want_text = session.search_open() && !session.guide_open();
        if (want_text != text_active) {
            text_active = want_text;
#if defined(UI_PC_USE_SDL2)
            if (text_active) SDL_StartTextInput();
            else SDL_StopTextInput();
#else
            if (text_active) SDL_StartTextInput(window);
            else SDL_StopTextInput(window);
#endif
        }

        const uint64_t now_ms = SDL_GetTicks();
        const double dt = double(now_ms - last_ms) / 1000.0;
        last_ms = now_ms;
        stick.update(raw_x, raw_y, double(now_ms) / 1000.0, session);
        session.tick(dt);
        session.render(fb);

        if (take_shot) {
            std::error_code ec;
            std::filesystem::create_directories(opt.out_dir, ec);
            char name[64];
            std::snprintf(name, sizeof name, "shot-%03d.png", shot_seq++);
            const std::string p = (std::filesystem::path(opt.out_dir) / name).string();
            if (pc_ui::write_png(p, fb.data(), pc_ui::kWidth, pc_ui::kHeight)) {
                std::printf("saved %s\n", p.c_str());
            }
        }

        SDL_UpdateTexture(tex, nullptr, fb.data(), pc_ui::kWidth * 4);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
#if defined(UI_PC_USE_SDL2)
        SDL_RenderCopy(renderer, tex, nullptr, nullptr);
#else
        SDL_RenderTexture(renderer, tex, nullptr, nullptr);
#endif
        SDL_RenderPresent(renderer);
        SDL_Delay(16);
    }

    close_all_pads(pads);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parse_args(argc, argv, opt)) return 2;
    if (opt.help) {
        print_usage(argv[0]);
        return 0;
    }

    pc_ui::Session session;
    if (!session.load_fonts(opt.assets_dir)) {
        std::fprintf(stderr, "ui-pc: missing fonts under %s (run src/tools/fetch-ui-assets.sh)\n",
                     opt.assets_dir.c_str());
        return 2;
    }

    if (opt.steam_root_set) {
        std::string err;
        if (!session.load_steam_library(opt.steam_root, &err)) {
            std::fprintf(stderr, "ui-pc: %s (%s)\n", err.c_str(), opt.steam_root.c_str());
            return 1;
        }
    } else if (opt.steam_local) {
        const std::string found = pc_ui::find_default_steam_root();
        if (!found.empty()) {
            std::string err;
            if (!session.load_steam_library(found, &err)) {
                std::fprintf(stderr, "ui-pc: %s; using demo catalog\n", err.c_str());
            }
        } else {
            std::fprintf(stderr, "ui-pc: no local Steam library found; using demo catalog\n");
        }
    }

    if (opt.headless) return run_headless(session, opt);
    return run_interactive(session, opt);
}
