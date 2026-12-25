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
    const uint64_t sleep_presents = rt.sdl_present_count() - p2;
    if (sleep_presents < 3) {
        throw std::runtime_error("locked Thread.sleep failed to pump 60 FPS repeat frames (got " +
                                 std::to_string(sleep_presents) + ")");
    }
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
    require(read_file_text(cfg_path).find("high_fps_mode=0") != std::string::npos,
            "First F3 press did not persist high_fps_mode=0 (15 FPS)");
    uint64_t p4 = rt.sdl_present_count();
    lock_gfx();
    set_rgb(0x10, 0x20, 0x30);
    fill_rect(24, 63, 190, 127);
    unlock_gfx();
    run_yield_window(55);
    require(rt.sdl_present_count() - p4 == 1,
            "15 FPS mode unexpectedly presented extra subframes");

    // 6) Second F3 press enters Mode B (60 Hz GBA-Feel) and persists high_fps_mode=2.
    // Verify logic-tick boundary snapshots + exclude-tagging:
    // - Enemy (!excluded) smoothly interpolates 40 -> 44 -> 48 -> 52 -> 56 across sub 0..3
    // - Player (excluded) renders at 0-latency exact position on every sub-tick (140 -> 60 -> 120)
    // - Thread.yield() does NOT pump extra repeat presents during sub-tick mode.
    key(SDLK_F3, window_id);
    rt.poll_events();
    require(rt.gba_feel_active(), "Second F3 press did not activate Mode B (GBA-Feel)");
    require(read_file_text(cfg_path).find("high_fps_mode=2") != std::string::npos,
            "Second F3 press did not persist high_fps_mode=2");

    auto draw_mode_b_frame = [&](int phase, int enemy_x, int player_x) {
        lock_gfx();
        rt.interp_set_subtick_phase(true, phase);
        set_rgb(0x10, 0x10, 0x10);
        fill_rect(0, 0, 240, 240);
        set_rgb(0x00, 0xFF, 0x00);
        fill_rect(enemy_x, 100, 16, 16); // World entity (interpolated from sub == 0 snapshots)
        rt.interp_push_exclude();
        set_rgb(0xFF, 0x00, 0x00);
        fill_rect(player_x, 140, 16, 16); // Player entity (0-latency uninterpolated)
        rt.interp_pop_exclude();
        unlock_gfx();
    };

    rt.show_ui_toast("", 0);
    draw_mode_b_frame(0, 40, 100); // Baseline world tick W(0)
    draw_mode_b_frame(0, 56, 140); // World tick W(1): enemy 40->56 (alpha 0.25 => 44), player 140 (exact)
    require(rt.interp_test_world_any_motion(), "Mode B sub=0 did not detect world sprite motion");
    require(read_at(44 + 8, 108) == 0x00FF00u && read_at(64, 108) == 0x101010u,
            "Mode B sub=0 did not place enemy at alpha=0.25 (x=44)");
    require(read_at(140 + 8, 148) == 0xFF0000u && read_at(100 + 8, 148) == 0x101010u,
            "Mode B sub=0 did not place excluded player at 0-latency x=140");

    uint64_t p5 = rt.sdl_present_count();
    draw_mode_b_frame(1, 56, 60); // Sub-tick 1: enemy stays 56 (alpha 0.50 => 48), player warps to 60 (exact)
    require(read_at(48 + 8, 108) == 0x00FF00u && read_at(45, 108) == 0x101010u,
            "Mode B sub=1 did not preserve world snapshot and advance enemy to alpha=0.50 (x=48)");
    require(read_at(60 + 8, 148) == 0xFF0000u && read_at(140 + 8, 148) == 0x101010u,
            "Mode B sub=1 did not place excluded player at 0-latency x=60");
    run_yield_window(35);
    require(rt.sdl_present_count() - p5 == 1,
            "Mode B sub-tick unexpectedly pumped duplicate Thread.yield presents");

    draw_mode_b_frame(2, 56, 120); // Sub-tick 2: enemy alpha 0.75 => 52, player warps to 120 (exact)
    require(read_at(52 + 8, 108) == 0x00FF00u && read_at(50, 108) == 0x101010u,
            "Mode B sub=2 did not advance enemy to alpha=0.75 (x=52)");
    require(read_at(120 + 8, 148) == 0xFF0000u && read_at(60 + 8, 148) == 0x101010u,
            "Mode B sub=2 did not place excluded player at 0-latency x=120");

    draw_mode_b_frame(3, 56, 120); // Sub-tick 3: enemy alpha 1.00 => 56, player at 120
    require(read_at(56 + 8, 108) == 0x00FF00u,
            "Mode B sub=3 did not settle enemy at final x=56");
    require(read_at(120 + 8, 148) == 0xFF0000u,
            "Mode B sub=3 did not keep excluded player at x=120");

    // Verify rigid enemy entity grouping (Ene.Draw + Ene.HpDraw):
    // Enemy 0 (group 1) glides down y=100->108 while its body swaps color/cel;
    // stationary Enemy 1 (group 2) sits 24px below (y=124) with identical digit color.
    // Both digits of Enemy 0's HP AND Enemy 0's cel-swapped body must move together cleanly
    // (alpha=0.25 => y=102, alpha=0.50 => y=104) with zero digit split and zero Enemy 1 drift.
    auto draw_grouped_enemies = [&](int phase, int e0_y, bool swap_body_cel) {
        lock_gfx();
        rt.interp_set_subtick_phase(true, phase);
        set_rgb(0x10, 0x10, 0x10);
        fill_rect(0, 0, 240, 240);
        // Enemy 0 body (group 1, non-anchor; swaps color to simulate leg cel swap)
        rt.interp_set_entity_group(1, false);
        if (swap_body_cel) set_rgb(0xFF, 0x80, 0x00);
        else               set_rgb(0x00, 0xCC, 0xFF);
        fill_rect(120, e0_y - 20, 16, 16);
        // Enemy 0 HP digits '4' and '0' (group 1, anchor)
        rt.interp_set_entity_group(1, true);
        set_rgb(0xFF, 0xFF, 0xFF);
        fill_rect(120, e0_y, 8, 8);      // digit '4'
        set_rgb(0xEE, 0xEE, 0xEE);
        fill_rect(128, e0_y, 8, 8);      // digit '0'
        // Adjacent stationary Enemy 1 HP digits (group 2, anchor, only 16..24px below Enemy 0)
        rt.interp_set_entity_group(2, true);
        set_rgb(0xFF, 0xFF, 0xFF);
        fill_rect(120, 124, 8, 8);
        set_rgb(0xEE, 0xEE, 0xEE);
        fill_rect(128, 124, 8, 8);
        rt.interp_set_entity_group(0, false);
        unlock_gfx();
    };
    draw_grouped_enemies(0, 100, false); // Baseline W(0)
    draw_grouped_enemies(0, 108, true);  // W(1): Enemy 0 glides +8px vertically with swapped body cel
    // At alpha=0.25: Enemy 0 digits '4' and '0' both at y=102..109, body at y=82..97
    require(read_at(124, 102) == 0xFFFFFFu && read_at(124, 101) == 0x101010u &&
            read_at(132, 102) == 0xEEEEEEu && read_at(132, 101) == 0x101010u,
            "Enemy 0 HP digits split vertically instead of moving together at alpha=0.25");
    require(read_at(128, 82) == 0xFF8000u && read_at(128, 81) == 0x101010u,
            "Enemy 0 cel-swapped body did not glide together with its HP anchor at alpha=0.25");
    require(read_at(124, 124) == 0xFFFFFFu && read_at(124, 123) == 0x101010u,
            "Stationary Enemy 1 HP drifted unexpectedly");
    draw_grouped_enemies(1, 108, true);  // sub=1 (alpha=0.50 => y=104, body y=84)
    require(read_at(124, 104) == 0xFFFFFFu && read_at(124, 103) == 0x101010u &&
            read_at(132, 104) == 0xEEEEEEu && read_at(132, 103) == 0x101010u &&
            read_at(128, 84) == 0xFF8000u && read_at(128, 83) == 0x101010u,
            "Enemy 0 body + HP digits did not remain locked together on sub=1 (alpha=0.50)");

    // Verify HP digit transposition (e.g. 40 -> 34 on a stationary enemy: '4' moves +8px from tens
    // to ones place while '3' is new) does NOT drag the stationary enemy body horizontally.
    auto draw_hp_transpose = [&](int phase, bool after_hit) {
        lock_gfx();
        rt.interp_set_subtick_phase(true, phase);
        set_rgb(0x10, 0x10, 0x10);
        fill_rect(0, 0, 240, 240);
        rt.interp_set_entity_group(1, false);
        set_rgb(0x00, 0xCC, 0xFF);
        fill_rect(120, 80, 16, 16); // Stationary enemy body at x=120
        rt.interp_set_entity_group(1, true);
        if (!after_hit) {
            set_rgb(0xFF, 0xFF, 0xFF); fill_rect(120, 100, 8, 8); // '4' at x=120
            set_rgb(0xEE, 0xEE, 0xEE); fill_rect(128, 100, 8, 8); // '0' at x=128
        } else {
            set_rgb(0xDD, 0xDD, 0xDD); fill_rect(120, 100, 8, 8); // '3' at x=120
            set_rgb(0xFF, 0xFF, 0xFF); fill_rect(128, 100, 8, 8); // '4' transposed to x=128 (+8px!)
        }
        rt.interp_set_entity_group(0, false);
        unlock_gfx();
    };
    draw_hp_transpose(0, false);
    draw_hp_transpose(0, true);
    require(read_at(120, 84) == 0x00CCFFu && read_at(119, 84) == 0x101010u &&
            read_at(135, 84) == 0x00CCFFu && read_at(136, 84) == 0x101010u,
            "HP digit transposition (40 -> 34) falsely dragged stationary enemy body");
    require(read_at(128, 104) == 0xFFFFFFu && read_at(127, 104) == 0xDDDDDDu,
            "Transposed HP digit '4' drifted instead of snapping cleanly at x=128");

    // Verify exact 60.0 Hz nanosecond pacer (~10 frames in ~167 ms, never 65+ FPS).
    rt.reset_gba_60hz_pacer();
    require(rt.pace_gba_60hz_interval_ms() == 0, "First Mode B pacer tick did not start immediately");
    auto pace_t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < 10; ++f) {
        while (rt.pace_gba_60hz_interval_ms() > 0) {
            rt.invoke_external("java/lang/Thread", "yield", "()V", nullptr, 0);
        }
    }
    auto pace_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now() - pace_t0).count();
    rt.reset_gba_60hz_pacer();
    require(pace_ms >= 158 && pace_ms <= 220,
            "Mode B 60 Hz pacer drifted outside expected 167 ms window for 10 frames");

    // Third F3 press cycles back to Mode A (60 FPS Interp, high_fps_mode=1).
    key(SDLK_F3, window_id);
    rt.poll_events();
    require(!rt.gba_feel_active(), "Third F3 press did not return from Mode B to Mode A");
    require(read_file_text(cfg_path).find("high_fps_mode=1") != std::string::npos,
            "Third F3 press did not persist high_fps_mode=1");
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
