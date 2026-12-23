#define SDL_MAIN_HANDLED
#include <SDL.h>
#include "doja_runtime.hpp"
#include "net_config.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

class Fixture {
public:
    Fixture() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("rmexe-launcher-test-" + std::to_string(stamp));
        require(std::filesystem::create_directory(dir), "could not create isolated test directory");
    }
    ~Fixture() {
        std::error_code error;
        std::filesystem::remove_all(dir, error);
    }
    std::filesystem::path dir;
};

void key(SDL_Keycode code, Uint32 window_id) {
    SDL_Event event{};
    event.type = SDL_KEYDOWN;
    event.key.windowID = window_id;
    event.key.state = SDL_PRESSED;
    event.key.keysym.sym = code;
    event.key.keysym.scancode = SDL_GetScancodeFromKey(code);
    require(SDL_PushEvent(&event) == 1, "could not enqueue menu input");
}

void check_backdrop(rmexe::DojaRuntime& rt, SDL_Renderer* renderer, Uint32 window_id,
                    const std::filesystem::path& cfg_path) {
    using rmexe::Slot;
    Slot size[]{Slot(240), Slot(240)};
    auto image = rt.invoke_external("com/nttdocomo/ui/Image", "createImage", "(II)Lcom/nttdocomo/ui/Image;", size, 2).r;
    auto graphics = rt.invoke_external("com/nttdocomo/ui/Canvas", "getGraphics", "()Lcom/nttdocomo/ui/Graphics;", nullptr, 0).r;
    auto& src = *rt.get(image).img;
    Slot args[]{Slot(graphics), Slot(image), Slot(0), Slot(0)};
    auto draw = [&]() {
        rt.invoke_external("com/nttdocomo/ui/Graphics", "drawImage", "(Lcom/nttdocomo/ui/Image;II)V", args, 4);
        rt.present_screen();
    };
    // Read the center of a 3x HD block away from the startup toast and softkeys.
    SDL_Rect sample{361, 361, 1, 1};
    auto read_pixel = [&]() {
        uint32_t pixel = 0;
        require(SDL_RenderReadPixels(renderer, &sample, SDL_PIXELFORMAT_ARGB8888, &pixel, 4) == 0,
                "cannot read software renderer");
        return pixel & 0xFFFFFFu;
    };
    constexpr int center = 120 * 240 + 120;
    src.argb[center] = 0xFF123456;
    src.hd_text.resize(720 * 720);
    src.hd_text[361 * 720 + 361] = 0xFFABCDEF;
    draw();
    require(read_pixel() == 0xABCDEF, "backdrop lost HD text");
    src.hd_text.clear();
    draw();
    require(read_pixel() == 0x123456, "opaque backdrop retained stale HD text");
    src.argb[center] = 0x00000000;
    draw();
    require(read_pixel() == 0x123456, "transparent pixel overwrote the backdrop");

    // Verify drawString marks HD text dirty rows and a subsequent opaque backdrop clears them cleanly.
    Slot str_args[]{Slot(graphics), Slot(rt.alloc_string("TEST")), Slot(110), Slot(124)};
    rt.invoke_external("com/nttdocomo/ui/Graphics", "drawString", "(Ljava/lang/String;II)V", str_args, 4);
    rt.present_screen();
    src.argb.assign(240 * 240, 0xFF102030u);
    draw();
    require(read_pixel() == 0x102030u, "opaque backdrop did not clear drawString HD text");

    // Verify F10 toggles the on-screen FPS overlay, renders into the top-right corner, and persists to config.
    auto read_file_text = [](const std::filesystem::path& p) {
        std::ifstream f(p);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    auto read_region_changed = [&](uint32_t bg_rgb) {
        SDL_Rect box{540, 6, 176, 36};
        std::vector<uint32_t> pixels(static_cast<size_t>(box.w) * static_cast<size_t>(box.h), 0u);
        require(SDL_RenderReadPixels(renderer, &box, SDL_PIXELFORMAT_ARGB8888,
                                     pixels.data(), box.w * static_cast<int>(sizeof(uint32_t))) == 0,
                "cannot read FPS overlay region");
        for (uint32_t px : pixels) {
            if ((px & 0xFFFFFFu) != bg_rgb) return true;
        }
        return false;
    };
    rt.show_ui_toast("", 0);
    draw();
    require(!read_region_changed(0x102030u), "top-right region should be clean before enabling FPS overlay");
    key(SDLK_F10, window_id);
    rt.poll_events();
    require(read_file_text(cfg_path).find("show_fps_overlay=1") != std::string::npos,
            "F10 did not persist show_fps_overlay=1");
    rt.show_ui_toast("", 0);
    draw();
    require(read_region_changed(0x102030u), "FPS overlay did not render after pressing F10");
    key(SDLK_F10, window_id);
    rt.poll_events();
    require(read_file_text(cfg_path).find("show_fps_overlay=0") != std::string::npos,
            "F10 did not persist show_fps_overlay=0");
    rt.show_ui_toast("", 0);
    draw();
    require(!read_region_changed(0x102030u), "FPS overlay stayed visible after toggling off");

    // Verify 60 FPS repeat-frame cadence survives non-interpolable frames (partial
    // redraws like the 190x127 battle rewards popup, scene/command-count transitions)
    // and blocking waits (Thread.sleep and tight System.currentTimeMillis spin-waits),
    // while 15 FPS mode stays at 1 present per logic tick and locked sleeps never leak
    // half-drawn framebuffer contents.
    auto run_yield_window = [&](int duration_ms) {
        auto end_tp = std::chrono::steady_clock::now() + std::chrono::milliseconds(duration_ms);
        while (std::chrono::steady_clock::now() < end_tp) {
            rt.invoke_external("java/lang/Thread", "yield", "()V", nullptr, 0);
        }
    };
    auto lock_gfx = [&]() {
        Slot gargs[]{Slot(graphics)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "lock", "()V", gargs, 1);
    };
    auto unlock_gfx = [&]() {
        Slot uargs[]{Slot(graphics), Slot(1)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "unlock", "(Z)V", uargs, 2);
    };
    auto set_rgb = [&](int r, int g, int b) {
        Slot cargs[]{Slot(r), Slot(g), Slot(b)};
        int32_t col = rt.invoke_external("com/nttdocomo/ui/Graphics", "getColorOfRGB", "(III)I", cargs, 3).i;
        Slot sargs[]{Slot(graphics), Slot(col)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "setColor", "(I)V", sargs, 2);
    };
    auto fill_rect = [&](int x, int y, int w, int h) {
        Slot rargs[]{Slot(graphics), Slot(x), Slot(y), Slot(w), Slot(h)};
        rt.invoke_external("com/nttdocomo/ui/Graphics", "fillRect", "(IIII)V", rargs, 5);
    };

    // 1) Partial redraw (190x127 = 24,130 px < 240*160 coverage threshold).
    // Tolerate scheduler timer slack by asserting repeat subframes fire (> 1 per tick).
    uint64_t p0 = rt.sdl_present_count();
    lock_gfx();
    set_rgb(0x22, 0x44, 0x66);
    fill_rect(24, 63, 190, 127);
    unlock_gfx();
    run_yield_window(55);
    require(rt.sdl_present_count() - p0 >= 3,
            "partial redraw (rewards popup) failed to maintain 60 FPS repeat presents");
    require(read_pixel() == 0x224466u, "partial redraw color mismatch");

    // 1b) Mid-frame Thread.yield() while Graphics is locked + active toast must NOT
    // expose half-drawn framebuffer contents before unlock().
    lock_gfx();
    set_rgb(0xFF, 0x00, 0xFF);
    fill_rect(0, 0, 240, 240);
    rt.show_ui_toast("LOCKED_CHECK", 30);
    run_yield_window(35);
    require(read_pixel() == 0x224466u,
            "Thread.yield while Graphics locked exposed half-drawn framebuffer");
    rt.show_ui_toast("", 0);
    unlock_gfx();

    // 2) Command-count transition spike (can_interpolate == false).
    uint64_t p1 = rt.sdl_present_count();
    lock_gfx();
    set_rgb(0x33, 0x55, 0x77);
    fill_rect(0, 0, 240, 240);
    for (int i = 0; i < 30; ++i) {
        fill_rect(i * 4, 0, 2, 20);
    }
    unlock_gfx();
    run_yield_window(55);
    require(rt.sdl_present_count() - p1 >= 3,
            "transition command-count spike failed to maintain 60 FPS repeat presents");

    // 3) Locked Thread.sleep(120) pumps repeat frames without exposing half-drawn pixels.
    lock_gfx();
    set_rgb(0x44, 0x66, 0x88);
    fill_rect(0, 0, 240, 240);
    unlock_gfx();
    require(read_pixel() == 0x446688u, "clean pre-sleep backdrop mismatch");
    uint64_t p2 = rt.sdl_present_count();
    lock_gfx();
    set_rgb(0xFF, 0x00, 0xFF);
    fill_rect(0, 0, 240, 240); // Half-drawn sentinel while Graphics is locked.
    Slot sleep_arg[]{Slot(int64_t{120})};
    rt.invoke_external("java/lang/Thread", "sleep", "(J)V", sleep_arg, 1);
    require(rt.sdl_present_count() - p2 >= 3,
            "locked Thread.sleep failed to pump 60 FPS repeat frames");
    require(read_pixel() == 0x446688u,
            "locked Thread.sleep exposed half-drawn framebuffer pixels");
    unlock_gfx();

    // 4) Tight System.currentTimeMillis() spin-wait pumps repeat frames, and on a
    // moving interpolated scene it retires pending subframes so a later yield cannot
    // step the sprite backward.
    auto read_at = [&](int px, int py) {
        SDL_Rect r{px * 3 + 1, py * 3 + 1, 1, 1};
        uint32_t pixel = 0;
        require(SDL_RenderReadPixels(renderer, &r, SDL_PIXELFORMAT_ARGB8888, &pixel, 4) == 0,
                "cannot read moving sprite pixel");
        return pixel & 0xFFFFFFu;
    };
    lock_gfx();
    set_rgb(0x10, 0x10, 0x10);
    fill_rect(0, 0, 240, 240);
    set_rgb(0x00, 0xFF, 0x00);
    fill_rect(40, 100, 16, 16);
    unlock_gfx();
    lock_gfx();
    set_rgb(0x10, 0x10, 0x10);
    fill_rect(0, 0, 240, 240);
    set_rgb(0x00, 0xFF, 0x00);
    fill_rect(56, 100, 16, 16); // Moved +16 px -> active motion interpolation.
    unlock_gfx();
    uint64_t p3 = rt.sdl_present_count();
    int64_t t0 = rt.invoke_external("java/lang/System", "currentTimeMillis", "()J", nullptr, 0).j;
    while (rt.invoke_external("java/lang/System", "currentTimeMillis", "()J", nullptr, 0).j - t0 < 120) {
    }
    require(rt.sdl_present_count() - p3 >= 3,
            "tight currentTimeMillis spin-wait failed to pump 60 FPS repeat frames");
    require(read_at(64, 108) == 0x00FF00u,
            "spin-wait pump did not settle moving sprite at final position");
    rt.invoke_external("java/lang/Thread", "yield", "()V", nullptr, 0);
    require(read_at(64, 108) == 0x00FF00u,
            "Thread.yield after spin-wait pump stepped moving sprite backward");

    // 5) 15 FPS original mode presents only once per logic tick.
    key(SDLK_F3, window_id);
    rt.poll_events();
    uint64_t p4 = rt.sdl_present_count();
    lock_gfx();
    set_rgb(0x10, 0x20, 0x30);
    fill_rect(24, 63, 190, 127);
    unlock_gfx();
    run_yield_window(55);
    require(rt.sdl_present_count() - p4 == 1,
            "15 FPS mode unexpectedly presented extra subframes");
    key(SDLK_F3, window_id);
    rt.poll_events();
}

} // namespace

