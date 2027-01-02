// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of satrecomp: https://github.com/tmcleroy/satrecomp
// Windowed frontend: SDL3 window, audio and input around Port::RunFrame().
#include "bindings.h"
#include "game.h"
#include "hud.h"
#include "menu_hold.h"
#include "menu_sounds.h"
#include "mono_sound.h"
#include "online.h"
#include "png_write.h"
#include "port.h"
#include "shading.h"
#include "touch.h"
#include "auto_quality.h"
#include "sound_reserve.h"
#include "even_show.h"
#include "update.h"
#include "update_prompt.h"
#include "welcome.h"

#include "../recomp-common/arcade_screen.h"
#include "../recomp-common/borderless.h"
#include "../recomp-common/button_panel.h"
#include "../recomp-common/idle_cursor.h"
#include "../recomp-common/crt_picture.h"
#include "../recomp-common/gamepads.h"
#include "../recomp-common/menu_sdl.h"
#include "system_font.h"
#include "game_info.h"
#ifdef SATRECOMP_ICON
#include "../recomp-common/icon.h"
#include "icon_png.h" // (the game's icon: its repository's assets/icon)
#endif
#include "../video/gpu.h"
#include "../video/renderer.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace port {

namespace {

    struct Audio {
        SDL_AudioStream *stream = nullptr;
        std::vector<int16_t> pending; // samples produced during the current frame
        uint64_t samples = 0, heard = 0; // (--stats: samples made, and those that are not silence)
        int peak = 0;
    };

    // What each player's keys and gamepad buttons do: the player's choices (bindings.h; the launcher's
    // Controllers page), or the usual layout. Read once when the window opens; while playing only this table
    // is looked at.
    Bindings g_bindings = DefaultBindings();

    static_assert(kBoundActions[0].bit == kPadUp && kBoundActions[1].bit == kPadDown && kBoundActions[2].bit == kPadLeft &&
                  kBoundActions[3].bit == kPadRight && kBoundActions[4].bit == kPadStart && kBoundActions[5].bit == kPadA &&
                  kBoundActions[6].bit == kPadB && kBoundActions[7].bit == kPadC && kBoundActions[8].bit == kPadX &&
                  kBoundActions[9].bit == kPadY && kBoundActions[10].bit == kPadZ && kBoundActions[11].bit == kPadL &&
                  kBoundActions[12].bit == kPadR && kBoundActions[kQuitBound].bit == 0 &&
                  kQuitBound == kBoundActionCount - 1);

    // How the player's own button for one of the Saturn's is marked: on the gamepad they last played with, or its key
    SDL_GamepadType g_lastPad = SDL_GAMEPAD_TYPE_UNKNOWN; // (unknown: the keyboard)
    std::string NameOfButton(const std::string &button) {
        if (button == "select") { // (the menu's, held; short, the game's own: nothing where it is neither)
            return g_lastPad == SDL_GAMEPAD_TYPE_UNKNOWN || PadInputBound(g_bindings, {SDL_GAMEPAD_BUTTON_BACK, -1}) ? "" : "select";
        }
        for (int action = 0; action < kBoundActionCount; action++) {
            if (button != kBoundActions[action].name) {
                continue;
            }
            if (g_lastPad == SDL_GAMEPAD_TYPE_UNKNOWN) {
                return recomp::KeyText(g_bindings.key[0][action]);
            }
            const PadInput input = g_bindings.pad[0][action];
            if (input.button >= SDL_GAMEPAD_BUTTON_SOUTH && input.button <= SDL_GAMEPAD_BUTTON_NORTH) {
                switch (SDL_GetGamepadButtonLabelForType(g_lastPad, static_cast<SDL_GamepadButton>(input.button))) {
                case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
                case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
                case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
                case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
                case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "cross";
                case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "circle";
                case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "square";
                case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "triangle";
                default: break;
                }
            }
            return recomp::PadText(input);
        }
        return button;
    }

    bool ButtonBound(int button) {
        return PadInputBound(g_bindings, {button, -1});
    }

    // The menu's Set up buttons (recomp-common's button_panel.h): the Saturn pad's four directions, its two rows of
    // four buttons (X Y Z L over A B C R) and Start
    std::vector<recomp::sdl::ButtonStep> ButtonSetupSteps() {
        using recomp::sdl::PanelPlace;
        return {
            {0, "Up", "", PanelPlace::Up, 0},
            {1, "Down", "", PanelPlace::Down, 0},
            {2, "Left", "", PanelPlace::Left, 0},
            {3, "Right", "", PanelPlace::Right, 0},
            {8, "X", "X", PanelPlace::Button, 0},
            {9, "Y", "Y", PanelPlace::Button, 1},
            {10, "Z", "Z", PanelPlace::Button, 2},
            {11, "L", "L", PanelPlace::Button, 3},
            {5, "A", "A", PanelPlace::Button, 4},
            {6, "B", "B", PanelPlace::Button, 5},
            {7, "C", "C", PanelPlace::Button, 6},
            {12, "R", "R", PanelPlace::Button, 7},
            {4, "Start", "START", PanelPlace::Start, 0},
        };
    }

    // Some player has this key bound
    bool KeyBound(SDL_Scancode code) {
        for (int player = 0; player < kBoundPlayers; player++) {
            for (int action = 0; action < ActionCount(); action++) {
                if (g_bindings.key[player][action] == code) {
                    return true;
                }
            }
        }
        return false;
    }

    uint16_t ReadKeyboard(const bool *keys, int player) {
        uint16_t pad = 0;
        for (int action = 0; action < ActionCount(); action++) {
            const SDL_Scancode key = g_bindings.key[player][action];
            if (key != SDL_SCANCODE_UNKNOWN && keys[key]) {
                pad |= ActionBits(action);
            }
        }
        return pad;
    }

    uint16_t ReadGamepad(SDL_Gamepad *gp, int player) {
        uint16_t pad = 0;
        for (int action = 0; action < ActionCount(); action++) {
            const PadInput input = g_bindings.pad[player][action];
            if (recomp::PadInputHeld(gp, input)) {
                pad |= ActionBits(action);
            }
        }
        // (the left stick, but for a way of it given to something: recomp-common's bindings.h)
        const recomp::StickHeld stick = recomp::LeftStickHeld(gp, g_bindings, BindingTable(), player);
        if (stick.left) pad |= kPadLeft;
        if (stick.right) pad |= kPadRight;
        if (stick.up) pad |= kPadUp;
        if (stick.down) pad |= kPadDown;
        return pad;
    }

    // The Arcade monitor page (recomp-common's arcade_screen.h, as cps2recomp has it; port/main.cpp's crt_output and
    // crt_display, set on the launcher): the CRT output off, a TV or an arcade monitor, and which screen is the CRT.
    // All else follows: full screen on the CRT, in a mode Switchres makes at the Saturn's rate (Windows) or one the
    // system lists, the frames synced to the screen, the menu compact
    // Full screen as the Display page's "Full screen as" says (recomp-common's borderless.h): SDL's full screen, or a
    // window with no edges as large as the screen. Never on the CRT's own mode, which takes the screen over
    int CrtOutput();
    bool BorderlessFullScreen() {
#ifdef __ANDROID__
        return false;
#else
        return satrecomp::FeatureValue(recomp::sdl::kBorderlessFeature) == 1 && CrtOutput() == 0;
#endif
    }
    recomp::sdl::BorderlessWindow g_borderless;
    int CrtOutput() {
#ifdef __ANDROID__
        return 0;
#else
        return std::clamp(satrecomp::FeatureValue("crt_output"), 0, 2);
#endif
    }
    recomp::sdl::ArcadeChoices ArcadeChosen() {
        recomp::sdl::ArcadeChoices choices;
        choices.mode = recomp::sdl::CrtMode(CrtOutput());
        choices.screen = recomp::sdl::CrtScreen(satrecomp::FeatureValue("crt_display"), CrtOutput());
        choices.switchres = recomp::sdl::SwitchresBuilt() && CrtOutput() != 0;
        choices.monitor = recomp::sdl::CrtMonitorPreset(CrtOutput());
        choices.boardPace = false; // (synced to the screen in an arcade mode: at the Saturn's own rate where Switchres made it)
        return choices;
    }
    // The CRT's mode: 240 lines whatever the picture's, as a Saturn's signal is (its frame is 263 lines at 15.7 kHz in
    // every mode: a picture of 224 lines is that many of them in the middle, and a TV never changes mode for it), at
    // the rate of a frame of 263 lines at the dot clock's line rate (59.83 Hz with 352 dots a line, 59.76 with 320).
    // An interlaced or high-resolution picture goes on the same lines, so the CRT's mode is only made again when the
    // game changes its dot clock (recomp-common's ArcadeScreen::SetBoard)
    constexpr int kCrtLines = 240;
    constexpr int kCrtSettle = 30;   // (passes of the loop a new rate is kept before the mode is made again for it)
    constexpr uint64_t kCrtBoot = 300; // (and not in the game's first frames, while it sets up its video: five seconds)
    recomp::sdl::ArcadeBoard CrtBoard(const Port &port) {
        int columns = 320;
        double rate = 0;
        port.ScreenMode(columns, rate, true);
        return {columns, kCrtLines, rate};
    }
    // A picture made smaller (each pixel the average of those it covers): the menu drawn on the Saturn's own pixels on
    // a CRT, which a super resolution stretches as it does the game's
    void Shrink(std::vector<uint32_t> &pixels, uint32_t &width, uint32_t &height, uint32_t toWidth, uint32_t toHeight) {
        if (!width || !height || !toWidth || !toHeight || (toWidth >= width && toHeight >= height)) {
            return;
        }
        toWidth = std::min(toWidth, width);
        toHeight = std::min(toHeight, height);
        std::vector<uint32_t> out(static_cast<size_t>(toWidth) * toHeight);
        for (uint32_t y = 0; y < toHeight; y++) {
            const uint32_t y0 = y * height / toHeight, y1 = std::max(y0 + 1, (y + 1) * height / toHeight);
            for (uint32_t x = 0; x < toWidth; x++) {
                const uint32_t x0 = x * width / toWidth, x1 = std::max(x0 + 1, (x + 1) * width / toWidth);
                uint32_t sum[4] = {};
                for (uint32_t sy = y0; sy < y1; sy++) {
                    for (uint32_t sx = x0; sx < x1; sx++) {
                        const uint32_t p = pixels[static_cast<size_t>(sy) * width + sx];
                        for (int c = 0; c < 4; c++) {
                            sum[c] += (p >> (8 * c)) & 0xFF;
                        }
                    }
                }
                const uint32_t n = (y1 - y0) * (x1 - x0);
                uint32_t p = 0;
                for (int c = 0; c < 4; c++) {
                    p |= (sum[c] / n) << (8 * c);
                }
                out[static_cast<size_t>(y) * toWidth + x] = p;
            }
        }
        pixels = std::move(out);
        width = toWidth;
        height = toHeight;
    }

    // On Android, the GPU's picture drawn through a shader on a thread of its own: the wait for the GPU to finish
    // the frame, its pixels brought back, the preset's drawing and the window's swap, while the game goes on to its
    // next frame. Done in turn on one thread, a phone's CPU and GPU took a frame each after the other, not at the same
    // time as without a shader, and the frames did not keep up (Fighters Megamix on a Retroid Flip 2, with any shader).
    // Shown as soon as drawn, as before: no frame later. One frame at a time: Give waits for the one before, and so
    // does Wait, which is called before the window's OpenGL is used for anything else (Shading::HandOff).
#ifdef __ANDROID__
    constexpr bool kShadeOnThread = true;
#else
    constexpr bool kShadeOnThread = false; // (desktop OpenGL off the main thread is not for macOS's windows)
#endif
    class ShadeThread {
    public:
        ~ShadeThread() {
            {
                std::lock_guard hold(m_lock);
                m_quit = true;
            }
            m_changed.notify_all();
            if (m_thread.joinable()) {
                m_thread.join();
            }
        }
        void Wait() {
            std::unique_lock hold(m_lock);
            m_changed.wait(hold, [&] { return !m_busy; });
        }
        // The picture that `reading` is reading, shown at `where` through the preset
        void Give(Shading &shading, satrecomp::video::Gpu &gpu, const satrecomp::video::Gpu::Reading &reading, const SDL_FRect &where) {
            std::unique_lock hold(m_lock);
            m_changed.wait(hold, [&] { return !m_busy; });
            if (!m_thread.joinable()) {
                m_thread = std::thread([this] { Run(); });
            }
            m_shading = &shading;
            m_gpu = &gpu;
            m_reading = reading;
            m_where = where;
            m_busy = true;
            hold.unlock();
            m_changed.notify_all();
        }

    private:
        void Run() {
            std::unique_lock hold(m_lock);
            for (;;) {
                m_changed.wait(hold, [&] { return m_busy || m_quit; });
                if (m_quit) {
                    return;
                }
                hold.unlock();
                if (m_gpu->FinishRead(m_reading, m_pixels)) {
                    m_shading->Show(m_pixels.data(), static_cast<int>(m_reading.width), static_cast<int>(m_reading.height), m_where, true);
                }
                hold.lock();
                m_busy = false;
                m_changed.notify_all();
            }
        }
        std::thread m_thread;
        std::mutex m_lock;
        std::condition_variable m_changed;
        bool m_busy = false, m_quit = false;
        Shading *m_shading = nullptr;
        satrecomp::video::Gpu *m_gpu = nullptr;
        satrecomp::video::Gpu::Reading m_reading;
        SDL_FRect m_where{};
        std::vector<uint32_t> m_pixels;
    };

} // namespace

