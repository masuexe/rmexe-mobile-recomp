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
    // Wait out startup toast frames so the FPS badge sits cleanly at y = 2..14 in the top-right.
    for (int i = 0; i < 130; ++i) draw();
    auto read_region_changed = [&](uint32_t bg_rgb) {
        for (int y = 6; y <= 40; y += 3) {
            for (int x = 540; x <= 710; x += 6) {
                SDL_Rect pt{x, y, 1, 1};
                uint32_t px = 0;
                require(SDL_RenderReadPixels(renderer, &pt, SDL_PIXELFORMAT_ARGB8888, &px, 4) == 0,
                        "cannot read FPS overlay region");
                if ((px & 0xFFFFFFu) != bg_rgb) return true;
            }
        }
        return false;
    };
    require(!read_region_changed(0x102030u), "top-right region should be clean before enabling FPS overlay");
    key(SDLK_F10, window_id);
    rt.poll_events();
    require(read_file_text(cfg_path).find("show_fps_overlay=1") != std::string::npos,
            "F10 did not persist show_fps_overlay=1");
    for (int i = 0; i < 100; ++i) draw(); // let toggle toast expire so badge sits at top-right y=2
    require(read_region_changed(0x102030u), "FPS overlay did not render after pressing F10");
    key(SDLK_F10, window_id);
    rt.poll_events();
    require(read_file_text(cfg_path).find("show_fps_overlay=0") != std::string::npos,
            "F10 did not persist show_fps_overlay=0");
    for (int i = 0; i < 100; ++i) draw();
    require(!read_region_changed(0x102030u), "FPS overlay stayed visible after toggling off");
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