int main() {
    SDL_SetMainReady();
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    try {
        Fixture fixture;
        rmexe::set_network_server("", false);
        const auto sp = fixture.dir / "synthetic.sp";
        require(static_cast<bool>(std::ofstream(sp, std::ios::binary) << std::string(4096, '\0')),
                "could not write synthetic scratchpad");

        require(SDL_Init(SDL_INIT_VIDEO) == 0, "could not start dummy SDL video");
        // Start at the 3x readback size. Hidden dummy windows may defer a resize.
        auto* window = SDL_CreateWindow("launcher", 0, 0, 240 * 3, 260 * 3, SDL_WINDOW_HIDDEN);
        require(window != nullptr, "could not create launcher window");
        auto* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        require(renderer != nullptr, "could not create launcher renderer");
        const auto window_id = SDL_GetWindowID(window);

        const auto init_runtime = [&](rmexe::DojaRuntime& runtime) {
            runtime.set_data_dir(fixture.dir.string());
            runtime.set_asset_dir(fixture.dir.string());
            runtime.set_config_path((fixture.dir / "controls.cfg").string());
            require(runtime.init((fixture.dir / "unused.jar").string(), sp.string(), "", 3),
                    "could not start runtime using synthetic data");
        };

        for (int trip = 0; trip < 2; ++trip) {
            try {
                auto runtime = std::make_unique<rmexe::DojaRuntime>();
                runtime->set_collection_mode(true);
                runtime->attach_external_sdl(window, renderer);
                init_runtime(*runtime);
                check_backdrop(*runtime, renderer, window_id, fixture.dir / "controls.cfg");
                // Open Settings. Up wraps to Quit; Up again selects Return to Launcher.
                key(SDLK_F1, window_id);
                key(SDLK_UP, window_id);
                key(SDLK_UP, window_id);
                key(SDLK_RETURN, window_id);
                for (int frame = 0; frame < 3; ++frame) runtime->poll_events();
                throw std::runtime_error("Return to Launcher did not unwind game " + std::to_string(trip + 1));
            } catch (const rmexe::ReturnToLauncherException&) {
                // The runtime has already been destroyed, as it is before launcher redraw.
            }
            require(SDL_WasInit(SDL_INIT_VIDEO) != 0, "game shutdown ended launcher SDL video");
            require(SDL_GetWindowFromID(window_id) == window && SDL_GetRenderer(window) == renderer,
                    "game shutdown destroyed launcher handles");
            require(SDL_SetRenderDrawColor(renderer, 10, 30, 50, 255) == 0 &&
                        SDL_RenderClear(renderer) == 0,
                    "launcher cannot draw after return");
            SDL_RenderPresent(renderer);
            // Like the launcher, drain stale SDL events before starting the next game.
            SDL_Event stale{};
            while (SDL_PollEvent(&stale)) {}
        }
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();

        {
            auto runtime = std::make_unique<rmexe::DojaRuntime>();
            runtime->set_collection_mode(false);
            init_runtime(*runtime);
            require(SDL_WasInit(SDL_INIT_VIDEO) != 0, "standalone runtime did not initialize video");
            runtime->shutdown();
            require(SDL_WasInit(0) == 0, "standalone runtime did not shut down SDL");
        }
        std::cout << "Two launcher returns and standalone cleanup passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << ": " << SDL_GetError() << '\n';
        SDL_Quit();
        return 1;
    }
}