int RunWindowed(Port &port) {
    // Test aids, so that what only happens in a window can be tried with nothing shown (docs/FEATURES.md):
    //   SATRECOMP_WINDOW_HIDDEN=1          the window is made but not shown, and the program stays in the background
    //   SATRECOMP_WINDOW_KEYS=PASS:KEY,... on that pass of the loop below the key goes down as from the keyboard
    //                                      (F1 to F12, ESC, MINUS, EQUALS, P, O); or SHOT=path, the picture as it was
    //                                      last shown (the menu's, while it is open); or FEATURE=name=value, as the menu would set it; or
    //                                      MOUSE=XxY, CLICK=XxY, RIGHT=XxY: the mouse moved there (the window's points),
    //                                      and its left or right button pressed; or QUIT. With SATRECOMP_TOUCH_MOUSE set
    //                                      the mouse is a finger: DOWN=XxY, DRAG=XxY, UP=XxY; and TOUCHSHOT=path is the
    //                                      touch controls' picture alone
    //   SATRECOMP_WINDOW_LOG=1             a line whenever the game stops or goes on, or the speed or the note
    //                                      changes, and every 60 frames, with the time
    //   SATRECOMP_CRT_LOOK=1               the window drawn as on a CRT's mode (the picture filling it, the menu compact
    //                                      on the Saturn's own pixels), with no CRT: for SHOT
    const bool testHidden = getenv("SATRECOMP_WINDOW_HIDDEN") != nullptr, testLog = getenv("SATRECOMP_WINDOW_LOG") != nullptr;
    // (SATRECOMP_WINDOW_FAR=1: a real window, shown to, but beyond the screens' edges and never in front: for timing)
    const bool testFar = getenv("SATRECOMP_WINDOW_FAR") != nullptr;
    const bool testCrtLook = getenv("SATRECOMP_CRT_LOOK") != nullptr;
    struct TestStep {
        uint64_t pass;
        std::string what;
    };
    std::vector<TestStep> testSteps;
    if (const char *keys = getenv("SATRECOMP_WINDOW_KEYS")) {
        std::string list = keys;
        for (size_t at = 0; at < list.size();) {
            const size_t end = std::min(list.find(',', at), list.size()), colon = list.find(':', at);
            if (colon < end) {
                testSteps.push_back({strtoull(list.substr(at, colon - at).c_str(), nullptr, 10), list.substr(colon + 1, end - colon - 1)});
            }
            at = end + 1;
        }
    }
    if (testHidden) {
        SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    }
#ifdef _WIN32
    // (SATRECOMP_FULL_POWER=1, to compare: Windows asked not to save power on the game, nor to make its timers coarser)
    if (getenv("SATRECOMP_FULL_POWER")) {
        struct { ULONG version, control, state; } power{1, 1 | 4, 0}; // (PROCESS_POWER_THROTTLING_STATE)
        using Set = BOOL(WINAPI *)(HANDLE, int, void *, DWORD);
        const auto set = reinterpret_cast<Set>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetProcessInformation")));
        const bool asked = set && set(GetCurrentProcess(), 4, &power, sizeof(power));
        const bool first = SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
        fprintf(stderr, "full power: %s, priority %s\n", asked ? "yes" : "refused", first ? "high" : "refused");
    }
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    g_bindings = LoadBindings(port.opt.settingsPath);
    // (the controllers as the launcher has them: a layout set there with Set up buttons, and a generic one for what SDL
    // knows only as a joystick; recomp-common's gamepads.h)
    recomp::AddGamepadMappings(recomp::GamepadMappingFolders(port.opt.settingsPath));
    recomp::MapUnknownJoysticks();
    // (the Display page's Window size, in times 240 lines, unless --scale says)
    static const int kWindowTimes[] = {3, 2, 4, 5, 6};
    const int scale = port.opt.scale > 0 ? port.opt.scale : kWindowTimes[std::clamp(satrecomp::FeatureValue("window_size"), 0, 4)];
    // The picture is drawn by the GPU (video/gpu.h) into the window's swapchain, or in software and shown
    // through an SDL renderer; or, through a shader (the Display page's Shader: shading.h), in an OpenGL window
    // that the picture goes to at the Saturn's own size, drawn by the GPU without a window or in software
    // (as wide as the picture: 4:3, or wider in widescreen)
    const int windowWidth = port.gpu ? static_cast<int>(240.0f * static_cast<float>(scale) * port.gpu->Aspect() + 0.5f) : 320 * scale;
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    Shading shading;
    ShadeThread shadeThread; // (Android's: kShadeOnThread. Before `shading` is gone, its thread is)
    shading.HandOff(kShadeOnThread);
    // The CRT (the Arcade monitor page): its mode for the Saturn's picture as it is now, and whether the window is in it
    // (before its first frames the game has the dot clock a reset gives, 320 dots a line, and the games so far take 352
    // in their first two seconds: the CRT's first mode at that rate, followed only after kCrtBoot, so as not to be made
    // again as the game starts; a game that keeps 320 has it made again then)
    recomp::sdl::ArcadeScreen arcade(port.frame == 0 ? recomp::sdl::ArcadeBoard{352, kCrtLines, 28636364.0 / 1820 / 263} : CrtBoard(port));
    bool onCrt = false;
    if (CrtOutput()) {
        const recomp::sdl::ArcadeBoard board = arcade.Board();
        fprintf(stderr, "crt: output %s on screen %s, a mode of %dx%d (super resolution) at %.3f Hz%s\n",
                recomp::sdl::kCrtOutputNames[CrtOutput()], recomp::sdl::kCrtScreenNames[std::clamp(satrecomp::FeatureValue("crt_display"), 0, 4)],
                recomp::sdl::kSuperColumns, board.lines, board.rate, recomp::sdl::SwitchresBuilt() ? ", made by Switchres" : "");
    }
    // The picture's shape as the Display page has it; on the CRT its mode's (video/gpu.h, kShapeCrt)
    auto shapeNow = [&]() {
        return onCrt ? satrecomp::video::kShapeCrt : satrecomp::FeatureValue("display_shape");
    };
    // How the picture waits for the screen: not at all, the frames paced here (the GPU's presenting at once, or the
    // newest frame at the next refresh where the display has no presenting at once, as Android's often has not); synced
    // to the screen on the CRT, a frame each refresh (ArcadeScreen::Paced)
    bool vsyncOn = false;
    auto presentMode = [&](bool vsync) {
        if (vsync || !port.gpu) {
            return SDL_GPU_PRESENTMODE_VSYNC;
        }
        return SDL_WindowSupportsGPUPresentMode(port.gpuDevice, window, SDL_GPU_PRESENTMODE_IMMEDIATE) ? SDL_GPU_PRESENTMODE_IMMEDIATE
               : SDL_WindowSupportsGPUPresentMode(port.gpuDevice, window, SDL_GPU_PRESENTMODE_MAILBOX) ? SDL_GPU_PRESENTMODE_MAILBOX
                                                                                                        : SDL_GPU_PRESENTMODE_VSYNC;
    };
    bool shaded = false;
    int shownShader = satrecomp::FeatureValue("display_shader");
    std::string preset = port.ShaderPreset();
    // Makes the window (`width` x `height`, with `flags`) for the way the picture is shown: shaded when there is a
    // preset and librashader can draw it, otherwise as always; false if it cannot be drawn to at all
    std::function<bool(int, int, SDL_WindowFlags)> openWindow = [&](int width, int height, SDL_WindowFlags flags) -> bool {
        std::string error;
        const bool shade = !preset.empty() && Shading::Available(error);
        if (!preset.empty() && !shade) {
            fprintf(stderr, "shader: %s\n", error.c_str());
        }
#ifdef __ANDROID__
        flags |= SDL_WINDOW_FULLSCREEN; // (a phone's whole screen, its bars hidden)
#endif
        flags |= SDL_WINDOW_RESIZABLE | (port.gpu || shade ? SDL_WINDOW_HIGH_PIXEL_DENSITY : 0) | (shade ? SDL_WINDOW_OPENGL : 0) |
                 (testHidden || testFar ? SDL_WINDOW_HIDDEN : 0) | (testFar ? SDL_WINDOW_BORDERLESS | SDL_WINDOW_NOT_FOCUSABLE | SDL_WINDOW_UTILITY : 0);
        // (with the CRT output on, always full screen on the CRT, even with full screen off: a window there would be
        // larger than its few lines. Made a window on that screen, given its mode, then made full screen)
        const bool crt = CrtOutput() != 0;
        if (crt) {
            flags &= ~SDL_WINDOW_FULLSCREEN;
        }
        // (a borderless full screen: made a window, then made to cover the screen; Cover again where the window made
        // anew was borderless before)
        const bool borderless = !crt && (flags & SDL_WINDOW_FULLSCREEN) && (g_borderless.On() || BorderlessFullScreen());
        if (borderless) {
            flags &= ~SDL_WINDOW_FULLSCREEN;
        }
        window = SDL_CreateWindow(GAME_NAME, width, height, flags);
        if (!window) {
            fprintf(stderr, "SDL window: %s\n", SDL_GetError());
            return false;
        }
        if (testFar) {
            SDL_SetWindowPosition(window, -9000, -9000);
            SDL_ShowWindow(window);
        }
        vsyncOn = false;
        if (borderless) {
            if (g_borderless.On()) {
                recomp::sdl::BorderlessWindow::Cover(window, recomp::sdl::BorderlessWindow::DisplayOf(window));
            } else {
                g_borderless.Enter(window, recomp::sdl::BorderlessWindow::DisplayOf(window));
            }
        }
        if (crt) {
            recomp::sdl::CentreOnScreen(window, ArcadeChosen().screen);
            arcade.SetFullscreen(window, ArcadeChosen(), true);
            SDL_SetWindowFullscreen(window, true);
            SDL_SyncWindow(window);
        }
#ifdef SATRECOMP_ICON
        recomp::sdl::SetWindowIcon(window, kIconPng, kIconPngSize); // (the task bar's, the dock's, a Linux desktop's)
#endif
        shaded = false;
        if (shade) {
            if (shading.Open(window, error) && shading.Load(preset, error)) {
                shaded = true;
            } else {
                // (no shader after all: a window of the usual kind instead)
                fprintf(stderr, "shader: %s\n", error.c_str());
                shading.Close();
                SDL_DestroyWindow(window);
                window = nullptr;
                preset.clear();
                return openWindow(width, height, flags & ~SDL_WINDOW_OPENGL);
            }
            if (port.gpu) {
                port.gpu->SetNative(true);
            }
            return true;
        }
        if (port.gpu) {
            port.gpu->SetNative(false);
            if (!SDL_ClaimWindowForGPUDevice(port.gpuDevice, window)) {
                fprintf(stderr, "SDL window: %s\n", SDL_GetError());
                return false;
            }
            // (frames are paced here, to the Saturn's field rate; no waiting for the display on top of that: presentMode)
            SDL_SetGPUSwapchainParameters(port.gpuDevice, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, presentMode(false));
            int pixelsWide = 0, pixelsHigh = 0;
            SDL_GetWindowSizeInPixels(window, &pixelsWide, &pixelsHigh);
            port.gpu->SizeFor(pixelsWide, pixelsHigh);
            return true;
        }
        renderer = SDL_CreateRenderer(window, nullptr);
        if (!renderer) {
            fprintf(stderr, "SDL window: %s\n", SDL_GetError());
            return false;
        }
        SDL_SetRenderVSync(renderer, 0);
        return true;
    };
    auto closeWindow = [&]() {
        if (shaded) {
            shadeThread.Wait();
            shading.Close();
        } else if (port.gpu) {
            SDL_WaitForGPUIdle(port.gpuDevice);
            SDL_ReleaseWindowFromGPUDevice(port.gpuDevice, window);
        } else if (renderer) {
            SDL_DestroyRenderer(renderer);
        }
        renderer = nullptr;
        SDL_DestroyWindow(window);
        window = nullptr;
    };
    // (synced to the screen or not, whichever way the picture is shown)
    auto setVsync = [&](bool on) {
        if (on == vsyncOn || !window) {
            return;
        }
        vsyncOn = on;
        if (shaded) {
            shadeThread.Wait();
            shading.SetSwapInterval(on ? 1 : 0);
        } else if (port.gpu) {
            SDL_SetGPUSwapchainParameters(port.gpuDevice, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, presentMode(on));
        } else if (renderer) {
            SDL_SetRenderVSync(renderer, on ? 1 : 0);
        }
    };
    // Full screen (or a window again) the way chosen now: F11, Alt+Enter and a change of "Full screen as" (the arcade
    // monitor's mode given to the window or taken back with it, as it was before)
    auto goFullScreen = [&](bool full) {
        g_borderless.Go(window, full, BorderlessFullScreen(), recomp::sdl::BorderlessWindow::DisplayOf(window),
                        [&](SDL_Window *w, bool on) {
                            if (on || recomp::sdl::SwitchresActive()) {
                                arcade.SetFullscreen(w, ArcadeChosen(), on); // (a window again: the desktop's own mode back)
                            }
                        });
    };
    if (!openWindow(windowWidth, 240 * scale, port.opt.fullscreen ? SDL_WINDOW_FULLSCREEN : 0)) {
        return 1;
    }
    if (port.gpu) {
        port.gpu->SetFit(satrecomp::FeatureValue("display_scaling"), shapeNow());
    }

    // (--mute starts with no sound; the menu's Sound row switches it on, so the device is opened all the same)
    Audio audio;
    port.menu.muted = port.opt.mute;
    // (Show pictures folder: the folder as a file:// address, its bytes outside the plain ones as %XX)
    port.openFolder = [](const std::string &folder) {
        std::string url = "file://";
#ifdef _WIN32
        url += '/';
#endif
        for (const unsigned char c : folder) {
            const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' ||
                               c == '_' || c == '.' || c == '~' || c == ':';
            if (plain) {
                url += static_cast<char>(c);
            } else if (c == '\\') {
                url += '/';
            } else {
                static const char kHex[] = "0123456789ABCDEF";
                url += '%';
                url += kHex[c >> 4];
                url += kHex[c & 15];
            }
        }
        SDL_OpenURL(url.c_str());
    };
    bool silent = false;
    SoundReserve soundReserve;
    static const bool soundAsBefore = getenv("SATRECOMP_SOUND_AS_BEFORE") != nullptr; // (to compare)
    {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 44100};
        audio.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (audio.stream) {
            soundReserve.Follow(audio.stream);
            SDL_ResumeAudioStreamDevice(audio.stream);
            port.audioCtx = &audio;
            port.audioSink = [](int16_t l, int16_t r, void *ctx) {
                auto &a = *static_cast<Audio *>(ctx);
                a.pending.push_back(l);
                a.pending.push_back(r);
                const int loud = std::max(std::abs(int{l}), std::abs(int{r}));
                a.samples++;
                a.heard += loud > 32;
                a.peak = std::max(a.peak, loud);
            };
        } else {
            fprintf(stderr, "Audio: %s\n", SDL_GetError());
        }
    }

    satrecomp::SetButtonNamer(NameOfButton);
    MenuSounds menuSounds;
    menuSounds.Load();
    unsigned menuPressedNow = 0, menuHeldNow = 0, menuPressedTest = 0; // (the menu's buttons at this pass, for its sounds)

    std::vector<SDL_Gamepad *> gamepads; // (open, in the order they were connected)
    // Each player's gamepad: those the launcher's Controllers page gave a player, then the rest in the order they were
    // connected (recomp-common bindings.h: [controllers]); given out again when one comes or goes, not every frame
    const recomp::PadChoices padChoices = port.opt.settingsPath.empty() ? recomp::PadChoices{} : recomp::LoadPadChoices(port.opt.settingsPath);
    constexpr int kPlayers = 2;
    SDL_Gamepad *playerPads[recomp::kBindMaxPlayers] = {};
    bool padsDirty = true;
    SDL_Texture *texture = nullptr;
    uint32_t texW = 0, texH = 0;
    uint64_t shownSerial = 0;
    std::vector<uint32_t> frameCopy;
    std::vector<uint32_t> shadedPixels, softwareShown; // (the GPU's picture read back for a shader; the software one)

    // (a touch screen's controls: touch.h; their picture over the whole window, as it was last given)
    TouchControls touch;
    // The mouse pointer hidden while it is still (recomp-common's idle_cursor.h), and kept while something takes the mouse
    recomp::sdl::IdleMouse idleMouse;
    touch.SetFolder(port.opt.settingsPath);
    // (a finger on the menu, where nothing is drawn for touch: a tap is a click, up and down go through the rows)
    struct {
        SDL_FingerID id = 0;
        float x = 0, y = 0, passed = 0;
        bool moved = false;
    } finger;
    // (how the settings are opened, told after the logos: welcome.h)
    Welcome welcome;
    std::vector<uint32_t> welcomePicture;
    bool welcomeTap = false;
    unsigned welcomePasses = 0;
    // (a newer version: asked about after the logos, update_prompt.h; told in a corner where that cannot be)
    UpdatePrompt updatePrompt;
    std::vector<uint32_t> updatePicture;
    float pointX = 0, pointY = 0; // (the mouse or a finger over it, in the window's pixels: 1 moved, 2 pressed)
    int pointed = 0;
    bool updateToast = false, logosSeen = false;
    // The picture's resolution (the Display page), and the state of the update last told of
    AutoQuality autoQuality;
    autoQuality.Load(port.opt.settingsPath);
    int shownResolution = satrecomp::FeatureValue("resolution");
    bool shownAhead = satrecomp::FeatureOn("responsive");
    int cushion = 0, dry = 0, dryAll = 0; // (the sound kept in hand, in ms, and how often there was none left: of late, and since the start)
    double workSum = 0;
    uint64_t presentNs = 0, shownAt = 0;
    EvenShow evenShow;
    static const bool shownAtOnce = getenv("SATRECOMP_SHOW_AT_ONCE") != nullptr; // (to compare)
    static const double heavy = getenv("SATRECOMP_HEAVY") ? atof(getenv("SATRECOMP_HEAVY")) * 1e6 : 0; // (tests: every other frame so much longer, in ms)
    uint64_t dryAt = 0;
    update::State updateTold = update::State::Idle;
    int updatePercent = -1;
    if (update::Possible() && !satrecomp::FeatureValue("look_for_updates") && !port.online) {
        update::Look();
    }
    std::vector<uint32_t> touchPicture;
    int touchWidth = 0, touchHeight = 0;
    SDL_Texture *touchTexture = nullptr; // (the software picture's: the controls over it)
    bool touchGiven = false;             // (the GPU's or the shader's window has the controls as they are now)
    // Where the picture goes in the shader's window (on the CRT, a picture of the CPU's in place of the game's by its own
    // lines: the menu's, the CRT picture's grid)
    auto shadedWhere = [&](uint32_t width, uint32_t height, bool shade) {
        int wide = 0, high = 0;
        shading.Size(wide, high);
        return port.gpu && !(onCrt && !shade) ? port.gpu->Fit(wide, high)
                                              : satrecomp::video::FitPicture(wide, high, static_cast<float>(width), static_cast<float>(height), 4.0f / 3.0f,
                                                                             satrecomp::FeatureValue("display_scaling"), shapeNow());
    };
    // The picture shown in an OpenGL window through the preset (`shade` false: the menu, only fitted, smoothly)
    auto showShaded = [&](const uint32_t *pixels, uint32_t width, uint32_t height, bool shade) {
        shadeThread.Wait();
        shading.Show(pixels, static_cast<int>(width), static_cast<int>(height), shadedWhere(width, height, shade), shade);
    };
    // The software picture through the SDL renderer, fitted as the Display page says
    auto showSoftware = [&]() {
        if (!renderer) {
            return;
        }
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        if (texture) {
            int wide = 0, high = 0;
            SDL_GetCurrentRenderOutputSize(renderer, &wide, &high);
            const int scaling = satrecomp::FeatureValue("display_scaling");
            SDL_SetTextureScaleMode(texture, scaling == 2 ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
            const SDL_FRect where = satrecomp::video::FitPicture(wide, high, static_cast<float>(texW), static_cast<float>(texH), 4.0f / 3.0f, scaling,
                                                                 shapeNow());
            SDL_RenderTexture(renderer, texture, nullptr, &where);
        }
        if (touchTexture) {
            SDL_RenderTexture(renderer, touchTexture, nullptr, nullptr);
        }
        SDL_RenderPresent(renderer);
    };
    shading.keepLast = !testSteps.empty(); // (for SATRECOMP_WINDOW_KEYS' SHOT)

    // The in-game menu, with the controls of the other ports (recomp-common/menu_sdl.h): opened and closed by Esc,
    // F1, Tab (unless the game has it), a gamepad's Back (Select), its Guide, or its left stick's click
    // (the game is left from its "Quit game"). While it is open the game stands still and the pad, the keys and the
    // mouse work the menu; buttons held as it closes do not reach the game until let go.
    uint16_t previousPad = 0, heldAtClose = 0;
    port.menu.Shared().SetFont(SystemFont());
    recomp::sdl::MenuChord chord;  // a gamepad's Start and Back together (held: neither is a press in the menu)
    MenuHold menuHold;             // (Back held a second opens and closes the menu)
    bool testBack = false;         // (tests: BACK=1 and BACK=0, a gamepad's Back held and let go)
    recomp::QuitPress quitPress;   // (Quit to launcher's key or button: nothing until chosen)
    recomp::MenuRepeat menuRepeat; // (the arrows held go on through the rows and the choices)
    std::vector<uint32_t> menuBase, menuPicture;
    uint32_t menuWidth = 0, menuHeight = 0;
    bool menuDirty = false;
    // (online: the match's menu on the readout: whether it is set there, and its picture with alpha as last drawn)
    bool matchPanel = false;
    std::vector<uint32_t> matchOver;
    int matchWidth = 0, matchHeight = 0;
    uint64_t matchSerial = 1, matchDrawn = 0;
    auto toggleMenu = [&]() {
        if (port.online) {
            // (online: the match's own menu, over the game, which goes on for both players: drawn on the readout below.
            // While the other player is looked for, opening it stops looking: the waiting screen)
            if (port.menu.IsOpen()) {
                port.menu.Close();
            } else {
                port.menu.OpenMatch();
            }
            menuDirty = true;
            return;
        }
        if (port.menu.IsOpen()) {
            port.menu.Close();
        } else if (port.MenuPicture(menuBase, menuWidth, menuHeight)) {
            if (onCrt) {
                // (on the CRT, on the Saturn's own pixels, its lines as shown: the letters stretched as the game's are)
                int columns = 320;
                double rate = 0;
                port.ScreenMode(columns, rate, true);
                Shrink(menuBase, menuWidth, menuHeight, static_cast<uint32_t>(columns), menuHeight > 300 ? menuHeight / 2 : menuHeight);
            } else {
                // (through a shader, or smoothed from a fixed resolution, the game is drawn smaller than it is shown: at the
                // Saturn's own size, or a few times it. The menu would be drawn that small too and blown up with it. So the
                // picture is first made as large as it is shown, each of its pixels a block, and the menu drawn on that at
                // the window's own pixels. The software picture is drawn at its own size whatever the window: left so.)
                SDL_FRect where{};
                int wide = 0, high = 0;
                if (shaded) {
                    shading.Size(wide, high);
                    where = port.gpu ? port.gpu->Fit(wide, high)
                                     : satrecomp::video::FitPicture(wide, high, static_cast<float>(menuWidth), static_cast<float>(menuHeight), 4.0f / 3.0f,
                                                                    satrecomp::FeatureValue("display_scaling"), shapeNow());
                } else if (port.gpu) {
                    SDL_GetWindowSizeInPixels(window, &wide, &high);
                    where = port.gpu->Fit(wide, high);
                }
                const uint32_t shownWidth = static_cast<uint32_t>(std::lround(where.w)), shownHeight = static_cast<uint32_t>(std::lround(where.h));
                if ((shaded || port.gpu) && shownWidth > menuWidth && shownHeight > menuHeight &&
                    menuBase.size() >= static_cast<size_t>(menuWidth) * menuHeight) {
                    std::vector<uint32_t> large(static_cast<size_t>(shownWidth) * shownHeight);
                    if (!shaded) { // (softened up, as the window shows it)
                        const float sx = static_cast<float>(menuWidth) / static_cast<float>(shownWidth), sy = static_cast<float>(menuHeight) / static_cast<float>(shownHeight);
                        for (uint32_t y = 0; y < shownHeight; y++) {
                            const float fy = std::max((static_cast<float>(y) + 0.5f) * sy - 0.5f, 0.0f);
                            const uint32_t y0 = static_cast<uint32_t>(fy), y1 = std::min(y0 + 1, menuHeight - 1), wy = static_cast<uint32_t>((fy - static_cast<float>(y0)) * 256);
                            const uint32_t *one = menuBase.data() + static_cast<size_t>(y0) * menuWidth, *two = menuBase.data() + static_cast<size_t>(y1) * menuWidth;
                            const auto mix = [](uint32_t a, uint32_t b, uint32_t w) {
                                return (((a & 0xFF00FF) * (256 - w) + (b & 0xFF00FF) * w) >> 8 & 0xFF00FF) | (((a >> 8 & 0xFF) * (256 - w) + (b >> 8 & 0xFF) * w) & 0xFF00) | 0xFF000000u;
                            };
                            for (uint32_t x = 0; x < shownWidth; x++) {
                                const float fx = std::max((static_cast<float>(x) + 0.5f) * sx - 0.5f, 0.0f);
                                const uint32_t x0 = static_cast<uint32_t>(fx), x1 = std::min(x0 + 1, menuWidth - 1), wx = static_cast<uint32_t>((fx - static_cast<float>(x0)) * 256);
                                large[static_cast<size_t>(y) * shownWidth + x] = mix(mix(one[x0], one[x1], wx), mix(two[x0], two[x1], wx), wy);
                            }
                        }
                    }
                    for (uint32_t y = 0; shaded && y < shownHeight; y++) {
                        const uint32_t *row = menuBase.data() + static_cast<size_t>(y * menuHeight / shownHeight) * menuWidth;
                        uint32_t *to = large.data() + static_cast<size_t>(y) * shownWidth;
                        for (uint32_t x = 0; x < shownWidth; x++) {
                            to[x] = row[x * menuWidth / shownWidth];
                        }
                    }
                    menuBase = std::move(large);
                    menuWidth = shownWidth;
                    menuHeight = shownHeight;
                }
            }
            port.menu.touchEditable = touch.CanEdit();
            port.menu.Open(true);
            menuDirty = true;
        }
    };
    // Where the menu's picture is in the window, in the window's pixels, as each way of showing it puts it there (for
    // the mouse): the GPU's (the swapchain's size), the software one (the SDL renderer's output, in the window's
    // points when the window has no high pixel density), or through a shader (the OpenGL window's pixels)
    auto menuPlace = [&]() {
        recomp::sdl::MenuPlace place;
        place.width = static_cast<int>(menuWidth);
        place.height = static_cast<int>(menuHeight);
        const int scaling = satrecomp::FeatureValue("display_scaling"), shape = shapeNow();
        SDL_FRect where{};
        int wide = 0, high = 0;
        if (shaded) {
            shading.Size(wide, high);
            where = port.gpu ? port.gpu->Fit(wide, high)
                             : satrecomp::video::FitPicture(wide, high, static_cast<float>(menuWidth), static_cast<float>(menuHeight), 4.0f / 3.0f, scaling, shape);
        } else if (port.gpu) {
            SDL_GetWindowSizeInPixels(window, &wide, &high);
            where = port.gpu->Fit(wide, high);
        } else if (renderer) {
            SDL_GetCurrentRenderOutputSize(renderer, &wide, &high);
            where = satrecomp::video::FitPicture(wide, high, static_cast<float>(texW), static_cast<float>(texH), 4.0f / 3.0f, scaling, shape);
            // (the renderer's output to the window's pixels, should they differ)
            int pixelsWide = 0, pixelsHigh = 0;
            SDL_GetWindowSizeInPixels(window, &pixelsWide, &pixelsHigh);
            if (wide > 0 && high > 0 && pixelsWide > 0 && pixelsHigh > 0) {
                const float sx = static_cast<float>(pixelsWide) / static_cast<float>(wide), sy = static_cast<float>(pixelsHigh) / static_cast<float>(high);
                where = {where.x * sx, where.y * sy, where.w * sx, where.h * sy};
            }
        }
        place.x = where.x;
        place.y = where.y;
        place.w = where.w;
        place.h = where.h;
        return place;
    };
    // For practice: the reset point (F2 sets it, F3 or the right stick's click goes back to it), the game
    // stopped (P, or F4) and gone on a frame at a time (O, or F8), and its speed (- and =, or the menu). A note at
    // the top says what was done, for a while. P and O are the game's when a player has them; O is the free
    // camera's (farther) while a game's free camera is on (Game::lookOn), F8 is the frame step's then.
    bool paused = false, stepFrame = false;
    int speedCredit = 0; // (the game's frames owed: Menu::Rate's frames each tick of the screen's, one run per `ticks`)
    auto pauseKey = [&](SDL_Scancode key) {
        return key == SDL_SCANCODE_F4 || (key == SDL_SCANCODE_P && !KeyBound(SDL_SCANCODE_P));
    };
    auto oSteps = [&]() {
        return !KeyBound(SDL_SCANCODE_O) && !(satrecomp::TheGame().lookOn && satrecomp::TheGame().lookOn());
    };
    auto stepKey = [&](SDL_Scancode key) {
        return key == SDL_SCANCODE_F8 || (key == SDL_SCANCODE_O && oSteps());
    };
    uint64_t noteUntil = 0;
    std::string noteShown;
    auto showNote = [&](const std::string &text) {
        noteShown = text;
        SetHudNote(text);
    };
    auto note = [&](const std::string &text) {
        showNote(text);
        noteUntil = SDL_GetTicksNS() + 1'500'000'000ull;
    };
    // Save state, Load state, the slot before and after: F5, F9, F6 and F7, or the player's keys and buttons (the Controllers
    // page's); the slot's words are the menu's
    recomp::StatePresses statePresses;
    auto stateKey = [&](unsigned press) {
        const int slot = port.menu.Slot();
        std::string error;
        if (press & recomp::kStateSave) {
            const bool saved = port.SaveState(port.StatePath(slot), error);
            port.menu.ForgetSlots(); // (the slot's words asked again)
            if (!saved) {
                fprintf(stderr, "state %d: %s\n", slot, error.c_str());
            }
            note(saved ? "STATE SAVED  SLOT " + std::to_string(slot) : "STATE NOT SAVED");
        } else if (press & recomp::kStateLoad) {
            const bool loaded = port.LoadState(port.StatePath(slot), error);
            if (!loaded) {
                fprintf(stderr, "state %d: %s\n", slot, error.c_str());
            }
            note(loaded ? "STATE LOADED  SLOT " + std::to_string(slot) : "NO STATE IN SLOT " + std::to_string(slot));
        } else if (press & (recomp::kStateSlotPrev | recomp::kStateSlotNext)) {
            port.menu.SetSlot(slot + (press & recomp::kStateSlotNext ? 1 : -1));
            std::string line = port.menu.SlotLine(port.menu.Slot());
            for (char &c : line) { // (the readout's writing has capitals alone)
                c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
            }
            note(line);
        }
    };
    auto resetPoint = [&](bool set) {
        std::string error;
        if (set ? port.SetResetPoint(error) : port.GoToResetPoint(error)) {
            note(set ? "RESET POINT SET" : "RESET");
        } else {
            note(error);
        }
    };
    auto speedNote = [&]() {
        return "SPEED " + port.menu.SpeedName();
    };

    // The controls laid out for the window as it is and the picture's place in it, and given to what shows them
    auto showTouch = [&]() {
        int wide = 0, high = 0;
        SDL_FRect where{};
        if (shaded) {
            shading.Size(wide, high);
        } else if (renderer) {
            SDL_GetCurrentRenderOutputSize(renderer, &wide, &high);
        } else {
            SDL_GetWindowSizeInPixels(window, &wide, &high);
        }
        if (port.gpu) {
            where = port.gpu->Fit(wide, high);
        } else {
            where = satrecomp::video::FitPicture(wide, high, texW ? static_cast<float>(texW) : 320.0f, texH ? static_cast<float>(texH) : 224.0f,
                                                 4.0f / 3.0f, satrecomp::FeatureValue("display_scaling"), shapeNow());
        }
        touch.Layout(wide, high, where);
        if (touch.TakePicture(touchPicture, touchWidth, touchHeight)) {
            touchGiven = false;
            if (touchTexture) {
                SDL_DestroyTexture(touchTexture);
                touchTexture = nullptr;
            }
        }
        if (!touchGiven) {
            touchGiven = true;
            const uint32_t *pixels = touchPicture.empty() ? nullptr : touchPicture.data();
            if (shaded) {
                shadeThread.Wait();
                shading.SetOverlay(pixels, touchWidth, touchHeight);
            } else if (port.gpu) {
                port.gpu->SetWindowLayer(pixels, static_cast<uint32_t>(touchWidth), static_cast<uint32_t>(touchHeight));
            }
        }
        if (renderer && !shaded && !port.gpu && !touchPicture.empty() && !touchTexture) {
            touchTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, touchWidth, touchHeight);
            if (touchTexture) {
                SDL_UpdateTexture(touchTexture, nullptr, touchPicture.data(), touchWidth * static_cast<int>(sizeof(uint32_t)));
                SDL_SetTextureBlendMode(touchTexture, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
            }
        }
    };

    // (the time of a frame of the Saturn's as its picture is now: 59.83 a second, 59.94 interlaced, with 352 dots a
    // line; Port::ScreenMode)
    double frameNs = 1e9 / 59.8261;
#ifdef __ANDROID__
    const bool speedLog = true;
#else
    const bool speedLog = getenv("SATRECOMP_SPEED_LOG") != nullptr;
#endif
    uint64_t speedFrom = SDL_GetTicksNS(), speedPass = speedFrom, speedLongest = 0, speedFrame = 0;
    uint64_t nextFrame = SDL_GetTicksNS();
    recomp::FrameTimeGraph frameTime; // (the Frame time graph: recomp-common/frame_time.h)
    uint64_t frameTimeAt = 0;         // (when the last frame counted was done)
    bool running = true;
    // The CRT picture (the menu's command: recomp-common's crt_picture.h): a test grid in place of the game, which
    // doesn't run meanwhile; the player's presses its own
    recomp::sdl::CrtPictureAdjust crtPicture;
    // The menu's Set up buttons (recomp-common's button_panel.h): over the menu, which stays open, every key and
    // gamepad event its until it closes; what it sets goes into the bindings at once and into settings.ini
    recomp::sdl::ButtonSetup buttonSetup;
    auto buttonSetupEvent = [&](const SDL_Event &ev) {
        switch (ev.type) {
        case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: case SDL_EVENT_TEXT_INPUT:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_WHEEL:
            break;
        default:
            return false; // (a window's, a gamepad coming or going, quitting: as always)
        }
        const recomp::sdl::MenuPlace place = menuPlace();
        const recomp::sdl::ButtonSetup::Result result = buttonSetup.Event(ev, window, &place);
        menuDirty = true;
        if (result == recomp::sdl::ButtonSetup::Result::Done) {
            const bool gamepad = buttonSetup.Gamepad();
            const auto changed = recomp::sdl::ApplyButtonSetup(g_bindings, BindingTable(), buttonSetup.Player(), gamepad, buttonSetup.Given());
            if (!changed.empty() && !port.opt.settingsPath.empty()) {
                recomp::Ini file(port.opt.settingsPath);
                file.load();
                for (const auto &[player, action] : changed) {
                    file.set(recomp::BindingSection(gamepad, player), BindingTable().actions[action].name,
                             gamepad ? recomp::PadText(g_bindings.pad[player][action]) : recomp::KeyText(g_bindings.key[player][action]));
                }
                file.save();
            }
            port.menu.Note(recomp::i18n::Tr(changed.empty() ? "Your buttons are as they were." : "Your buttons are set."));
        }
        return true;
    };
    std::vector<uint32_t> crtGrid;
    auto crtPress = [&](recomp::sdl::CrtAction action) {
        using Result = recomp::sdl::CrtPictureAdjust::Result;
        const Result result = crtPicture.Press(action, SDL_GetTicksNS());
        if (result == Result::Kept) {
            recomp::sdl::SaveCrtGeometry(crtPicture.Now());
            if (crtPicture.Applied() != crtPicture.Now()) {
                arcade.SetGeometry(crtPicture.Now());
            }
        } else if (result == Result::Cancelled && crtPicture.Applied() != crtPicture.Was()) {
            arcade.SetGeometry(crtPicture.Was());
        }
        if (result != Result::Open) {
            nextFrame = SDL_GetTicksNS();
            arcade.Menu(); // (its time not the game's)
        }
    };
    // (an event of the CRT picture's: true where it took it)
    auto crtEvent = [&](const SDL_Event &ev) {
        using recomp::sdl::CrtAction;
        if (ev.type == SDL_EVENT_KEY_DOWN) {
            switch (ev.key.scancode) {
            case SDL_SCANCODE_LEFT: crtPress(CrtAction::Left); break;
            case SDL_SCANCODE_RIGHT: crtPress(CrtAction::Right); break;
            case SDL_SCANCODE_UP: crtPress(CrtAction::Up); break;
            case SDL_SCANCODE_DOWN: crtPress(CrtAction::Down); break;
            case SDL_SCANCODE_Q: crtPress(CrtAction::Narrower); break;
            case SDL_SCANCODE_E: crtPress(CrtAction::Wider); break;
            case SDL_SCANCODE_DELETE: case SDL_SCANCODE_BACKSPACE: crtPress(CrtAction::Reset); break;
            case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: if (!ev.key.repeat) crtPress(CrtAction::Keep); break;
            case SDL_SCANCODE_ESCAPE: if (!ev.key.repeat) crtPress(CrtAction::Cancel); break;
            default: break;
            }
            return true;
        }
        if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
            switch (ev.gbutton.button) {
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: crtPress(CrtAction::Left); break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: crtPress(CrtAction::Right); break;
            case SDL_GAMEPAD_BUTTON_DPAD_UP: crtPress(CrtAction::Up); break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: crtPress(CrtAction::Down); break;
            case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: crtPress(CrtAction::Narrower); break;
            case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: crtPress(CrtAction::Wider); break;
            case SDL_GAMEPAD_BUTTON_WEST: crtPress(CrtAction::Reset); break;
            case SDL_GAMEPAD_BUTTON_SOUTH: crtPress(CrtAction::Keep); break;
            case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_BACK: crtPress(CrtAction::Cancel); break;
            default: break;
            }
            return true;
        }
        return ev.type == SDL_EVENT_KEY_UP || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP || ev.type == SDL_EVENT_GAMEPAD_AXIS_MOTION ||
               ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP || ev.type == SDL_EVENT_TEXT_INPUT;
    };
    // Online play (online.h): the other player looked for first, with the window up (the waiting screen below)
    if (port.online) {
        port.online->game.hashFile = port.hashFile; // (--hash-log: each frame's hash once both players' controls are known)
    }
    if (port.online && !port.online->Start()) {
        fprintf(stderr, "online: %s\n", port.online->why.c_str());
        if (!testHidden) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, port.online->gameName.c_str(), port.online->why.c_str(), window);
        }
        port.quit = true;
    }
    std::vector<uint32_t> waitPicture;
    double workNs = 0; // (the last frame's work, 0 when it was not one at the game's own pace)
    uint64_t pass = 0, loggedFrame = ~0ull;
    const uint64_t startedAt = SDL_GetTicksNS();
    std::string logged;
    while (running && !port.quit && (port.opt.frames == 0 || port.frame < port.opt.frames)) {
        SDL_Event ev;
        pass++;
        idleMouse.Frame(port.menu.IsOpen() || crtPicture.IsOpen() || buttonSetup.IsOpen());
        // The Display page as it is now (the menu may change it): the shader, for which the window is made again when it
        // goes from none to one or back (an OpenGL window, or the GPU's); the picture's fit, below
        if (const int shader = satrecomp::FeatureValue("display_shader"); shader != shownShader) {
            shownShader = shader;
            const std::string wanted = port.ShaderPreset();
            if (wanted != preset) {
                std::string error;
                if (shaded && !wanted.empty()) {
                    shadeThread.Wait();
                    if (shading.Load(wanted, error)) {
                        preset = wanted;
                    } else {
                        fprintf(stderr, "shader: %s\n", error.c_str());
                    }
                } else {
                    int wide = 0, high = 0;
                    SDL_GetWindowSize(window, &wide, &high);
                    const SDL_WindowFlags full = g_borderless.IsFullScreen(window) ? SDL_WINDOW_FULLSCREEN : 0;
                    if (texture) {
                        SDL_DestroyTexture(texture);
                        texture = nullptr;
                    }
                    if (touchTexture) {
                        SDL_DestroyTexture(touchTexture);
                        touchTexture = nullptr;
                    }
                    touchGiven = false;
                    closeWindow();
                    preset = wanted;
                    if (!openWindow(wide, high, full)) {
                        break;
                    }
                    shownSerial = 0;
                    menuDirty = true;
                }
            }
        }
        // The Saturn's picture as it is now: the frames' pace, and the CRT's mode made again where the game changed its
        // dot clock (ArcadeScreen::SetBoard); on the CRT's mode, the picture fills it (kShapeCrt), the frames are synced
        // to the screen (ArcadeScreen::Paced: VSync on, Shown below) and the menu is compact
        {
            int columns = 320;
            double rate = 0;
            port.ScreenMode(columns, rate, false);
            if (rate > 30.0 && rate < 90.0) {
                frameNs = 1e9 / rate;
            }
        }
        if (CrtOutput() && window) {
            // (and in the log, as it changes)
            static uint32_t loggedWidth = 0, loggedHeight = 0;
            static double loggedRate = 0;
            const uint32_t width = port.videoRenderer ? port.videoRenderer->PictureWidth() : 0, height = port.videoRenderer ? port.videoRenderer->PictureHeight() : 0;
            if (width != loggedWidth || height != loggedHeight || frameNs != loggedRate) {
                loggedWidth = width;
                loggedHeight = height;
                loggedRate = frameNs;
                fprintf(stderr, "crt: the Saturn's picture is %ux%u at %.3f frames a second (frame %llu); the CRT's mode at %.3f Hz\n", width, height,
                        1e9 / frameNs, static_cast<unsigned long long>(port.frame), CrtBoard(port).rate);
            }
            // (a change of the rate kept half a second before the mode is made again: as the game changes its dot clock
            // the display's registers can take another frame to follow, which gives a frame of a rate no mode is for)
            const recomp::sdl::ArcadeBoard now = CrtBoard(port);
            static recomp::sdl::ArcadeBoard pending = now;
            static int pendingFrames = 0;
            if (now.rate != pending.rate) {
                pending = now;
                pendingFrames = 0;
            } else if (pendingFrames < kCrtSettle) {
                pendingFrames++;
            }
            if (now.rate == arcade.Board().rate) {
                arcade.SetBoard(window, now); // (the columns)
            } else if (pendingFrames >= kCrtSettle && port.frame >= kCrtBoot) {
                const bool made = arcade.SetBoard(window, now);
                fprintf(stderr, "crt: the CRT's mode for %.3f Hz from frame %llu%s\n", now.rate, static_cast<unsigned long long>(port.frame),
                        made ? ": made again" : " (not on the CRT's mode: none made)");
            }
        }
        onCrt = arcade.OnArcade(window) || testCrtLook;
        const bool syncScreen = arcade.Paced(window, ArcadeChosen(), false);
        setVsync(syncScreen);
        if (port.gpu) {
            port.gpu->SetFit(satrecomp::FeatureValue("display_scaling"), shapeNow()); // (the Display page's, as the menu may change it)
            const int resolution = satrecomp::FeatureValue("resolution");
            if (resolution != shownResolution) {
                shownResolution = resolution;
                if (!resolution) {
                    autoQuality.Again();
                }
            }
            static constexpr uint32_t kLines[] = {0, 0, 1440, 1080, 900, 720, 540};
            int wide = 0, high = 0;
            SDL_GetWindowSizeInPixels(window, &wide, &high);
            const Quality most = resolution ? Quality{kLines[std::clamp(resolution, 0, 6)], 2} : autoQuality.Now(high);
            const bool aheadAsked = satrecomp::FeatureOn("responsive");
            if (aheadAsked && !shownAhead) { // (chosen again in the menu: tried again)
                autoQuality.SetPlain(false);
            }
            shownAhead = aheadAsked;
            port.aheadTooDear = autoQuality.Plain();
            port.gpu->SetQuality(most.lines, satrecomp::FeatureValue("smooth_edges") ? 0 : most.edges);
            if (testHidden && !shaded && !port.menu.IsOpen()) { // (a hidden window has nothing to present to, which is where the size is taken)
                port.gpu->SizeFor(wide, high);
            }
        }
        if (onCrt != port.menu.Compact()) {
            port.menu.SetCompact(onCrt);
            menuDirty = true;
        }
        for (const TestStep &step : testSteps) {
            if (step.pass != pass) {
                continue;
            }
            static const struct {
                const char *name;
                SDL_Scancode code;
            } kKeys[] = {{"P", SDL_SCANCODE_P}, {"O", SDL_SCANCODE_O}, {"ESC", SDL_SCANCODE_ESCAPE}, {"MINUS", SDL_SCANCODE_MINUS}, {"EQUALS", SDL_SCANCODE_EQUALS}, {"F1", SDL_SCANCODE_F1}, {"F2", SDL_SCANCODE_F2},
                         {"F3", SDL_SCANCODE_F3},  {"F4", SDL_SCANCODE_F4},       {"F5", SDL_SCANCODE_F5},         {"F6", SDL_SCANCODE_F6}, {"F7", SDL_SCANCODE_F7},
                         {"F8", SDL_SCANCODE_F8},  {"F9", SDL_SCANCODE_F9},       {"F10", SDL_SCANCODE_F10},       {"F11", SDL_SCANCODE_F11}, {"F12", SDL_SCANCODE_F12},
                         {"UP", SDL_SCANCODE_UP},  {"DOWN", SDL_SCANCODE_DOWN},   {"LEFT", SDL_SCANCODE_LEFT},     {"RIGHT", SDL_SCANCODE_RIGHT},
                         {"RETURN", SDL_SCANCODE_RETURN}, {"BACKSPACE", SDL_SCANCODE_BACKSPACE}, {"Q", SDL_SCANCODE_Q}, {"E", SDL_SCANCODE_E}};
            if (step.what == "QUIT") {
                running = false;
            } else if (step.what.rfind("MOUSE=", 0) == 0 || step.what.rfind("CLICK=", 0) == 0 || step.what.rfind("RIGHT=", 0) == 0) {
                // (the mouse moved to X Y in the window's points, MOUSE=XxY; and its left or right button pressed there)
                float x = 0, y = 0;
                sscanf(step.what.c_str() + 6, "%fx%f", &x, &y);
                SDL_Event mouse{};
                mouse.type = SDL_EVENT_MOUSE_MOTION;
                mouse.motion.x = x;
                mouse.motion.y = y;
                SDL_PushEvent(&mouse);
                if (step.what[0] != 'M') {
                    mouse = {};
                    mouse.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
                    mouse.button.button = step.what[0] == 'C' ? SDL_BUTTON_LEFT : SDL_BUTTON_RIGHT;
                    mouse.button.down = true;
                    mouse.button.x = x;
                    mouse.button.y = y;
                    SDL_PushEvent(&mouse);
                }
            } else if (step.what.rfind("DOWN=", 0) == 0 || step.what.rfind("DRAG=", 0) == 0 || step.what.rfind("UP=", 0) == 0) {
                // (with SATRECOMP_TOUCH_MOUSE: a finger down, moved or up at X Y in the window's points)
                const size_t at = step.what.find('=') + 1;
                float x = 0, y = 0;
                sscanf(step.what.c_str() + at, "%fx%f", &x, &y);
                SDL_Event mouse{};
                if (step.what[0] == 'D' && step.what[1] == 'R') {
                    mouse.type = SDL_EVENT_MOUSE_MOTION;
                    mouse.motion.state = SDL_BUTTON_LMASK;
                    mouse.motion.x = x;
                    mouse.motion.y = y;
                } else {
                    mouse.type = step.what[0] == 'D' ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
                    mouse.button.button = SDL_BUTTON_LEFT;
                    mouse.button.down = step.what[0] == 'D';
                    mouse.button.x = x;
                    mouse.button.y = y;
                }
                SDL_PushEvent(&mouse);
            } else if (step.what.rfind("BACK=", 0) == 0) {
                testBack = step.what[5] == '1';
            } else if (step.what.rfind("TAP=", 0) == 0 || step.what.rfind("SWIPE=", 0) == 0) {
                // (a finger put down and lifted at X Y in the window's pixels, TAP=XxY; or moved by D up or down before, SWIPE=XxYxD)
                float x = 0, y = 0, by = 0;
                sscanf(step.what.c_str() + step.what.find('=') + 1, "%fx%fx%f", &x, &y, &by);
                int wide = 1, high = 1;
                SDL_GetWindowSizeInPixels(window, &wide, &high);
                for (const SDL_EventType type : {SDL_EVENT_FINGER_DOWN, SDL_EVENT_FINGER_MOTION, SDL_EVENT_FINGER_UP}) {
                    SDL_Event one{};
                    one.type = type;
                    one.tfinger.touchID = 1;
                    one.tfinger.fingerID = 1;
                    one.tfinger.x = x / static_cast<float>(wide);
                    one.tfinger.y = (type == SDL_EVENT_FINGER_DOWN ? y : y + by) / static_cast<float>(high);
                    SDL_PushEvent(&one);
                }
            } else if (step.what == "TOAST") { // (an achievement's, as if just earned)
                AddAchievementToast("Rider's Dozen", "Ride with twelve different riders.");
            } else if (step.what == "TOASTLONG") {
                AddUpdateToast("Version 1.0.2 is out", "Hold Select for the settings, then Game: Update the game.");
            } else if (step.what == "PADNAMES") { // (the buttons named as on an Xbox gamepad)
                g_lastPad = SDL_GAMEPAD_TYPE_XBOXONE;
            } else if (step.what == "EDITTOUCH") {
                port.editTouch = true; // (as the menu's Edit touch layout)
            } else if (step.what.rfind("TOUCHSHOT=", 0) == 0) {
                // (the touch controls' picture alone, over grey, as it was last given)
                if (!touchPicture.empty()) {
                    std::vector<uint32_t> over(touchPicture.size());
                    for (size_t i = 0; i < over.size(); i++) {
                        const uint32_t t = touchPicture[i], keep = 255 - (t >> 24);
                        uint32_t out = 0xFF000000u;
                        for (int shift = 0; shift < 24; shift += 8) {
                            out |= std::min<uint32_t>(((t >> shift) & 0xFF) + 90 * keep / 255, 255) << shift;
                        }
                        over[i] = out;
                    }
                    WritePng(step.what.substr(10).c_str(), over.data(), static_cast<uint32_t>(touchWidth), static_cast<uint32_t>(touchHeight));
                }
            } else if (step.what.rfind("FEATURE=", 0) == 0) {
                const size_t equals = step.what.find('=', 8);
                if (equals != std::string::npos) {
                    satrecomp::SetFeatureValue(step.what.substr(8, equals - 8).c_str(), atoi(step.what.c_str() + equals + 1));
                }
            } else if (step.what.rfind("SHOT=", 0) == 0) {
                // (shaded: what the preset drew, as the window shows it)
                std::vector<uint32_t> drawn;
                int drawnWidth = 0, drawnHeight = 0;
                if (updatePrompt.IsOpen() && !updatePicture.empty()) {
                    int wide = 0, high = 0;
                    SDL_GetWindowSizeInPixels(window, &wide, &high);
                    const uint32_t lines = static_cast<uint32_t>(std::clamp(high, 240, 1080));
                    WritePng(step.what.substr(5).c_str(), updatePicture.data(), static_cast<uint32_t>(updatePicture.size() / lines), lines);
                } else if (welcome.IsOpen() && !welcomePicture.empty()) {
                    int wide = 0, high = 0;
                    SDL_GetWindowSizeInPixels(window, &wide, &high);
                    const uint32_t lines = static_cast<uint32_t>(std::clamp(high, 240, 1080));
                    WritePng(step.what.substr(5).c_str(), welcomePicture.data(), static_cast<uint32_t>(welcomePicture.size() / lines), lines);
                } else if (port.menu.IsOpen() && !menuPicture.empty()) {
                    // (the menu open: the menu's picture, as it was last drawn)
                    WritePng(step.what.substr(5).c_str(), menuPicture.data(), menuWidth, menuHeight);
                } else if (shaded && (shadeThread.Wait(), shading.ReadBack(drawn, drawnWidth, drawnHeight))) {
                    WritePng(step.what.substr(5).c_str(), drawn.data(), static_cast<uint32_t>(drawnWidth), static_cast<uint32_t>(drawnHeight));
                } else {
                    port.SaveShot(step.what.substr(5));
                }
            }
            if (step.what.rfind("MENUKEYS=", 0) == 0) {
                // (the menu's own buttons pressed in turn, as the keys and a gamepad give them: u d l r up, down, left,
                // right; a confirm; b back; q e the tab before and after)
                for (const char key : step.what.substr(9)) {
                    const unsigned bit = key == 'u' ? recomp::kMenuUp : key == 'd' ? recomp::kMenuDown : key == 'l' ? recomp::kMenuLeft
                                       : key == 'r' ? recomp::kMenuRight : key == 'a' ? recomp::kMenuConfirm : key == 'b' ? recomp::kMenuBack
                                       : key == 'q' ? recomp::kMenuTabPrev : key == 'e' ? recomp::kMenuTabNext : 0u;
                    if (updatePrompt.IsOpen()) {
                        menuPressedTest |= bit;
                    } else if (bit && port.menu.IsOpen()) {
                        port.MenuAct(port.menu.Press(bit));
                        menuPressedTest |= bit;
                        menuDirty = true;
                    }
                }
            } else if (step.what.rfind("MENUSHOT=", 0) == 0) {
                // (the picture as shown, the readout and an online match's menu over it)
                port.SaveShot(step.what.substr(9));
            }
            if (step.what.rfind("PRESS=", 0) == 0) { // (any key, by SDL's name for it)
                SDL_Event press{};
                press.type = SDL_EVENT_KEY_DOWN;
                press.key.scancode = SDL_GetScancodeFromName(step.what.c_str() + 6);
                SDL_PushEvent(&press);
            }
            for (const auto &key : kKeys) {
                if (step.what == key.name) {
                    SDL_Event press{};
                    press.type = SDL_EVENT_KEY_DOWN;
                    press.key.scancode = key.code;
                    SDL_PushEvent(&press);
                }
            }
        }
        if (testLog) {
            const std::string now = std::string(port.menu.IsOpen() ? "menu" : paused ? "stopped" : "running") + " speed " + port.menu.SpeedName() + " slot " +
                                    std::to_string(port.menu.Slot()) + " note \"" + noteShown + "\"";
            if (now != logged || (port.frame % 60 == 0 && port.frame != loggedFrame)) {
                logged = now;
                loggedFrame = port.frame;
                fprintf(stderr, "window: pass %llu frame %llu at %.0f ms: %s\n", static_cast<unsigned long long>(pass), static_cast<unsigned long long>(port.frame),
                        static_cast<double>(SDL_GetTicksNS() - startedAt) / 1e6, now.c_str());
            }
        }
        while (SDL_PollEvent(&ev)) {
            idleMouse.Event(ev);
            if (crtPicture.IsOpen() && crtEvent(ev)) {
                continue;
            }
            if (buttonSetup.IsOpen() && buttonSetupEvent(ev)) {
                continue;
            }
            if (updatePrompt.IsOpen()) {
                if ((ev.type == SDL_EVENT_MOUSE_MOTION && ev.motion.which != SDL_TOUCH_MOUSEID && !pointed) ||
                    (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.which != SDL_TOUCH_MOUSEID && ev.button.button == SDL_BUTTON_LEFT)) {
                    const bool moved = ev.type == SDL_EVENT_MOUSE_MOTION;
                    const float density = SDL_GetWindowPixelDensity(window);
                    pointX = (moved ? ev.motion.x : ev.button.x) * density;
                    pointY = (moved ? ev.motion.y : ev.button.y) * density;
                    pointed = moved ? 1 : 2;
                } else if (ev.type == SDL_EVENT_FINGER_DOWN) {
                    int wide = 0, high = 0;
                    SDL_GetWindowSizeInPixels(window, &wide, &high);
                    pointX = ev.tfinger.x * static_cast<float>(wide);
                    pointY = ev.tfinger.y * static_cast<float>(high);
                    pointed = 2;
                }
            }
            welcomeTap |= welcome.IsOpen() && (ev.type == SDL_EVENT_FINGER_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            if (ev.type >= SDL_EVENT_FINGER_DOWN && ev.type <= SDL_EVENT_FINGER_CANCELED && port.menu.IsOpen() && !port.menu.MatchOpen() && !touch.Shown() &&
                (testHidden || SDL_GetTouchDeviceType(ev.tfinger.touchID) == SDL_TOUCH_DEVICE_DIRECT)) {
                const recomp::sdl::MenuPlace place = menuPlace();
                int wide = 0, high = 0;
                SDL_GetWindowSizeInPixels(window, &wide, &high);
                const float px = ev.tfinger.x * static_cast<float>(wide), py = ev.tfinger.y * static_cast<float>(high), row = std::max(place.h / 18.0f, 1.0f);
                const auto mouse = [&](recomp::MenuMouse what, float atX, float atY) {
                    float x = 0, y = 0;
                    place.ToMenu(atX, atY, x, y);
                    port.MenuAct(port.menu.ActionOf(port.menu.Shared().Mouse(what, x, y)));
                    menuDirty = true;
                };
                if (ev.type == SDL_EVENT_FINGER_DOWN && !finger.id) {
                    finger = {ev.tfinger.fingerID, px, py, 0, false};
                    mouse(recomp::MenuMouse::Move, px, py);
                } else if (ev.tfinger.fingerID == finger.id && finger.id) {
                    if (ev.type == SDL_EVENT_FINGER_MOTION) {
                        for (; std::fabs(py - finger.y - finger.passed) >= row; finger.moved = true) {
                            const bool up = py - finger.y < finger.passed; // (the rows go with the finger)
                            finger.passed += up ? -row : row;
                            mouse(up ? recomp::MenuMouse::WheelDown : recomp::MenuMouse::WheelUp, finger.x, finger.y);
                        }
                    } else {
                        const bool tap = ev.type == SDL_EVENT_FINGER_UP && !finger.moved && std::fabs(px - finger.x) < row;
                        const float x = finger.x, y = finger.y;
                        finger = {};
                        if (tap) {
                            mouse(recomp::MenuMouse::Click, x, y);
                            if (!port.menu.IsOpen()) {
                                heldAtClose = previousPad;
                            }
                        }
                    }
                }
                continue;
            }
            if (ev.type == SDL_EVENT_FINGER_UP || ev.type == SDL_EVENT_FINGER_CANCELED) {
                finger = {};
            }
            if (touch.Event(ev) || ((!port.menu.IsOpen() || touch.Editing()) && touch.MouseEvent(ev, window))) {
                continue; // (a finger's: the touch controls')
            }
            // Hotkeys (recomp-common/hotkey.h): while the menu asks for one (H or Y on an option's row), the key or button
            // pressed is the answer, any but those that play the game; in the game, a hotkey steps its option and says
            // what it is now
            if (port.menu.HotkeyListen(ev, [&](recomp::Hotkey hotkey) -> std::string {
                    if (hotkey.key != SDL_SCANCODE_UNKNOWN && KeyBound(hotkey.key)) {
                        return "That key plays the game.";
                    }
                    if (hotkey.button != SDL_GAMEPAD_BUTTON_INVALID && ButtonBound(hotkey.button)) {
                        return "That button plays the game.";
                    }
                    return "";
                })) {
                menuDirty = true;
                continue;
            }
            if (!port.menu.IsOpen()) {
                if (std::string said = port.menu.HotkeyPress(ev); !said.empty()) {
                    for (char &c : said) { // (in capitals, as the rest said at the bottom)
                        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
                    }
                    note(said);
                    continue;
                }
            }
            switch (ev.type) {
            case SDL_EVENT_QUIT:
                port.KeepPicture(); // (the launcher's tile of the game: its last picture)
                running = false;
                break;
            case SDL_EVENT_MOUSE_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_WHEEL:
                if (port.menu.IsOpen() && !port.menu.MatchOpen()) { // (the match's menu: the keys and the gamepad)
                    recomp::Menu::Chosen chosen;
                    if (recomp::sdl::MouseEvent(ev, window, menuPlace(), port.menu.Shared(), chosen)) {
                        port.MenuAct(port.menu.ActionOf(chosen));
                        menuDirty = true;
                        if (!port.menu.IsOpen()) {
                            heldAtClose = previousPad;
                        }
                    }
                }
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: touchGiven = false; break; // (the controls laid out again)
            case SDL_EVENT_KEY_DOWN:
                // (Esc, F1, Tab, a phone's Back: recomp::sdl::MenuKey)
                if (recomp::sdl::MenuKey(ev.key.scancode, !KeyBound(SDL_SCANCODE_TAB)) && !ev.key.repeat) {
                    if (touch.Editing()) {
                        touch.EditDone(); // (Esc or a phone's Back: Done, as it keeps the layout)
                    } else {
                        toggleMenu();
                    }
                } else if (ev.key.scancode == SDL_SCANCODE_F5 || ev.key.scancode == SDL_SCANCODE_F9) {
                    // F5 keeps the game in the slot, F9 goes back to it; F6 / F7: the slot before, the next
                    if (!port.menu.IsOpen() && !port.online) {
                        stateKey(ev.key.scancode == SDL_SCANCODE_F5 ? recomp::kStateSave : recomp::kStateLoad);
                    }
                } else if (ev.key.scancode == SDL_SCANCODE_F2 || ev.key.scancode == SDL_SCANCODE_F3) {
                    if (!port.menu.IsOpen() && !port.online) {
                        resetPoint(ev.key.scancode == SDL_SCANCODE_F2);
                    }
                } else if (pauseKey(ev.key.scancode)) {
                    if (!ev.key.repeat && !port.menu.IsOpen() && !port.online) { // (a match is never stopped)
                        paused = !paused;
                    }
                } else if (stepKey(ev.key.scancode)) {
                    if (!port.menu.IsOpen() && !port.online) {
                        paused = true;
                        stepFrame = true;
                    }
                } else if ((ev.key.scancode == SDL_SCANCODE_MINUS || ev.key.scancode == SDL_SCANCODE_EQUALS) && !port.online) {
                    port.menu.Faster(ev.key.scancode == SDL_SCANCODE_MINUS ? -1 : 1);
                    note(speedNote());
                    menuDirty = true;
                } else if (ev.key.scancode == SDL_SCANCODE_F12 && !ev.key.repeat) {
                    if (!port.menu.IsOpen()) {
                        note(port.Screenshot());
                    }
                } else if (ev.key.scancode == SDL_SCANCODE_F6 || ev.key.scancode == SDL_SCANCODE_F7) {
                    if (port.menu.IsOpen()) {
                        port.menu.SetSlot(port.menu.Slot() + (ev.key.scancode == SDL_SCANCODE_F7 ? 1 : -1));
                        menuDirty = true;
                    } else if (!port.online) {
                        stateKey(ev.key.scancode == SDL_SCANCODE_F7 ? recomp::kStateSlotNext : recomp::kStateSlotPrev);
                    }
                } else if (ev.key.scancode == SDL_SCANCODE_F11 ||
                           (ev.key.scancode == SDL_SCANCODE_RETURN && (ev.key.mod & SDL_KMOD_ALT))) {
                    goFullScreen(!g_borderless.IsFullScreen(window));
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (ButtonBound(ev.gbutton.button)) {
                    // (a button given to the game does only that)
                    // (Back, Select, is the menu's when held: menuHold, below)
                } else if (recomp::sdl::MenuButton(static_cast<SDL_GamepadButton>(ev.gbutton.button))) {
                    toggleMenu();
                } else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK && !port.menu.IsOpen() && !port.online) {
                    resetPoint(port.resetPoint.empty()); // (the first click sets it)
                }
                break;
            case SDL_EVENT_JOYSTICK_ADDED:
            case SDL_EVENT_GAMEPAD_ADDED: {
                // (a joystick SDL has no mapping for is given a generic one: a gamepad from now on, and maybe told of twice)
                const SDL_JoystickID id = ev.type == SDL_EVENT_GAMEPAD_ADDED ? ev.gdevice.which : ev.jdevice.which;
                if ((ev.type == SDL_EVENT_JOYSTICK_ADDED && !recomp::MapUnknownJoystick(id) && !SDL_IsGamepad(id)) || SDL_GetGamepadFromID(id)) {
                    break;
                }
                if (SDL_Gamepad *gp = SDL_OpenGamepad(id)) {
                    gamepads.push_back(gp);
                    padsDirty = true;
                }
                break;
            }
            case SDL_EVENT_GAMEPAD_REMOVED:
                for (auto it = gamepads.begin(); it != gamepads.end(); ++it) {
                    if (SDL_GetGamepadID(*it) == ev.gdevice.which) {
                        SDL_CloseGamepad(*it);
                        gamepads.erase(it);
                        padsDirty = true;
                        break;
                    }
                }
                break;
            default: break;
            }
        }

        if (port.opt.moviePlay.empty()) {
            // Keyboard and player 1's gamepad are player 1; player 2's gamepad is player 2 (who has keys only if
            // some were chosen). Which gamepad is whose: playerPads (the launcher's Controllers page, or the order
            // they were connected); one that plays nobody (Not used, or a third) plays nothing.
            uint16_t pads[kPlayers] = {0, 0};
            const bool *keys = SDL_GetKeyboardState(nullptr);
            if (!(SDL_GetModState() & SDL_KMOD_ALT)) {
                pads[0] |= ReadKeyboard(keys, 0);
                if (pads[0]) {
                    g_lastPad = SDL_GAMEPAD_TYPE_UNKNOWN;
                }
                pads[1] |= ReadKeyboard(keys, 1);
            }
            if (padsDirty) {
                recomp::AssignPads(padChoices, gamepads.data(), static_cast<int>(gamepads.size()), kPlayers, playerPads);
                padsDirty = false;
            }
            for (int i = 0; i < kPlayers; i++) {
                if (playerPads[i]) {
                    const uint16_t held = ReadGamepad(playerPads[i], i);
                    pads[i] |= held;
                    static bool seen = false; // (a gamepad there from the start: its marks, until a key is pressed)
                    if (i == 0 && (held || !seen)) {
                        seen = true;
                        g_lastPad = SDL_GetGamepadType(playerPads[0]);
                        g_lastPad = g_lastPad == SDL_GAMEPAD_TYPE_UNKNOWN ? SDL_GAMEPAD_TYPE_XBOXONE : g_lastPad;
                    }
                }
            }
            // (and the touch screen's, player 1's; its Menu button opens and closes the menu)
#ifdef __ANDROID__
            touch.SetMode(satrecomp::FeatureValue("touch_controls"));
#else
            touch.SetMode(2); // (never drawn over the game)
#endif
            pads[0] |= touch.Read(port.menu.IsOpen());
            if (touch.TakeMenuPress()) {
                toggleMenu();
            }
            if (touch.TakeEscPress() && !port.menu.IsOpen()) {
                toggleMenu(); // (shut: Esc opens it; open: it is the menu's back, touch.Menu)
            }
            uint16_t pressed = pads[0] & ~previousPad;
            previousPad = pads[0];
            // Quit to launcher, a key or button of the Controllers page's (nothing until chosen): quits as the
            // menu's Quit game does
            if (!buttonSetup.IsOpen() && quitPress.Step(recomp::QuitHeld(g_bindings, BindingTable(), keys, SDL_SCANCODE_COUNT, playerPads))) {
                port.KeepPicture(); // (the launcher's tile of the game: its last picture)
                port.quit = true;
            }
            // Save state, Load state, the slot before and after, the player's keys or buttons (nothing until chosen):
            // not with the menu open (it has its own rows)
            if (const unsigned statePress = statePresses.Step(g_bindings, BindingTable(), keys, SDL_SCANCODE_COUNT, playerPads);
                statePress && !port.menu.IsOpen() && !port.online) {
                stateKey(statePress);
            }
            // Start and Back (Select) held together, on a player's gamepad: Back alone is the menu's button (its event
            // above), unless the player gave it to the game: then the two together open the menu. The second of the two to
            // go down is not also a press in the menu, and neither reaches the game until let go.
            if (!buttonSetup.IsOpen() && chord.Step(playerPads, kPlayers)) {
                if (ButtonBound(SDL_GAMEPAD_BUTTON_BACK)) {
                    toggleMenu();
                }
                pressed = 0;
                heldAtClose = previousPad;
            }
            // Back (Select) held a second: the menu opened, or closed, whichever gamepad's; a short press is the game's sources' (Game::selectTap).
            // What is held as it closes does not reach the game until let go.
            {
                bool back = testBack;
                for (SDL_Gamepad *gamepad : gamepads) {
                    back = back || SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_BACK);
                }
                const bool allowed = !ButtonBound(SDL_GAMEPAD_BUTTON_BACK) && !buttonSetup.IsOpen() && !touch.Editing();
                if (menuHold.Step(SDL_GetTicks(), back, allowed)) {
                    SetHudHold(0, 0);
                    port.UpdateHud(); // (off the picture the menu is drawn over)
                    toggleMenu();
                    pressed = 0;
                    heldAtClose = previousPad;
                }
                // (a short press is the game's sources', while it plays)
                if (menuHold.TakeTap() && !port.menu.IsOpen() && satrecomp::TheGame().selectTap) {
                    satrecomp::TheGame().selectTap();
                }
                const bool shown = !port.menu.IsOpen();
                SetHudHold(shown ? menuHold.Filled() : 0, shown ? menuHold.Strength() : 0);
            }
            // The menu's buttons are the same whatever the game's are set to: the arrows, the d-pad and the
            // left stick (and the game's own directions); Space, Enter and A choose; Backspace and B go back.
            // Held, the arrows go on (MenuRepeat), counted from when the menu opened.
            unsigned menuHeld = recomp::sdl::MenuHeld(keys, gamepads.data(), static_cast<int>(gamepads.size()));
            menuHeld |= (previousPad & kPadUp) ? recomp::kMenuUp : 0;
            menuHeld |= (previousPad & kPadDown) ? recomp::kMenuDown : 0;
            menuHeld |= (previousPad & kPadLeft) ? recomp::kMenuLeft : 0;
            menuHeld |= (previousPad & kPadRight) ? recomp::kMenuRight : 0;
            menuHeld |= touch.Menu(); // (the touch screen's)
            unsigned menuPressed = 0;
            if (port.menu.IsOpen() && !buttonSetup.IsOpen()) {
                menuPressed = menuRepeat.Step(menuHeld);
            } else {
                // (what is held as it opens is not a press)
                menuRepeat.m_held = menuHeld;
                menuRepeat.m_frames = 0;
            }
            if (chord.held) {
                menuPressed = 0;
            }
            menuPressedNow = menuPressed | menuPressedTest;
            menuPressedTest = 0;
            menuHeldNow = menuHeld;
            if (port.menu.IsOpen()) {
                if (!buttonSetup.IsOpen()) {
                    if (menuPressed) {
                        port.MenuAct(port.menu.Press(menuPressed));
                        menuDirty = true;
                    } else if (pressed) {
                        port.menu.Note(""); // (a press of something else still takes the note away)
                        menuDirty = true;
                    }
                }
                if (!port.menu.IsOpen()) {
                    heldAtClose = pads[0];
                }
                pads[0] = pads[1] = 0;
            }
            // (the look controls, for a game's free camera: runtime/game.h, Look)
            satrecomp::LookInput look;
            if (!port.menu.IsOpen()) {
                auto key = [&](SDL_Scancode code) {
                    return keys[code] && !KeyBound(code) ? 1.0f : 0.0f;
                };
                look.x = key(SDL_SCANCODE_L) - key(SDL_SCANCODE_J);
                look.y = key(SDL_SCANCODE_K) - key(SDL_SCANCODE_I);
                look.zoom = key(SDL_SCANCODE_U) - key(SDL_SCANCODE_O);
                for (SDL_Gamepad *gamepad : gamepads) {
                    auto axis = [&](SDL_GamepadAxis which) {
                        const float at = SDL_GetGamepadAxis(gamepad, which) / 32767.0f;
                        return std::fabs(at) < 0.2f ? 0.0f : at;
                    };
                    look.x = std::clamp(look.x + axis(SDL_GAMEPAD_AXIS_RIGHTX), -1.0f, 1.0f);
                    look.y = std::clamp(look.y + axis(SDL_GAMEPAD_AXIS_RIGHTY), -1.0f, 1.0f);
                }
            }
            satrecomp::Look() = look;
            heldAtClose &= pads[0];
            port.pad[0] = pads[0] & ~heldAtClose;
            port.pad[1] = pads[1];
        }

        if (audio.stream && silent != port.menu.muted) {
            silent = port.menu.muted;
            SDL_SetAudioStreamGain(audio.stream, silent ? 0.0f : 1.0f);
        }
        if (port.editTouch) {
            port.editTouch = false;
            touch.EditStart(); // (the game stands still while the layout is edited)
        }
        // The CRT picture asked for in the menu: the menu closed, the grid in place of the game (which doesn't run), the
        // mode's whole height
        if (port.crtPictureAsked) {
            port.crtPictureAsked = false;
            if (port.menu.IsOpen()) {
                port.menu.Close();
            }
            crtPicture.Start(arcade.Geometry());
        }
        // Set up buttons asked for in the menu: over it, the menu open beneath (the game stands still)
        if (port.buttonSetupAsked) {
            port.buttonSetupAsked = false;
            if (!port.online) {
                if (!port.menu.IsOpen()) {
                    toggleMenu();
                }
                if (padsDirty) {
                    recomp::AssignPads(padChoices, gamepads.data(), static_cast<int>(gamepads.size()), kPlayers, playerPads);
                    padsDirty = false;
                }
                auto playerOf = [&](SDL_JoystickID id) {
                    for (int p = 0; p < kPlayers; p++) {
                        if (playerPads[p] && SDL_GetGamepadID(playerPads[p]) == id) {
                            return p;
                        }
                    }
                    return -1;
                };
                buttonSetup.Start(
                    ButtonSetupSteps(), kPlayers, playerOf,
                    [&](int player, bool gamepad, int action) {
                        return gamepad
                                   ? recomp::sdl::PanelInput{g_bindings.pad[player][action].button, g_bindings.pad[player][action].axis, SDL_SCANCODE_UNKNOWN}
                                   : recomp::sdl::PanelInput{-1, -1, g_bindings.key[player][action]};
                    },
                    recomp::sdl::PanelLayout{4, 2, true});
            }
        }
        if (buttonSetup.IsOpen() && (!port.menu.IsOpen() || port.online)) {
            buttonSetup = recomp::sdl::ButtonSetup();
        }
        // The update (port/update.h): found, told of as an achievement is; asked for in the menu, how it goes is said there, and
        // the game is left for the installer once it is downloaded
        if (const update::State now = update::Now(); now != updateTold || (now == update::State::Loading && update::Percent() != updatePercent) || port.updateAsked) {
            const bool open = port.menu.IsOpen(), asked = std::exchange(port.updateAsked, false);
            if (updatePrompt.IsOpen()) {
                // (said there, below)
            } else if (now == update::State::Found && now != updateTold && !open) {
                updateToast = true; // (asked about after the logos, or else told of in a corner: below)
            } else if (now == update::State::Found && now != updateTold) {
                port.menu.Refresh();
                port.menu.Note("Version " + update::Version() + " is out: choose Update the game.");
            } else if (now == update::State::Ready && (open || asked)) {
                if (update::Start()) {
                    port.KeepPicture();
                    port.quit = true;
                } else {
                    port.menu.Note("The installer could not be started.");
                }
            } else if (now == update::State::Ready && now != updateTold) {
                AddUpdateToast("The update is ready", "Settings, Game, Update the game: the game closes and installs it.");
            } else if (open) {
                port.menu.Note(now == update::State::Loading    ? "Downloading the update: " + std::to_string(update::Percent()) + "%"
                               : now == update::State::Looking  ? "Asking GitHub..."
                               : now == update::State::UpToDate ? "This is the latest version."
                               : now == update::State::Failed   ? "GitHub could not be reached, or the download failed. Try again later."
                                                                : "");
            }
            updateTold = now;
            updatePercent = update::Percent();
            menuDirty = menuDirty || open;
        }
        if (TakeAchievementSound()) {
            menuSounds.Play(MenuSounds::Leave, port.menu.muted, satrecomp::FeatureOn("mono_sound"));
        }
        if (const int asked = satrecomp::TakeMenuSound(); asked >= 0 && !port.menu.IsOpen()) {
            menuSounds.Play(static_cast<MenuSounds::Cue>(asked), port.menu.muted, satrecomp::FeatureOn("mono_sound"));
        }
        if (const MenuSounds::Cue cue = menuSounds.Step(port.menu.Shared(), buttonSetup.IsOpen(), menuPressedNow, menuHeldNow, (menuPressedNow & recomp::kMenuBack) != 0);
            cue != MenuSounds::None && !port.quit) {
            menuSounds.Play(cue, port.menu.muted, satrecomp::FeatureOn("mono_sound"));
            if (testLog) {
                fprintf(stderr, "menu sound: %s%s\n", MenuSounds::Name(cue), port.menu.muted ? " (muted)" : "");
            }
        }
        // (a picture of the CPU's in place of the game's, whichever way the picture is shown: the menu's, the grid)
        auto showInstead = [&](const uint32_t *pixels, uint32_t width, uint32_t height) {
            if (port.gpu && !shaded) {
                port.gpu->SetOverlay(pixels, width, height);
            } else if (renderer && !shaded) {
                if (!texture || texW != width || texH != height) {
                    if (texture) {
                        SDL_DestroyTexture(texture);
                    }
                    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XBGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(width), static_cast<int>(height));
                    texW = width;
                    texH = height;
                }
                if (texture) {
                    SDL_UpdateTexture(texture, nullptr, pixels, static_cast<int>(width * sizeof(uint32_t)));
                }
            }
        };
        // Online play: while the other player is looked for, a black picture with what is being waited for (Esc stops)
        if (port.online && port.online->state != 1) {
            Online &match = *port.online;
            if (port.menu.IsOpen()) {
                port.menu.Close();
                match.state = -2; // (Esc: no match, and nothing to say)
            }
            match.Wait();
            if (match.state < 0) {
                if (match.state == -1) {
                    fprintf(stderr, "online: %s\n", match.why.c_str());
                    if (!testHidden) {
                        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, match.gameName.c_str(), match.why.c_str(), window);
                    }
                }
                port.quit = true;
                continue;
            }
            if (match.state == 0) {
                const std::vector<std::string> text = match.WaitingText();
                std::vector<satrecomp::HudLine> lines;
                for (size_t i = 0; i < text.size(); i++) {
                    lines.push_back({0.5f, 0.40f + 0.07f * static_cast<float>(i), 0, text[i]});
                }
                SetHudPortLines(lines);
                waitPicture.assign(640 * 480, 0xFF000000u);
                DrawHud(waitPicture.data(), 640, 480);
                SetHudPortLines({});
                showInstead(waitPicture.data(), 640, 480);
                if (shaded) {
                    showShaded(waitPicture.data(), 640, 480, false);
                } else if (port.gpu) {
                    port.gpu->Present(window);
                } else {
                    showSoftware();
                }
                shownSerial = 0;
                SDL_Delay(16);
                nextFrame = SDL_GetTicksNS();
                arcade.Menu();
                continue;
            }
            if (port.gpu) {
                port.gpu->ClearOverlay(); // (the match is on: the game's picture from its first frame)
            }
            fprintf(stderr, "online: the match is on: %s against %s\n", match.net->Name(match.net->Local()).c_str(),
                    match.net->Name(1 - match.net->Local()).c_str());
        }
        // A newer version, after the logos: installed now, or later? Over black, the game standing still
        {
            const bool after = satrecomp::TheGame().logosDone && satrecomp::TheGame().logosDone(), can = !port.online && !onCrt && !updatePrompt.Told();
            if (after && can && update::Now() == update::State::Found && !port.menu.IsOpen() && !welcome.IsOpen()) {
                updateToast = false;
                updatePrompt.Start(SDL_GetTicks(), menuHeldNow, update::Version(), update::OwnVersion());
                pointed = 0;
                menuSounds.Play(MenuSounds::Ask, port.menu.muted, satrecomp::FeatureOn("mono_sound"));
            }
            logosSeen |= after;
            // (it cannot be asked any more, or never could: told of in a corner)
            if (updateToast && !port.menu.IsOpen() && !welcome.IsOpen() && ((logosSeen && !after) || !can || !satrecomp::TheGame().logosDone || port.frame > 60 * 60)) {
                updateToast = false;
                if (update::Now() == update::State::Found) {
                    AddUpdateToast("Version " + update::Version() + " is out", "Hold Select for the settings, then Game: Update the game.");
                }
            }
        }
        if (updatePrompt.IsOpen()) {
            const uint64_t now = SDL_GetTicks();
            int wide = 0, high = 0;
            if (shaded) {
                shading.Size(wide, high);
            } else {
                SDL_GetWindowSizeInPixels(window, &wide, &high);
            }
            const uint32_t lines = static_cast<uint32_t>(std::clamp(high, 240, 1080));
            const uint32_t columns = static_cast<uint32_t>(std::lround(static_cast<double>(lines) * satrecomp::PictureAspect()));
            UpdatePrompt::Answer answer = updatePrompt.Step(now, menuHeldNow, menuPressedNow);
            if (const int how = std::exchange(pointed, 0); how && answer == UpdatePrompt::Answer::None) {
                recomp::sdl::MenuPlace place = menuPlace();
                place.width = static_cast<int>(columns);
                place.height = static_cast<int>(lines);
                float x = 0, y = 0;
                place.ToMenu(pointX, pointY, x, y);
                answer = updatePrompt.Point(now, x, y, how == 2);
            }
            if (answer != UpdatePrompt::Answer::None) {
                menuSounds.Play(answer == UpdatePrompt::Answer::Moved ? MenuSounds::Move : answer == UpdatePrompt::Answer::Install ? MenuSounds::Change : MenuSounds::Back, port.menu.muted,
                                satrecomp::FeatureOn("mono_sound"));
            }
            if (answer == UpdatePrompt::Answer::Install) {
                update::Load();
                updatePrompt.Show(UpdatePrompt::Page::Loading, now);
            } else if (updatePrompt.Shown() == UpdatePrompt::Page::Loading && answer != UpdatePrompt::Answer::Leave) {
                if (const update::State state = update::Now(); state == update::State::Ready && update::Start()) {
                    port.quit = true;
                    continue;
                } else if (state == update::State::Ready || state == update::State::Failed) {
                    updatePrompt.Show(UpdatePrompt::Page::Failed, now);
                }
            }
            if (answer == UpdatePrompt::Answer::Leave || port.menu.IsOpen()) {
                updatePrompt.Close();
                if (testLog) {
                    fprintf(stderr, "window: update left for later, frame %llu\n", static_cast<unsigned long long>(port.frame));
                }
                heldAtClose = previousPad;
                nextFrame = SDL_GetTicksNS();
                if (port.menu.IsOpen()) {
                    menuDirty = true;
                } else if (port.gpu) {
                    port.gpu->ClearOverlay();
                }
                shownSerial = 0;
                continue;
            }
            if (updatePrompt.Draw(updatePicture, static_cast<int>(columns), static_cast<int>(lines), now, update::Percent())) {
                showInstead(updatePicture.data(), columns, lines);
            }
            if (shaded) {
                showShaded(updatePicture.data(), columns, lines, false);
            } else if (port.gpu) {
                port.gpu->Present(window);
            } else {
                showSoftware();
            }
            SDL_Delay(8);
            nextFrame = SDL_GetTicksNS();
            continue;
        }
        // Right after the logos: how the settings are opened, over black, the game standing still
        if (!welcome.Told() && !port.online && !onCrt && !shaded && satrecomp::TheGame().logosDone && satrecomp::TheGame().logosDone() && !port.menu.IsOpen()) {
            welcome.Start(SDL_GetTicks());
            heldAtClose = previousPad;
        }
        if (welcome.IsOpen()) {
            const uint64_t now = SDL_GetTicks();
            if (menuHold.Filled() > 0) {
                welcome.Stay(now);
            }
            if (port.pad[0] || port.pad[1] || welcomeTap) {
                welcome.Leave(now);
            }
            welcomeTap = false;
            const bool over = welcome.Over(now);
            if (over || port.menu.IsOpen()) {
                welcome.Close();
                heldAtClose = previousPad;
                nextFrame = SDL_GetTicksNS();
                if (port.menu.IsOpen()) {
                    menuDirty = true;
                } else if (port.gpu) {
                    port.gpu->ClearOverlay();
                }
                shownSerial = 0;
                continue;
            }
            int wide = 0, high = 0;
            SDL_GetWindowSizeInPixels(window, &wide, &high);
            const uint32_t lines = static_cast<uint32_t>(std::clamp(high, 240, 1080));
            const uint32_t columns = static_cast<uint32_t>(std::lround(static_cast<double>(lines) * satrecomp::PictureAspect()));
            welcome.Draw(welcomePicture, static_cast<int>(columns), static_cast<int>(lines), now, menuHold.Filled());
            showInstead(welcomePicture.data(), columns, lines);
            if (testLog && !(++welcomePasses % 30)) {
                fprintf(stderr, "window: welcome, %u by %u, held %.2f, frame %llu\n", columns, lines, menuHold.Filled(), static_cast<unsigned long long>(port.frame));
            }
            if (port.gpu) {
                port.gpu->Present(window);
            } else {
                showSoftware();
            }
            SDL_Delay(8);
            nextFrame = SDL_GetTicksNS();
            continue;
        }
        if (crtPicture.IsOpen()) {
            recomp::sdl::CrtGeometry due;
            if (crtPicture.Due(SDL_GetTicksNS(), due)) {
                arcade.SetGeometry(due);
            }
            int columns = 320;
            double rate = 0;
            port.ScreenMode(columns, rate, true);
            crtGrid.assign(static_cast<size_t>(columns) * kCrtLines, 0);
            crtPicture.Draw(crtGrid.data(), columns, kCrtLines);
            showInstead(crtGrid.data(), static_cast<uint32_t>(columns), kCrtLines);
            if (shaded) {
                showShaded(crtGrid.data(), static_cast<uint32_t>(columns), kCrtLines, false);
            } else if (port.gpu) {
                port.gpu->Present(window);
            } else {
                showSoftware();
            }
            shownSerial = 0; // (the game's picture put back after it)
            menuDirty = true;
            SDL_Delay(8);
            nextFrame = SDL_GetTicksNS();
            arcade.Menu();
            continue;
        }
        // Online, the match's menu is drawn over the game, which goes on: on the readout (hud.h), as its last panel. The
        // menu is drawn over black and over white, the two telling each pixel's alpha, again when it changes
        if (port.menu.MatchOpen() != matchPanel) {
            matchPanel = port.menu.MatchOpen();
            if (matchPanel) {
                SetHudPanel([&](uint32_t *pixels, int width, int height) {
                    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
                    if (width != matchWidth || height != matchHeight || matchDrawn != matchSerial) {
                        matchWidth = width;
                        matchHeight = height;
                        matchDrawn = matchSerial;
                        matchOver.assign(count, 0xFF000000u);
                        std::vector<uint32_t> white(count, 0xFFFFFFFFu);
                        port.menu.Draw(matchOver.data(), width, height);
                        port.menu.Draw(white.data(), width, height);
                        for (size_t i = 0; i < count; i++) {
                            const uint32_t black = matchOver[i], through = ((white[i] >> 8) & 0xFF) - std::min((white[i] >> 8) & 0xFF, (black >> 8) & 0xFF);
                            const uint32_t alpha = 255 - std::min(255u, through);
                            uint32_t straight = 0;
                            for (int shift = 0; shift < 24; shift += 8) {
                                const uint32_t c = (black >> shift) & 0xFF; // (over black: the colour times its alpha)
                                straight |= (alpha ? std::min(255u, c * 255 / alpha) : 0) << shift;
                            }
                            matchOver[i] = (alpha << 24) | straight;
                        }
                    }
                    for (size_t i = 0; i < count; i++) {
                        // (over what is there, as the readout's own pixels go: hud.cpp, Layer::Put)
                        const uint32_t over = matchOver[i], a = over >> 24;
                        if (!a) {
                            continue;
                        }
                        const uint32_t under = pixels[i], underAlpha = under >> 24, alpha = a + underAlpha * (255 - a) / 255;
                        uint32_t out = alpha << 24;
                        for (int shift = 0; shift < 24; shift += 8) {
                            const uint32_t o = (over >> shift) & 0xFF, u = (under >> shift) & 0xFF;
                            out |= ((o * a + u * underAlpha * (255 - a) / 255) / alpha) << shift;
                        }
                        pixels[i] = out;
                    }
                });
            } else {
                SetHudPanel({});
            }
        }
        if (matchPanel && menuDirty) {
            menuDirty = false;
            matchSerial++;
            HudPanelChanged();
        }
        if (port.menu.IsOpen() && !port.menu.MatchOpen()) {
            // The game's picture as it was, with the menu (or Set up buttons) over it
            if (buttonSetup.IsOpen()) {
                // (drawn each frame: what is held lights up)
                menuPicture = menuBase;
                buttonSetup.Draw(menuPicture.data(), static_cast<int>(menuWidth), static_cast<int>(menuHeight), SDL_GetTicks(), port.menu.Compact(), SystemFont());
                showInstead(menuPicture.data(), menuWidth, menuHeight);
                menuDirty = true; // (the menu again once it closes)
            } else if (menuDirty) {
                menuDirty = false;
                const uint64_t drawFrom = SDL_GetTicksNS();
                menuPicture = menuBase;
                port.menu.Draw(menuPicture.data(), static_cast<int>(menuWidth), static_cast<int>(menuHeight));
                if (testLog) {
                    fprintf(stderr, "window: the menu drawn in %.1f ms\n", (SDL_GetTicksNS() - drawFrom) / 1e6);
                }
                showInstead(menuPicture.data(), menuWidth, menuHeight);
            }
            showTouch();
            if (shaded) {
                showShaded(menuPicture.data(), menuWidth, menuHeight, false);
            } else if (port.gpu) {
                port.gpu->Present(window);
            } else {
                showSoftware();
            }
            SDL_Delay(16); // (about the screen's rate: MenuRepeat counts these)
            nextFrame = SDL_GetTicksNS();
            arcade.Menu(); // (the menu's time is not the game's: the rates measured, and the frame delay's last frame, start again)
            continue;
        }
        if (port.gpu) {
            port.gpu->ClearOverlay();
        }
        shownSerial = port.gpu ? shownSerial : 0; // (the software picture is put back after a menu)

        if (noteUntil && SDL_GetTicksNS() > noteUntil) {
            noteUntil = 0;
        }
        if (!noteUntil) { // (nothing just done to tell of: how things stand)
            const std::string step = oSteps() ? "O" : "F8", go = KeyBound(SDL_SCANCODE_P) ? "F4" : "P";
            showNote(paused ? "PAUSED  " + step + ": A FRAME ON  " + go + ": GO ON" : !port.menu.FullSpeed() ? speedNote() : "");
        }
        // (how many of the game's frames this tick of the screen's: one, stopped none or the one stepped, slowed
        // one every so many ticks, faster several)
        int runs = 0;
        if (touch.Editing()) {
            runs = 0;
            speedCredit = 0;
        } else if (paused) {
            runs = stepFrame ? 1 : 0;
            speedCredit = 0;
        } else {
            const recomp::layout::Speed rate = port.menu.Rate();
            speedCredit += rate.frames;
            while (speedCredit >= rate.ticks) {
                speedCredit -= rate.ticks;
                runs++;
            }
        }
        const bool atPace = runs == 1 && !paused && port.menu.FullSpeed() && !port.opt.unthrottled; // (a frame to count: Frame time graph)
        const uint64_t workFrom = SDL_GetTicksNS();
        if (heavy > 0 && port.frame & 1) {
            while (static_cast<double>(SDL_GetTicksNS() - workFrom) < heavy) {
            }
        }
        stepFrame = false;
        port.stepping = paused; // (a frame at a time: no run-ahead)
        if (port.online) {
            // Online: the frame as the match has it (both players' controls; a rollback first when a guess was wrong)
            Netplay &net = *port.online->net;
            if (!net.ended.empty()) {
                fprintf(stderr, "online: %s\n", net.ended.c_str());
                if (!testHidden) {
                    SDL_ShowSimpleMessageBox(net.failed ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION, port.online->gameName.c_str(),
                                             net.ended.c_str(), window);
                }
                port.KeepPicture();
                port.quit = true;
                continue;
            }
            if (port.opt.frames && port.frame >= port.opt.frames) {
                port.quit = true; // (--frames, for tests: the match left there)
                continue;
            }
            if (!net.Ready(port.frame)) {
                SDL_Delay(1); // (waiting for the other player's controls, or for their side to catch up)
                continue;
            }
            // (this side's player: player 1's keys and gamepad, and player 2's gamepad; with --movie, for tests, the movie's
            // column of this side's player, as headless; nothing while the match's menu is open)
            uint16_t mine = static_cast<uint16_t>(port.pad[0] | port.pad[1]);
            if (!port.playMovie.changes.empty()) {
                const auto it = port.playMovie.changes.upper_bound(port.frame);
                const std::pair<uint16_t, uint16_t> both = it == port.playMovie.changes.begin() ? std::pair<uint16_t, uint16_t>{0, 0} : std::prev(it)->second;
                mine = port.menu.IsOpen() ? 0 : net.Local() == 0 ? both.first : both.second;
            }
            net.Frame(port.online->game, mine);
            runs = 1;
            SetHudPortLines(port.online->Readout());
            if (port.frame % 60 == 0 && window) {
                // (the window's title: the two players, the ping and the delay)
                const std::string one = net.Name(0).empty() ? "Player 1" : net.Name(0), two = net.Name(1).empty() ? "Player 2" : net.Name(1);
                const std::string title = port.online->gameName + " - online: " + one + " vs " + two + ", ping " + std::to_string(net.Ping()) +
                                          " ms, delay " + std::to_string(net.Delay()) + (net.Relayed() ? ", relay" : "");
                SDL_SetWindowTitle(window, title.c_str());
            }
        } else {
            for (int run = 0; run < runs && !port.quit && (port.opt.frames == 0 || port.frame < port.opt.frames); run++) {
                port.RunFrame();
            }
        }
        if (runs == 0 || !port.menu.FullSpeed()) {
            audio.pending.clear(); // (no sound slowed or faster)
        }

        if (audio.stream && !audio.pending.empty()) {
            // Drop audio rather than fall behind when running unthrottled
            if (!port.opt.unthrottled || SDL_GetAudioStreamQueued(audio.stream) < 44100 * 4 / 5) {
                if (satrecomp::FeatureOn("mono_sound")) {
                    MixToMono(audio.pending.data(), audio.pending.size() / 2);
                }
                // (none left while the game ran on: a little silence first, more each time, so that the next late frame is not heard)
                if (atPace && !soundAsBefore) {
                    soundReserve.Before();
                    dry += soundReserve.Shorts() - dryAll;
                    dryAll = soundReserve.Shorts();
                } else if (atPace && SDL_GetAudioStreamQueued(audio.stream) == 0) {
                    const uint64_t now = SDL_GetTicks();
                    dry++;
                    dryAll++;
                    cushion = dryAt && now - dryAt < 30000 ? std::min(cushion + 12, 60) : 8;
                    dryAt = now;
                    const std::vector<int16_t> none(static_cast<size_t>(cushion) * 441 / 10 * 2);
                    SDL_PutAudioStreamData(audio.stream, none.data(), static_cast<int>(none.size() * sizeof(int16_t)));
                }
                SDL_PutAudioStreamData(audio.stream, audio.pending.data(),
                                       static_cast<int>(audio.pending.size() * sizeof(int16_t)));
            }
        }
        audio.pending.clear();

        // (the Frame time graph: the frame's work, not the picture's showing, whose waits are the screen's)
        {
            const uint64_t now = SDL_GetTicksNS();
            frameTime.Frame(atPace ? static_cast<double>(now - workFrom) / 1e6 : 0, static_cast<double>(frameNs) / 1e6,
                            atPace && frameTimeAt ? static_cast<double>(now - frameTimeAt) / 1e6 : 0);
            frameTimeAt = atPace ? now : 0;
            workNs = atPace && !port.online ? static_cast<double>(now - workFrom) : 0;
            workSum += static_cast<double>(now - workFrom);
            SetHudFrameTime(satrecomp::FeatureOn("frame_time_graph") ? &frameTime : nullptr);
        }
        arcade.WorkDone(); // (the frame run; drawing it and showing it are below)
        if (port.gpu) {
            // (a window, not full screen or maximized, takes the picture's shape again when that changes:
            // widescreen switched on or off in the menu)
            static float shownAspect = port.gpu->Aspect();
            if (shownAspect != port.gpu->Aspect()) {
                shownAspect = port.gpu->Aspect();
                if (!g_borderless.IsFullScreen(window) && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED)) {
                    int windowW = 0, windowH = 0;
                    SDL_GetWindowSize(window, &windowW, &windowH);
                    SDL_SetWindowSize(window, static_cast<int>(static_cast<float>(windowH) * shownAspect + 0.5f), windowH);
                }
            }
            port.UpdateHud(); // (the note may have changed while the game stands still)
            showTouch();
            if (shaded) {
                // (the picture at the Saturn's own size, with the readout, read back and drawn through the preset)
                port.gpu->SizeFor(0, 0);
                if (kShadeOnThread) {
                    satrecomp::video::Gpu::Reading reading;
                    shadeThread.Wait(); // (the frame before shown: its read buffer free again)
                    if (port.gpu->StartRead(reading)) {
                        shadeThread.Give(shading, *port.gpu, reading, shadedWhere(reading.width, reading.height, true));
                    }
                } else if (port.gpu->ReadShown(shadedPixels)) {
                    showShaded(shadedPixels.data(), port.gpu->OutputWidth(), port.gpu->OutputHeight(), true);
                }
            } else {
                // (nextFrame: when this frame was to start)
                const uint64_t ready = SDL_GetTicksNS();
                if (atPace && !port.online && !onCrt && !syncScreen && ready > nextFrame && ready - nextFrame < 100'000'000ull) {
                    const uint64_t at = nextFrame + static_cast<uint64_t>(evenShow.Ready(static_cast<double>(ready - nextFrame), static_cast<double>(frameNs)));
                    if (ready < at && !shownAtOnce) {
                        SDL_DelayPrecise(at - ready);
                    }
                } else {
                    evenShow.Rest();
                }
                const uint64_t from = SDL_GetTicksNS();
                port.gpu->Present(window);
                shownAt = SDL_GetTicksNS();
                presentNs = shownAt - from;
            }
        } else {
            showTouch();
            {
                std::lock_guard lock(port.fbMutex);
                static uint64_t hudSerial = 0;
                if ((port.fbSerial != shownSerial || hudSerial != HudShownSerial()) && port.fbWidth && port.fbHeight) {
                    shownSerial = port.fbSerial;
                    hudSerial = HudShownSerial();
                    if (!shaded && (!texture || texW != port.fbWidth || texH != port.fbHeight)) {
                        if (texture) {
                            SDL_DestroyTexture(texture);
                        }
                        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XBGR8888, SDL_TEXTUREACCESS_STREAMING, port.fbWidth, port.fbHeight);
                    }
                    texW = port.fbWidth;
                    texH = port.fbHeight;
                    softwareShown = port.fb;
                    DrawHud(softwareShown.data(), static_cast<int>(texW), static_cast<int>(texH));
                    if (!shaded) {
                        SDL_UpdateTexture(texture, nullptr, softwareShown.data(), static_cast<int>(texW * sizeof(uint32_t)));
                    }
                }
            }
            if (shaded) {
                if (!softwareShown.empty()) {
                    showShaded(softwareShown.data(), texW, texH, true);
                }
            } else {
                showSoftware();
            }
        }

        // (how fast it runs, a line every ten seconds in the log: on Android, where a phone may not keep up, or
        // with SATRECOMP_SPEED_LOG; the frames run against the Saturn's, and the longest pass)
        // (SATRECOMP_TIMES=path: a line a second: what takes the time, and how the sound goes)
        static FILE *times = getenv("SATRECOMP_TIMES") ? fopen(getenv("SATRECOMP_TIMES"), "w") : nullptr;
        if (times) {
            static uint64_t second = 0, passAt = 0;
            static double passMost = 0, work = 0, workMost = 0, shown = 0, shownMost = 0;
            static uint64_t shownLast = 0;
            static double gapMost = 0, uneven = 0;
            static int passes = 0, least = 1 << 20, most = 0, shorts = 0;
            const uint64_t now = SDL_GetTicksNS();
            const int held = audio.stream ? soundReserve.Held() : 0;
            if (!second) {
                SDL_AudioSpec card{};
                int cardPiece = 0;
                if (audio.stream) {
                    SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(audio.stream), &card, &cardPiece);
                }
                const char *way = SDL_GetCurrentAudioDriver(), *name = audio.stream ? SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(audio.stream)) : nullptr;
                fprintf(times, "# sound: %s, %s, %d Hz, %d channels, pieces of %d; %s\n", way ? way : "none", name ? name : "?", card.freq, card.channels, cardPiece,
                        soundAsBefore ? "as before" : "with a reserve");
                fprintf(times, "second;passes;pass_max;work;work_max;present;present_max;held_min;held_max;wanted;shorts;piece;apart;lines;gap_max;uneven;hold\n");
                second = passAt = now;
            }
            passMost = std::max(passMost, static_cast<double>(now - passAt) / 1e6);
            passAt = now;
            work += workNs / 1e6;
            const double gap = shownLast && shownAt ? static_cast<double>(shownAt - shownLast) / 1e6 : frameNs / 1e6;
            shownLast = shownAt;
            gapMost = std::max(gapMost, gap);
            uneven += std::fabs(gap - frameNs / 1e6);
            workMost = std::max(workMost, workNs / 1e6);
            shown += static_cast<double>(presentNs) / 1e6;
            shownMost = std::max(shownMost, static_cast<double>(presentNs) / 1e6);
            least = std::min(least, held);
            most = std::max(most, held);
            passes++;
            if (now - second >= 1'000'000'000ull) {
                double piece = 0, apart = 0;
                soundReserve.Pieces(piece, apart);
                fprintf(times, "%llu;%d;%.1f;%.1f;%.1f;%.1f;%.1f;%d;%d;%d;%d;%.1f;%.1f;%u;%.1f;%.2f;%.1f\n", static_cast<unsigned long long>(now / 1'000'000'000ull), passes, passMost, work / passes, workMost,
                        shown / passes, shownMost, least, most, soundReserve.Wanted(), soundReserve.Shorts() - shorts, piece, apart, port.gpu ? port.gpu->OutputHeight() : 0, gapMost, uneven / passes, evenShow.Hold() / 1e6);
                fflush(times);
                gapMost = uneven = 0;
                shorts = soundReserve.Shorts();
                second = now;
                passMost = work = workMost = shown = shownMost = 0;
                passes = most = 0;
                least = 1 << 20;
            }
        }
        if (speedLog) {
            const uint64_t now = SDL_GetTicksNS();
            speedLongest = std::max(speedLongest, now - speedPass);
            if (now - speedPass > 500'000'000ull) {
                fprintf(stderr, "speed: a pass of %.1f s, the game's work %.1f s of it; menu %s, window %s\n", static_cast<double>(now - speedPass) / 1e9,
                        workNs / 1e9, port.menu.IsOpen() ? "open" : "closed", SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS ? "in front" : "behind");
            }
            speedPass = now;
            if (now - speedFrom >= 10'000'000'000ull) {
                const double seconds = static_cast<double>(now - speedFrom) / 1e9;
                const double rate = static_cast<double>(port.frame - speedFrame) / seconds;
                char line[400]; // (written at once: piece by piece it held the game up for 60 ms on a handheld)
                snprintf(line, sizeof(line), "speed: %.1f frames a second (%.0f%% of the Saturn's), longest pass %.1f ms; the game's work %.1f ms a frame; picture %ux%u; out of sound %d times\n",
                        rate, rate * frameNs / 1e7, static_cast<double>(speedLongest) / 1e6, workSum / 1e6 / static_cast<double>(std::max<uint64_t>(port.frame - speedFrame, 1)),
                        port.gpu ? port.gpu->OutputWidth() : 0, port.gpu ? port.gpu->OutputHeight() : 0, dry);
                fputs(line, stderr);
                workSum = 0;
                dry = 0;
                speedFrom = now;
                speedFrame = port.frame;
                speedLongest = 0;
            }
        }

#ifndef __ANDROID__
        // The Display page's Full screen as changed (the menu cannot, but a settings file can): full screen the other way
        if (window) {
            static bool shownBorderless = BorderlessFullScreen();
            if (BorderlessFullScreen() != shownBorderless) {
                const bool full = g_borderless.IsFullScreen(window);
                goFullScreen(false);
                goFullScreen(full);
                shownBorderless = BorderlessFullScreen();
            }
        }
#endif
        if (syncScreen && !port.opt.unthrottled) {
            // (synced to the screen: the picture just shown waited for its refresh; the frame delay waits before the next)
            nextFrame = arcade.Shown();
        } else if (!port.opt.unthrottled) {
            arcade.BoardPace(onCrt); // (on the CRT's mode, the rate as measured goes in the log)
            nextFrame += static_cast<uint64_t>(frameNs);
            const uint64_t now = SDL_GetTicksNS();
            if (workNs > 0 && port.gpu && !shaded && !onCrt && !(SDL_GetWindowFlags(window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED)) &&
                presentMode(false) != SDL_GPU_PRESENTMODE_VSYNC) {
                autoQuality.Frame(std::max(now, nextFrame), frameNs, workNs, static_cast<double>(presentNs), !satrecomp::FeatureValue("resolution"), satrecomp::FeatureOn("responsive"), dryAll);
            } else {
                autoQuality.Rest();
            }
            if (now < nextFrame) {
                SDL_DelayPrecise(nextFrame - now);
            } else if (now - nextFrame > 100'000'000ull) {
                nextFrame = now; // fell far behind (paused, moved window): don't try to catch up
            }
        }
    }

    if (port.online && port.online->net) {
        port.online->net->Report(true);
        port.online->net->Leave(); // (the other side told)
    }
    if (port.online) {
        port.online->game.hashFile = nullptr;
    }
    port.audioSink = nullptr;
    menuSounds.Close();
    if (audio.stream) {
        if (port.opt.stats) {
            printf("audio: %llu samples, %llu not silent, peak %d of 32768\n", static_cast<unsigned long long>(audio.samples),
                   static_cast<unsigned long long>(audio.heard), audio.peak);
        }
        SDL_DestroyAudioStream(audio.stream);
    }
    for (auto *gp : gamepads) {
        SDL_CloseGamepad(gp);
    }
    if (texture) {
        SDL_DestroyTexture(texture);
    }
    if (touchTexture) {
        SDL_DestroyTexture(touchTexture);
    }
    closeWindow();
    arcade.Close(); // (the refresh clock stopped, the desktop's mode as it was)
    return 0;
}

} // namespace port
