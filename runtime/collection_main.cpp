// ============================================================================
// runtime/collection_main.cpp
// Unified All-in-One Collection Launcher (PoN JP / PoN EN / LoN JP / LoN EN)
// Builds as:
//   - Android APK native library (libmain.so via SDL_main)
//   - iOS IPA app binary (via SDL_main, sideloadable with AltStore)
//   - Desktop unified launcher (rmexe_collection via main)
// ============================================================================

#if !defined(__ANDROID__) && !defined(__IPHONEOS__)
#define SDL_MAIN_HANDLED
#endif

#include "doja_runtime.hpp"
#include "net_config.hpp"
#include "nettai_guard.hpp"
#include "platform_rom_picker.hpp"
#include "rom_importer.hpp"

#if __has_include(<SDL2/SDL.h>)
#include <SDL2/SDL.h>
#else
#include <SDL.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace rmexe {

#ifdef RMEXE_HAVE_PON_JP
namespace game_pon_jp { const GameModule& get_game_module(); }
#endif
#ifdef RMEXE_HAVE_PON_JP_V11
namespace game_pon_jp_v11 { const GameModule& get_game_module(); }
#endif
#ifdef RMEXE_HAVE_PON_EN
namespace game_pon_en { const GameModule& get_game_module(); }
#endif
#ifdef RMEXE_HAVE_LON_JP
namespace game_lon_jp { const GameModule& get_game_module(); }
#endif
#ifdef RMEXE_HAVE_LON_JP_V11
namespace game_lon_jp_v11 { const GameModule& get_game_module(); }
#endif
#ifdef RMEXE_HAVE_LON_EN
namespace game_lon_en { const GameModule& get_game_module(); }
#endif

namespace {

struct RomVariant {
    bool compiled = false;
    bool is_en = false;
    bool jar_ready = false;
    bool sp_ready = false;
    bool assets_ready = false;
    bool jar_is_v11 = false;
    const char* jar_rel = "";
    const char* sp_rel = "";
    const char* alt_jar_rel = "";
    const char* alt_sp_rel = "";
    std::string resolved_jar_path;
    std::string resolved_sp_path;
    const GameModule* mod = nullptr;
    const GameModule* v11_mod = nullptr;

    const GameModule* module_for(bool want_v11) const {
        if (is_en) return mod;
        if (v11_mod && v11_mod->has_trez_upgrade_patch == want_v11) return v11_mod;
        if (mod && mod->has_trez_upgrade_patch == want_v11) return mod;
        return nullptr;
    }

    const GameModule* active_mod() const {
        return module_for(jar_is_v11);
    }
};

struct CollectionTitle {
    const char* id = "";
    const char* jp_zh_title = "";
    const char* en_title = "";
    const char* subtitle = "";
    const char* zh_pack_name = "";
    bool zh_pack_ready = false;
    RomVariant jp;
    RomVariant en;
};

enum class LauncherLang : int {
    Zh = 0,
    Jp = 1,
    En = 2,
};

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

bool is_lang_ready(const CollectionTitle& t, LauncherLang lang) {
    if (lang == LauncherLang::Zh) return t.jp.compiled && t.jp.assets_ready && t.zh_pack_ready;
    if (lang == LauncherLang::Jp) return t.jp.compiled && t.jp.assets_ready;
    return t.en.compiled && t.en.assets_ready;
}

const RomVariant& variant_for_lang(const CollectionTitle& t, LauncherLang lang) {
    return (lang == LauncherLang::En) ? t.en : t.jp;
}

rom_import::RomSlot slot_for_selection(const CollectionTitle& t, LauncherLang lang) {
    bool is_lon = (std::string(t.id) == "lon");
    bool is_en = (lang == LauncherLang::En);
    return rom_import::make_slot(is_lon, is_en);
}

std::string title_for_lang(const CollectionTitle& t, LauncherLang lang) {
    if (lang == LauncherLang::Zh) return std::string(t.jp_zh_title) + " (ZH)";
    if (lang == LauncherLang::Jp) return std::string(t.jp_zh_title) + " (JP)";
    return std::string(t.en_title) + " (EN)";
}

const char* status_for_lang(const CollectionTitle& t, LauncherLang lang) {
    const RomVariant& v = variant_for_lang(t, lang);
    const bool is_en = (lang == LauncherLang::En);
    if (!v.compiled) {
        return is_en ? "EN BUILD NOT INCLUDED" : "JP BUILD NOT INCLUDED";
    }
    if (!v.assets_ready) {
        if (v.jar_ready && v.sp_ready && !is_en) {
            if (v.jar_is_v11 && !v.module_for(true)) {
                return "JP V1.1 ROM - NEEDS V1.1 BUILD";
            }
            if (!v.jar_is_v11 && !v.module_for(false)) {
                return "VANILLA JP ROM - NEEDS V1.1 PATCH";
            }
        }
#if defined(__ANDROID__) || defined(__IPHONEOS__)
        if (v.jar_ready && !v.sp_ready) {
            return is_en ? "MISSING EN .SP - TAP TO IMPORT" : "MISSING JP .SP - TAP TO IMPORT";
        }
        if (!v.jar_ready && v.sp_ready) {
            return is_en ? "MISSING EN .JAR - TAP TO IMPORT" : "MISSING JP .JAR - TAP TO IMPORT";
        }
        return is_en ? "MISSING EN ROM - TAP TO IMPORT" : "MISSING JP ROM - TAP TO IMPORT";
#else
        if (v.jar_ready && !v.sp_ready) {
            return is_en ? "MISSING EN .SP - CLICK TO IMPORT" : "MISSING JP .SP - CLICK TO IMPORT";
        }
        if (!v.jar_ready && v.sp_ready) {
            return is_en ? "MISSING EN .JAR - CLICK TO IMPORT" : "MISSING JP .JAR - CLICK TO IMPORT";
        }
        return is_en ? "MISSING EN ROM - CLICK TO IMPORT" : "MISSING JP ROM - CLICK TO IMPORT";
#endif
    }
    if (lang == LauncherLang::Zh) {
        if (!t.zh_pack_ready) return "MISSING ZH PATCH IN ASSETS";
        return v.jar_is_v11 ? "READY - JP V1.1 + ZH PATCH" : "READY - JP ROM + ZH PATCH";
    }
    if (lang == LauncherLang::Jp) {
        return v.jar_is_v11 ? "READY - JP V1.1 UPGRADE ROM" : "READY - OFFICIAL JP ROM";
    }
    return "READY - FAN EN ROM";
}

#ifdef __ANDROID__
// On Android, unpack bundled read-only APK assets (fonts, translations, optional .jar/.sp)
// into app-private internal storage so DojaRuntime can read them with standard std::ifstream.
void unpack_android_asset_if_missing(const std::string& asset_rel, const std::filesystem::path& dst) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(dst, ec) && std::filesystem::file_size(dst, ec) > 0) {
        return;
    }
    SDL_RWops* rw = SDL_RWFromFile(asset_rel.c_str(), "rb");
    if (!rw) return;
    std::filesystem::create_directories(dst.parent_path(), ec);
    FILE* out = std::fopen(dst.string().c_str(), "wb");
    if (out) {
        char buf[16384];
        size_t n = 0;
        while ((n = SDL_RWread(rw, buf, 1, sizeof(buf))) > 0) {
            std::fwrite(buf, 1, n, out);
        }
        std::fclose(out);
    }
    SDL_RWclose(rw);
}

void bootstrap_android_assets(const std::string& data_dir) {
    if (data_dir.empty()) return;
    std::filesystem::path root(data_dir);
    static const char* kBundledFiles[] = {
        "fonts/wqy-microhei.ttc",
        "soundfonts/GeneralUser-GS.sf2",
        "translations/pon_zh.json",
        "translations/lon_zh.json",
        "PoN_jp/bin/PoN.jar", "PoN_jp/sp/PoN.sp",
        "PoN/bin/PoN.jar",    "PoN/sp/PoN.sp",
        "LoN_jp/bin/LoN.jar", "LoN_jp/sp/LoN.sp",
        "LoN/bin/LoN.jar",    "LoN/sp/LoN.sp",
    };
    for (const char* rel : kBundledFiles) {
        unpack_android_asset_if_missing(rel, root / "assets" / rel);
    }
}
#endif

void ensure_user_rom_dirs(const std::string& root_dir) {
    if (root_dir.empty()) return;
    std::error_code ec;
    std::filesystem::path root(root_dir);
    static const char* kGames[] = {"PoN_jp", "PoN", "LoN_jp", "LoN"};
    for (const char* g : kGames) {
        std::filesystem::create_directories(root / "assets" / g / "bin", ec);
        std::filesystem::create_directories(root / "assets" / g / "sp", ec);
    }
}

std::string resolve_entry_path(const std::string& rel, const std::vector<std::string>& search_dirs) {
    std::error_code ec;
    for (const auto& dir : search_dirs) {
        if (dir.empty()) continue;
        auto p = std::filesystem::path(dir) / rel;
        if (std::filesystem::is_regular_file(p, ec) && std::filesystem::file_size(p, ec) > 0) {
            return p.string();
        }
    }
    if (std::filesystem::is_regular_file(rel, ec) && std::filesystem::file_size(rel, ec) > 0) {
        return rel;
    }
    return rel;
}

bool is_translation_ready(const std::string& fname, const std::vector<std::string>& search_dirs) {
    std::error_code ec;
    const std::string rel_assets = "assets/translations/" + fname;
    const std::string rel_plain = "translations/" + fname;
    std::string p1 = resolve_entry_path(rel_assets, search_dirs);
    if (std::filesystem::is_regular_file(p1, ec) && std::filesystem::file_size(p1, ec) > 0) return true;
    std::string p2 = resolve_entry_path(rel_plain, search_dirs);
    if (std::filesystem::is_regular_file(p2, ec) && std::filesystem::file_size(p2, ec) > 0) return true;
    return false;
}

void rescan_collection_titles(std::vector<CollectionTitle>& titles,
                              const std::vector<std::string>& search_dirs) {
    std::error_code ec;
    auto is_nonempty_file = [&](const std::string& p) {
        return std::filesystem::is_regular_file(p, ec) && std::filesystem::file_size(p, ec) > 0;
    };
    auto check_variant_assets = [&](RomVariant& v, const char* tag) {
        if (!v.compiled) {
            v.jar_ready = false;
            v.sp_ready = false;
            v.jar_is_v11 = false;
            v.assets_ready = false;
            v.resolved_jar_path.clear();
            v.resolved_sp_path.clear();
            return;
        }
        std::string jp = resolve_entry_path(v.jar_rel, search_dirs);
        std::string sp = resolve_entry_path(v.sp_rel, search_dirs);
        bool j_ok = is_nonempty_file(jp);
        bool s_ok = is_nonempty_file(sp);
        if (!j_ok && v.alt_jar_rel && v.alt_jar_rel[0] != '\0') {
            std::string alt_jp = resolve_entry_path(v.alt_jar_rel, search_dirs);
            std::string alt_sp = (v.alt_sp_rel && v.alt_sp_rel[0] != '\0')
                                     ? resolve_entry_path(v.alt_sp_rel, search_dirs)
                                     : std::string();
            bool alt_j_ok = is_nonempty_file(alt_jp);
            bool alt_s_ok = !alt_sp.empty() && is_nonempty_file(alt_sp);
            if (alt_j_ok) {
                jp = alt_jp;
                j_ok = true;
                if (alt_s_ok || !s_ok) {
                    sp = alt_sp;
                    s_ok = alt_s_ok;
                }
            }
        }
        v.jar_ready = j_ok;
        v.sp_ready = s_ok;
        v.resolved_jar_path = jp;
        v.resolved_sp_path = sp;
        v.jar_is_v11 = (!v.is_en && v.jar_ready) ? rom_import::jar_has_trez_upgrade_patch(jp) : false;
        v.assets_ready = v.jar_ready && v.sp_ready && (v.active_mod() != nullptr);
        SDL_Log("RMEXE variant=%s ready=%d (jar=%d sp=%d v11=%d) jar=%s sp=%s",
                tag, v.assets_ready ? 1 : 0, v.jar_ready ? 1 : 0, v.sp_ready ? 1 : 0,
                v.jar_is_v11 ? 1 : 0, jp.c_str(), sp.c_str());
    };
    for (auto& t : titles) {
        std::string id_s = t.id;
        check_variant_assets(t.jp, (id_s + "_jp").c_str());
        check_variant_assets(t.en, (id_s + "_en").c_str());
        t.zh_pack_ready = is_translation_ready(t.zh_pack_name, search_dirs);
        SDL_Log("RMEXE title=%s zh_pack_ready=%d", t.id, t.zh_pack_ready ? 1 : 0);
    }
}

bool any_variant_missing(const std::vector<CollectionTitle>& titles) {
    for (const auto& t : titles) {
        if ((t.jp.compiled && !t.jp.assets_ready) || (t.en.compiled && !t.en.assets_ready)) {
            return true;
        }
    }
    return false;
}

// Simple 5x7 ASCII bitmap text for the pure-SDL2 launcher (zero external font deps)
void draw_launcher_char(SDL_Renderer* ren, char ch, int x, int y, int s) {
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    static const struct { char c; uint16_t bits; } kFont[] = {
        {'A', 0b010101111101101}, {'B', 0b110101110101110}, {'C', 0b011100100100011},
        {'D', 0b110101101101110}, {'E', 0b111100110100111}, {'F', 0b111100110100100},
        {'G', 0b011100101101011}, {'H', 0b101101111101101}, {'I', 0b111010010010111},
        {'J', 0b001001001101010}, {'K', 0b101101110101101}, {'L', 0b100100100100111},
        {'M', 0b101111101101101}, {'N', 0b110101101101101}, {'O', 0b010101101101010},
        {'P', 0b110101110100100}, {'Q', 0b010101101111011}, {'R', 0b110101110101101},
        {'S', 0b011100010001110}, {'T', 0b111010010010010}, {'U', 0b101101101101111},
        {'V', 0b101101101101010}, {'W', 0b101101101111101}, {'X', 0b101101010101101},
        {'Y', 0b101101010010010}, {'Z', 0b111001010100111}, {'0', 0b111101101101111},
        {'1', 0b010110010010111}, {'2', 0b111001111100111}, {'3', 0b111001111001111},
        {'4', 0b101101111001001}, {'5', 0b111100111001111}, {'6', 0b111100111101111},
        {'7', 0b111001001010010}, {'8', 0b111101111101111}, {'9', 0b111101111001111},
        {'-', 0b000000111000000}, {':', 0b000010000010000}, {'/', 0b001001010100100},
        {'.', 0b000000000000010}, {'(', 0b001010010010001}, {')', 0b100010010010100},
        {'[', 0b110100100100110}, {']', 0b011001001001011}, {'!', 0b010010010000010},
        {',', 0b000000000010100}, {'+', 0b000010111010000}, {'<', 0b001010100010001},
        {'>', 0b100010001010100}, {'_', 0b000000000000111}, {'&', 0b010101010101011},
        {'?', 0b110001010000010},
    };
    uint16_t bits = 0;
    for (const auto& g : kFont) {
        if (g.c == ch) { bits = g.bits; break; }
    }
    if (bits == 0) return;
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 3; ++col) {
            int shift = (4 - row) * 3 + (2 - col);
            if (bits & (1u << shift)) {
                SDL_Rect px{x + col * s, y + row * s, s, s};
                SDL_RenderFillRect(ren, &px);
            }
        }
    }
}

void draw_launcher_text(SDL_Renderer* ren, const std::string& txt, int x, int y, int s,
                        uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    for (size_t i = 0; i < txt.size(); ++i) {
        draw_launcher_char(ren, txt[i], x + static_cast<int>(i) * (4 * s), y, s);
    }
}

void draw_launcher_text_clipped(SDL_Renderer* ren, const std::string& txt, int x, int y, int max_w, int s,
                                uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    if (s <= 0 || max_w <= 0) return;
    int max_chars = std::max(1, (max_w + s) / (4 * s));
    if (static_cast<int>(txt.size()) <= max_chars) {
        draw_launcher_text(ren, txt, x, y, s, r, g, b, a);
    } else if (max_chars > 3) {
        draw_launcher_text(ren, txt.substr(0, static_cast<size_t>(max_chars - 3)) + "...", x, y, s, r, g, b, a);
    } else {
        draw_launcher_text(ren, txt.substr(0, static_cast<size_t>(max_chars)), x, y, s, r, g, b, a);
    }
}

void draw_launcher_text_centered(SDL_Renderer* ren, const std::string& txt, const SDL_Rect& box, int y, int s,
                                 uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    int tw = txt.empty() ? 0 : static_cast<int>(txt.size()) * (4 * s) - s;
    if (tw > box.w - 8) {
        draw_launcher_text_clipped(ren, txt, box.x + 4, y, box.w - 8, s, r, g, b, a);
        return;
    }
    int x = box.x + std::max(0, (box.w - tw) / 2);
    draw_launcher_text(ren, txt, x, y, s, r, g, b, a);
}

enum class BannerTone {
    Info,
    Success,
    Warning,
    Error,
};

bool run_collection_launcher(std::vector<CollectionTitle>& titles,
                             int& selected_title,
                             LauncherLang& selected_lang,
                             const std::string& import_dest_root,
                             const std::function<void()>& rescan_fn,
                             int desktop_scale,
                             SDL_Window*& io_win,
                             SDL_Renderer*& io_ren) {
    if (titles.empty()) return false;
    SDL_Window* win = io_win;
    SDL_Renderer* ren = io_ren;
    if (!win || !ren) {
        if (SDL_WasInit(SDL_INIT_VIDEO) == 0) {
            if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
                SDL_Log("RMEXE Launcher SDL_Init failed: %s", SDL_GetError());
                return false;
            }
        }
#if defined(__ANDROID__) || defined(__IPHONEOS__)
        uint32_t win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
        int init_w = 0, init_h = 0;
#else
        uint32_t win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
        int ds = std::clamp(desktop_scale, 2, 4);
        int init_w = 240 * ds;
        int init_h = 260 * ds;
#endif
        win = SDL_CreateWindow("RMEXE Mobile Collection (PoN + LoN)",
                               SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               init_w, init_h, win_flags);
        if (!win) {
            SDL_Log("RMEXE Launcher SDL_CreateWindow failed: %s", SDL_GetError());
            return false;
        }
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        if (!ren) {
            SDL_Log("RMEXE Launcher SDL_CreateRenderer failed: %s", SDL_GetError());
            SDL_DestroyWindow(win);
            return false;
        }
    } else {
        SDL_SetWindowTitle(win, "RMEXE Mobile Collection (PoN + LoN)");
        SDL_RenderSetLogicalSize(ren, 0, 0);
        SDL_Event stale{};
        while (SDL_PollEvent(&stale)) {}
    }

#if !defined(__ANDROID__) && !defined(__IPHONEOS__)
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
#endif

    std::vector<SDL_GameController*> pads;
    auto refresh_pads = [&]() {
        for (SDL_GameController* gc : pads) {
            if (gc) SDL_GameControllerClose(gc);
        }
        pads.clear();
        int njoy = SDL_NumJoysticks();
        for (int i = 0; i < njoy; ++i) {
            if (SDL_IsGameController(i)) {
                if (SDL_GameController* gc = SDL_GameControllerOpen(i)) {
                    pads.push_back(gc);
                }
            }
        }
    };
    refresh_pads();

    bool launched = false;
    bool running = true;
    int stick_x_dir = 0;
    int stick_y_dir = 0;
    const int n = static_cast<int>(titles.size());
    std::vector<SDL_Rect> card_rects(n);
    SDL_Rect lang_rects[3]{};
    SDL_Rect action_rects[2]{};

    std::string banner_text;
    BannerTone banner_tone = BannerTone::Info;

    auto set_default_banner_if_empty = [&]() {
        if (!banner_text.empty()) return;
        if (any_variant_missing(titles)) {
#if defined(__ANDROID__) || defined(__IPHONEOS__)
            banner_text = "TAP A CARD OR IMPORT (.ZIP / .JAR+.SP)";
#else
            banner_text = "DRAG & DROP .ZIP/.JAR/.SP OR CLICK IMPORT";
#endif
            banner_tone = BannerTone::Info;
        }
    };
    set_default_banner_if_empty();

    auto apply_import_result = [&](const rom_import::ImportResult& res, bool cancelled) {
        if (cancelled) {
            banner_text = "IMPORT CANCELLED";
            banner_tone = BannerTone::Info;
            return;
        }
        rescan_fn();
        banner_text = res.summary;
        int total = res.imported_jars + res.imported_sps;
        if (total == 0) {
            banner_tone = BannerTone::Error;
            return;
        }
        if (banner_text.find("READY") != std::string::npos) {
            banner_tone = BannerTone::Success;
        } else {
            banner_tone = BannerTone::Warning;
        }

        // If the currently selected slot is still not ready, jump selection to a newly ready slot.
        if (!is_lang_ready(titles[selected_title], selected_lang)) {
            for (int s = 0; s < 4; ++s) {
                if (!res.slot_jar_imported[s] && !res.slot_sp_imported[s]) continue;
                const auto& meta = rom_import::slot_meta(static_cast<rom_import::RomSlot>(s));
                int tidx = -1;
                const char* want_id = meta.is_lon ? "lon" : "pon";
                for (int i = 0; i < n; ++i) {
                    if (std::string(titles[i].id) == want_id) { tidx = i; break; }
                }
                if (tidx < 0) continue;
                LauncherLang cand = meta.is_en ? LauncherLang::En
                                               : (titles[tidx].zh_pack_ready ? LauncherLang::Zh : LauncherLang::Jp);
                if (is_lang_ready(titles[tidx], cand)) {
                    selected_title = tidx;
                    selected_lang = cand;
                    break;
                }
            }
        }
    };

    auto trigger_import = [&](rom_import::RomSlot preferred_slot, bool folders_only) {
        if (rom_import::is_platform_picker_busy()) return;
        bool ok = rom_import::launch_platform_picker(import_dest_root, preferred_slot, folders_only);
        if (!ok) {
#if defined(__ANDROID__) || defined(__IPHONEOS__)
            banner_text = "COULD NOT OPEN SYSTEM FILE PICKER";
#else
            banner_text = "NO FILE DIALOG - DRAG & DROP .ZIP/.JAR/.SP";
#endif
            banner_tone = BannerTone::Warning;
        } else if (rom_import::is_platform_picker_busy()) {
            banner_text = folders_only ? "SELECT FOLDER CONTAINING ROMS..." : "SELECT .ZIP, .JAR OR .SP FILES...";
            banner_tone = BannerTone::Info;
        }
    };

    auto trigger_rescan = [&]() {
        rescan_fn();
        int ready_variants = 0;
        for (const auto& t : titles) {
            if (t.jp.compiled && t.jp.assets_ready) ++ready_variants;
            if (t.en.compiled && t.en.assets_ready) ++ready_variants;
        }
        if (ready_variants > 0) {
            banner_text = "RESCANNED - " + std::to_string(ready_variants) + " ROM VARIANT(S) READY";
            banner_tone = BannerTone::Success;
        } else {
            banner_text = "RESCANNED - NO COMPLETE ROM FOUND YET";
            banner_tone = BannerTone::Warning;
        }
    };

    auto step_lang = [&](int delta) {
        int cur = (static_cast<int>(selected_lang) + delta + 3) % 3;
        selected_lang = static_cast<LauncherLang>(cur);
    };

    auto try_launch_or_import = [&](int tidx) {
        if (rom_import::is_platform_picker_busy()) {
            banner_text = "IMPORT IN PROGRESS - PLEASE WAIT...";
            banner_tone = BannerTone::Info;
            return;
        }
        selected_title = tidx;
        if (is_lang_ready(titles[tidx], selected_lang)) {
            launched = true;
            running = false;
        } else {
            trigger_import(slot_for_selection(titles[tidx], selected_lang), false);
        }
    };

    const bool has_folder_picker = rom_import::platform_supports_folder_picker();

    while (running) {
        // Poll any completed async import (Android SAF / iOS UIDocumentPicker / sync desktop dialog)
        {
            rom_import::ImportResult import_res;
            bool import_cancelled = false;
            if (rom_import::poll_platform_picker_result(import_res, import_cancelled)) {
                apply_import_result(import_res, import_cancelled);
            }
        }

        int out_w = 0, out_h = 0;
        SDL_GetRendererOutputSize(ren, &out_w, &out_h);
        if (out_w <= 0 || out_h <= 0) {
            SDL_GetWindowSize(win, &out_w, &out_h);
        }
        if (out_w <= 0) out_w = 720;
        if (out_h <= 0) out_h = 1280;

        const int pad = std::max(14, out_w / 20);
        const int card_w = std::min(out_w - pad * 2, 760);
        const int card_x = (out_w - card_w) / 2;

        const int title_s = std::clamp(out_w / 140, 3, 6);
        const int sub_s = std::max(2, title_s - 1);
        const int title_y = std::max(18, out_h / 26);
        const int sub_y = title_y + title_s * 6 + 4;

        const int lang_y = sub_y + sub_s * 5 + std::max(14, out_h / 36);
        const int lang_h = std::clamp(out_h / 11, 50, 82);
        const int lang_gap = std::max(8, card_w / 40);
        const int btn_w = (card_w - lang_gap * 2) / 3;
        for (int k = 0; k < 3; ++k) {
            lang_rects[k] = SDL_Rect{card_x + k * (btn_w + lang_gap), lang_y, btn_w, lang_h};
        }

        const int fs = std::clamp(card_w / 180, 2, 3);
        const int footer_h = fs * 14 + std::max(18, out_h / 36);
        const int action_h = std::clamp(out_h / 12, 52, 76);
        const int banner_h = std::max(34, fs * 10 + 16);
        const int section_gap = std::max(12, out_h / 42);

        const int games_top = lang_y + lang_h + std::max(14, out_h / 32);
        const int reserved_bottom = action_h + section_gap + banner_h + section_gap + footer_h + pad;
        const int games_avail = std::max(150, out_h - games_top - reserved_bottom);
        const int gap = std::max(12, games_avail / 18);
        const int card_h = std::clamp((games_avail - gap * std::max(0, n - 1)) / std::max(1, n), 74, 165);
        for (int i = 0; i < n; ++i) {
            card_rects[i] = SDL_Rect{card_x, games_top + i * (card_h + gap), card_w, card_h};
        }

        const int actions_y = (n > 0 ? (card_rects[n - 1].y + card_rects[n - 1].h) : games_top) + section_gap;
        const int act_gap = std::max(10, card_w / 36);
        const int act_w = (card_w - act_gap) / 2;
        action_rects[0] = SDL_Rect{card_x, actions_y, act_w, action_h};
        action_rects[1] = SDL_Rect{card_x + act_w + act_gap, actions_y, card_w - act_w - act_gap, action_h};
        const int banner_y = actions_y + action_h + std::max(10, section_gap / 2);

        std::vector<std::string> dropped_batch;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT || ev.type == SDL_APP_TERMINATING) {
                running = false;
                launched = false;
            } else if (ev.type == SDL_APP_WILLENTERFOREGROUND || ev.type == SDL_APP_DIDENTERFOREGROUND) {
                // Auto-rescan when user switches back from external Files app / file manager
                rescan_fn();
            } else if (ev.type == SDL_WINDOWEVENT &&
                       (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED ||
                        ev.window.event == SDL_WINDOWEVENT_RESTORED)) {
                rescan_fn();
            } else if (ev.type == SDL_DROPFILE) {
                if (ev.drop.file) {
                    dropped_batch.emplace_back(ev.drop.file);
                    SDL_free(ev.drop.file);
                }
            } else if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED) {
                refresh_pads();
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                int b = ev.cbutton.button;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_UP) {
                    selected_title = (selected_title + n - 1) % n;
                } else if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                    selected_title = (selected_title + 1) % n;
                } else if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT || b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) {
                    step_lang(-1);
                } else if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT || b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                    step_lang(1);
                } else if (b == SDL_CONTROLLER_BUTTON_A || b == SDL_CONTROLLER_BUTTON_START) {
                    try_launch_or_import(selected_title);
                } else if (b == SDL_CONTROLLER_BUTTON_X) {
                    trigger_import(slot_for_selection(titles[selected_title], selected_lang), false);
                } else if (b == SDL_CONTROLLER_BUTTON_Y) {
                    if (has_folder_picker) {
                        trigger_import(rom_import::RomSlot::Auto, true);
                    } else {
                        trigger_rescan();
                    }
                } else if (b == SDL_CONTROLLER_BUTTON_B || b == SDL_CONTROLLER_BUTTON_BACK) {
                    running = false;
                    launched = false;
                }
            } else if (ev.type == SDL_CONTROLLERAXISMOTION) {
                if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                    int nd = (ev.caxis.value < -16000) ? -1 : ((ev.caxis.value > 16000) ? 1 : 0);
                    if (nd != 0 && nd != stick_y_dir) {
                        selected_title = (selected_title + n + nd) % n;
                    }
                    stick_y_dir = nd;
                } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                    int nd = (ev.caxis.value < -16000) ? -1 : ((ev.caxis.value > 16000) ? 1 : 0);
                    if (nd != 0 && nd != stick_x_dir) {
                        step_lang(nd);
                    }
                    stick_x_dir = nd;
                }
            } else if (ev.type == SDL_KEYDOWN) {
                SDL_Keycode k = ev.key.keysym.sym;
                if (k == SDLK_ESCAPE || k == SDLK_AC_BACK) {
                    running = false;
                    launched = false;
                } else if (k == SDLK_UP || k == SDLK_w) {
                    selected_title = (selected_title + n - 1) % n;
                } else if (k == SDLK_DOWN || k == SDLK_s) {
                    selected_title = (selected_title + 1) % n;
                } else if (k == SDLK_LEFT || k == SDLK_a) {
                    step_lang(-1);
                } else if (k == SDLK_RIGHT || k == SDLK_d) {
                    step_lang(1);
                } else if (k == SDLK_i) {
                    trigger_import(slot_for_selection(titles[selected_title], selected_lang), false);
                } else if (k == SDLK_f && has_folder_picker) {
                    trigger_import(rom_import::RomSlot::Auto, true);
                } else if (k == SDLK_r) {
                    trigger_rescan();
                } else if (k == SDLK_RETURN || k == SDLK_SPACE || k == SDLK_z) {
                    try_launch_or_import(selected_title);
                }
            } else if (ev.type == SDL_FINGERUP ||
                       (ev.type == SDL_MOUSEBUTTONUP &&
                        ev.button.button == SDL_BUTTON_LEFT &&
                        ev.button.which != SDL_TOUCH_MOUSEID)) {
                int px = (ev.type == SDL_FINGERUP) ? static_cast<int>(ev.tfinger.x * out_w) : ev.button.x;
                int py = (ev.type == SDL_FINGERUP) ? static_cast<int>(ev.tfinger.y * out_h) : ev.button.y;
                auto hit = [&](const SDL_Rect& r) {
                    return px >= r.x && px <= r.x + r.w && py >= r.y && py <= r.y + r.h;
                };
                bool handled = false;
                for (int k = 0; k < 3; ++k) {
                    if (hit(lang_rects[k])) {
                        selected_lang = static_cast<LauncherLang>(k);
                        handled = true;
                        break;
                    }
                }
                if (!handled) {
                    for (int i = 0; i < n; ++i) {
                        if (hit(card_rects[i])) {
                            try_launch_or_import(i);
                            handled = true;
                            break;
                        }
                    }
                }
                if (!handled) {
                    if (hit(action_rects[0])) {
                        trigger_import(slot_for_selection(titles[selected_title], selected_lang), false);
                    } else if (hit(action_rects[1])) {
                        if (has_folder_picker) {
                            trigger_import(rom_import::RomSlot::Auto, true);
                        } else {
                            trigger_rescan();
                        }
                    }
                }
            }
        }

        if (!dropped_batch.empty()) {
            rom_import::ImportResult drop_res = rom_import::import_rom_paths(
                dropped_batch, import_dest_root, slot_for_selection(titles[selected_title], selected_lang));
            apply_import_result(drop_res, false);
        }

        SDL_SetRenderDrawColor(ren, 10, 16, 32, 255);
        SDL_RenderClear(ren);

        draw_launcher_text(ren, "RMEXE COLLECTION", card_x, title_y, title_s, 96, 200, 255);
#if defined(__ANDROID__) || defined(__IPHONEOS__)
        draw_launcher_text_clipped(ren, "TAP LANG / GAME OR IMPORT ROM", card_x, sub_y, card_w, sub_s, 160, 185, 220);
#else
        draw_launcher_text_clipped(ren, "L/R: LANG  U/D: GAME  I: IMPORT", card_x, sub_y, card_w, sub_s, 160, 185, 220);
#endif

        static const char* kLangShort[3] = {"ZH", "JP", "EN"};
        static const char* kLangLong[3] = {"CHINESE", "JAPANESE", "ENGLISH"};
        const int ls_top = std::clamp(lang_h / 22, 2, 4);
        const int ls_bot = std::clamp(std::min(btn_w / 44, lang_h / 28), 2, 3);
        const int total_lang_txt_h = ls_top * 5 + 6 + ls_bot * 5;
        const int lang_txt_y = lang_y + std::max(4, (lang_h - total_lang_txt_h) / 2);
        for (int k = 0; k < 3; ++k) {
            const SDL_Rect& lr = lang_rects[k];
            const LauncherLang lval = static_cast<LauncherLang>(k);
            const bool active = (selected_lang == lval);
            const bool ready = is_lang_ready(titles[selected_title], lval);
            SDL_SetRenderDrawColor(ren, active ? 32 : 16, active ? 68 : 26, active ? 116 : 48, 255);
            SDL_RenderFillRect(ren, &lr);
            SDL_SetRenderDrawColor(ren, active ? 110 : 48, active ? 215 : 96, active ? 255 : 150, 255);
            SDL_RenderDrawRect(ren, &lr);
            if (active) {
                SDL_Rect inner{lr.x + 2, lr.y + 2, lr.w - 4, lr.h - 4};
                SDL_RenderDrawRect(ren, &inner);
            }
            uint8_t cr = ready ? (active ? 255 : 210) : 135;
            uint8_t cg = ready ? (active ? 255 : 225) : 140;
            uint8_t cb = ready ? 255 : 155;
            draw_launcher_text_centered(ren, kLangShort[k], lr, lang_txt_y, ls_top, cr, cg, cb);
            draw_launcher_text_centered(ren, kLangLong[k], lr, lang_txt_y + ls_top * 5 + 6, ls_bot,
                                        ready ? (active ? 140 : 150) : 210,
                                        ready ? (active ? 240 : 185) : 105,
                                        ready ? (active ? 190 : 210) : 105);
        }

        const int cs = std::clamp(std::min(card_w / 100, card_h / 26), 2, 4);
        const int sub_cs = std::max(2, cs - 1);
        for (int i = 0; i < n; ++i) {
            const SDL_Rect& r = card_rects[i];
            const bool sel = (i == selected_title);
            const bool ok = is_lang_ready(titles[i], selected_lang);
            const RomVariant& v = variant_for_lang(titles[i], selected_lang);
            const bool partial = (!ok && v.compiled && (v.jar_ready || v.sp_ready));

            SDL_SetRenderDrawColor(ren, sel ? 26 : 16, sel ? 48 : 26, sel ? 88 : 50, 255);
            SDL_RenderFillRect(ren, &r);
            SDL_SetRenderDrawColor(ren, sel ? 88 : 48, sel ? 188 : 100, sel ? 255 : 160, 255);
            SDL_RenderDrawRect(ren, &r);
            if (sel) {
                SDL_Rect inner{r.x + 2, r.y + 2, r.w - 4, r.h - 4};
                SDL_RenderDrawRect(ren, &inner);
            }
            const int text_y = r.y + std::max(10, (card_h - (cs * 5 + 8 + sub_cs * 5 + 6 + sub_cs * 5)) / 2);
            draw_launcher_text_clipped(ren, title_for_lang(titles[i], selected_lang), r.x + 18, text_y, r.w - 36, cs,
                                       ok ? 245 : 185, ok ? 250 : 195, ok ? 255 : 215);
            draw_launcher_text_clipped(ren, titles[i].subtitle, r.x + 18, text_y + cs * 5 + 6, r.w - 36, sub_cs,
                                       160, 190, 230);
            uint8_t sr = ok ? 110 : (partial ? 245 : 240);
            uint8_t sg = ok ? 225 : (partial ? 195 : 120);
            uint8_t sb = ok ? 160 : (partial ? 85 : 110);
            draw_launcher_text_clipped(ren, status_for_lang(titles[i], selected_lang),
                                       r.x + 18, text_y + cs * 5 + 6 + sub_cs * 5 + 6, r.w - 36, sub_cs,
                                       sr, sg, sb);
        }

        // Action buttons: IMPORT ROM + (IMPORT FOLDER on mobile / RESCAN on desktop)
        const bool need_roms = any_variant_missing(titles);
        const int as_top = std::clamp(std::min(act_w / 72, action_h / 24), 2, 3);
        const int as_bot = std::max(2, as_top - 1);
        const int act_txt_y = actions_y + std::max(6, (action_h - (as_top * 5 + 6 + as_bot * 5)) / 2);
        {
            const SDL_Rect& b0 = action_rects[0];
            SDL_SetRenderDrawColor(ren, need_roms ? 24 : 18, need_roms ? 78 : 42, need_roms ? 92 : 68, 255);
            SDL_RenderFillRect(ren, &b0);
            SDL_SetRenderDrawColor(ren, need_roms ? 90 : 62, need_roms ? 225 : 140, need_roms ? 210 : 190, 255);
            SDL_RenderDrawRect(ren, &b0);
            if (need_roms) {
                SDL_Rect inner{b0.x + 2, b0.y + 2, b0.w - 4, b0.h - 4};
                SDL_RenderDrawRect(ren, &inner);
            }
            draw_launcher_text_centered(ren, "IMPORT ROM", b0, act_txt_y, as_top, 235, 252, 255);
            draw_launcher_text_centered(ren, ".ZIP / .JAR / .SP", b0, act_txt_y + as_top * 5 + 6, as_bot, 145, 225, 215);

            const SDL_Rect& b1 = action_rects[1];
            SDL_SetRenderDrawColor(ren, 18, 36, 66, 255);
            SDL_RenderFillRect(ren, &b1);
            SDL_SetRenderDrawColor(ren, 74, 150, 220, 255);
            SDL_RenderDrawRect(ren, &b1);
            if (has_folder_picker) {
                draw_launcher_text_centered(ren, "IMPORT FOLDER", b1, act_txt_y, as_top, 225, 240, 255);
                draw_launcher_text_centered(ren, "SCAN ROM DIR", b1, act_txt_y + as_top * 5 + 6, as_bot, 150, 195, 235);
            } else {
                draw_launcher_text_centered(ren, "RESCAN", b1, act_txt_y, as_top, 225, 240, 255);
                draw_launcher_text_centered(ren, "REFRESH ASSETS", b1, act_txt_y + as_top * 5 + 6, as_bot, 150, 195, 235);
            }
        }

        // Feedback / guidance banner
        if (!banner_text.empty()) {
            SDL_Rect bbar{card_x, banner_y, card_w, banner_h};
            uint8_t br = 14, bg = 24, bb = 44;
            uint8_t dr = 56, dg = 110, db = 170;
            uint8_t tr = 165, tg = 205, tb = 240;
            if (banner_tone == BannerTone::Success) {
                br = 14; bg = 42; bb = 34; dr = 75; dg = 205; db = 145; tr = 135; tg = 245; tb = 185;
            } else if (banner_tone == BannerTone::Warning) {
                br = 46; bg = 36; bb = 16; dr = 225; dg = 180; db = 75; tr = 250; tg = 215; tb = 120;
            } else if (banner_tone == BannerTone::Error) {
                br = 50; bg = 18; bb = 24; dr = 225; dg = 95; db = 95; tr = 250; tg = 145; tb = 145;
            }
            SDL_SetRenderDrawColor(ren, br, bg, bb, 255);
            SDL_RenderFillRect(ren, &bbar);
            SDL_SetRenderDrawColor(ren, dr, dg, db, 255);
            SDL_RenderDrawRect(ren, &bbar);
            const int bs = std::clamp(card_w / 220, 2, 3);
            const int by = bbar.y + std::max(4, (bbar.h - bs * 5) / 2);
            draw_launcher_text_centered(ren, banner_text, bbar, by, bs, tr, tg, tb);
        }

        const int footer_y = out_h - footer_h + 4;
        draw_launcher_text_clipped(ren, "NOTE: ZH + JP SHARE ONE SAVE FILE.", card_x, footer_y, card_w, fs, 155, 185, 220);
        draw_launcher_text_clipped(ren, "EN USES A SEPARATE SAVE (FAN EN ROM).", card_x, footer_y + fs * 5 + 5, card_w, fs, 155, 185, 220);

        SDL_RenderPresent(ren);
        SDL_Delay(16);
    }

    for (SDL_GameController* gc : pads) {
        if (gc) SDL_GameControllerClose(gc);
    }
    pads.clear();

    if (launched) {
        // Keep the existing SDL_Window and SDL_Renderer alive for DojaRuntime
        // (avoids tearing down Android Surface/GLES context between launcher and game).
        io_win = win;
        io_ren = ren;
    } else {
        io_win = nullptr;
        io_ren = nullptr;
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
    }
    return launched;
}

} // namespace
} // namespace rmexe

int main(int argc, char** argv) {
#if !defined(__ANDROID__) && !defined(__IPHONEOS__)
    rmexe::guard::enforce_or_exit([](const std::string& title, const std::string& msg) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), msg.c_str(), nullptr);
    });
#endif
    SDL_Log("RMEXE SDL_main starting...");
    std::string req_game;
    std::string data_dir;
    std::string asset_dir;
    int scale = 3;
    int fps = 60;
    int max_frames = 0;
    bool headless = false;
    bool fast_forward = false;
    bool touch_mode = false;
#if defined(__ANDROID__) || defined(__IPHONEOS__)
    touch_mode = true;
#endif

    std::string req_lang_raw;
    bool has_req_lang = false;
    rmexe::LauncherLang req_lang = rmexe::LauncherLang::Zh;
    bool cli_touch_flag = false;
    std::string config_path;
    std::string cli_pixel_font;
    std::string cli_hd_font;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--game" && i + 1 < argc) req_game = rmexe::to_lower_ascii(argv[++i]);
        else if (arg == "--data-dir" && i + 1 < argc) data_dir = argv[++i];
        else if (arg == "--asset-dir" && i + 1 < argc) asset_dir = argv[++i];
        else if (arg == "--config" && i + 1 < argc) config_path = argv[++i];
        else if (arg == "--server" && i + 1 < argc) rmexe::set_network_server(argv[++i], true);
        else if (arg == "--offline") rmexe::set_network_server("", false);
        else if (arg == "--pvp-bo3") rmexe::set_cli_pvp_bo3(true);
        else if (arg == "--uid" && i + 1 < argc) rmexe::set_player_identity(argv[++i], "");
        else if (arg == "--name" && i + 1 < argc) rmexe::set_player_identity("", argv[++i]);
        else if (arg == "--scale" && i + 1 < argc) scale = std::max(1, std::atoi(argv[++i]));
        else if (arg == "--fps" && i + 1 < argc) {
            std::string fval = rmexe::to_lower_ascii(argv[++i]);
            if (fval == "gba" || fval == "gba-feel") {
                fps = 60;
                rmexe::set_cli_fps_override(60);
                rmexe::set_cli_gba_feel(true);
            } else {
                fps = std::max(15, std::atoi(fval.c_str()));
                rmexe::set_cli_fps_override(fps);
            }
        } else if (arg == "--gba-feel") {
            fps = 60;
            rmexe::set_cli_fps_override(60);
            rmexe::set_cli_gba_feel(true);
        }
        else if (arg == "--show-fps") rmexe::set_cli_show_fps(true);
        else if (arg == "--font-mode" && i + 1 < argc) {
            std::string fm = rmexe::to_lower_ascii(argv[++i]);
            if (fm == "pixel" || fm == "12px" || fm == "0" || fm == "pix") rmexe::set_cli_font_mode(0);
            else if (fm == "hd" || fm == "smooth" || fm == "1") rmexe::set_cli_font_mode(1);
        } else if (arg == "--font" && i + 1 < argc) {
            cli_pixel_font = argv[++i];
            cli_hd_font = cli_pixel_font;
        } else if (arg == "--pixel-font" && i + 1 < argc) {
            cli_pixel_font = argv[++i];
        } else if (arg == "--hd-font" && i + 1 < argc) {
            cli_hd_font = argv[++i];
        } else if ((arg == "--soundfont" || arg == "--sf2") && i + 1 < argc) {
            rmexe::set_cli_soundfont_path(argv[++i]);
        } else if ((arg == "--audio-synth" || arg == "--audio-mode") && i + 1 < argc) {
            std::string am = rmexe::to_lower_ascii(argv[++i]);
            if (am == "fm" || am == "ymu" || am == "retro" || am == "0") rmexe::set_cli_audio_synth_mode(0);
            else if (am == "sf2" || am == "wavetable" || am == "gm" || am == "1") rmexe::set_cli_audio_synth_mode(1);
        } else if (arg == "--max-frames" && i + 1 < argc) max_frames = std::atoi(argv[++i]);
        else if (arg == "--headless") headless = true;
        else if (arg == "--fast-forward") fast_forward = true;
        else if (arg == "--touch") { touch_mode = true; cli_touch_flag = true; }
        else if (arg == "--lang" && i + 1 < argc) {
            req_lang_raw = rmexe::to_lower_ascii(argv[++i]);
            if (req_lang_raw == "zh" || req_lang_raw == "cn" || req_lang_raw == "chinese") {
                req_lang = rmexe::LauncherLang::Zh;
                has_req_lang = true;
            } else if (req_lang_raw == "jp" || req_lang_raw == "ja" || req_lang_raw == "japanese" ||
                       req_lang_raw == "orig" || req_lang_raw == "original") {
                req_lang = rmexe::LauncherLang::Jp;
                has_req_lang = true;
            } else if (req_lang_raw == "en" || req_lang_raw == "eng" || req_lang_raw == "english") {
                req_lang = rmexe::LauncherLang::En;
                has_req_lang = true;
            }
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [options]\n"
                      << "  --game <pon|lon>      Skip launcher and boot game directly\n"
                      << "  --lang <zh|jp|en>     Select language (syncs both game & UI)\n"
                      << "  --scale <int>         Window scale factor (default: 3 -> 720x780)\n"
                      << "  --fps <15|60|gba>     Target FPS mode (default: 60; gba = 60 Hz GBA-Feel)\n"
                      << "  --gba-feel            Enable 60 Hz GBA-Feel Mode (Mode B)\n"
                      << "  --show-fps            Show on-screen FPS and frame-pacing overlay\n"
                      << "  --server <host:port>  Connect to rmexe_server\n"
                      << "  --offline             Use built-in offline Capcom i-mode simulation\n"
                      << "  --name <nick>         Override player nickname\n"
                      << "  --font-mode <hd|pixel> Font rendering mode\n"
                      << "  --audio-synth <sf2|fm> Audio synthesizer backend\n"
                      << "  --asset-dir <dir>     Override asset root directory\n"
                      << "  --data-dir <dir>      Override save/config data directory\n";
            return 0;
        }
    }
    (void)cli_touch_flag;
    if (!cli_pixel_font.empty() || !cli_hd_font.empty()) {
        rmexe::set_cli_font_paths(cli_pixel_font, cli_hd_font);
    }

    std::vector<std::string> search_dirs;
#ifdef __ANDROID__
    std::string android_ext_dir;
    if (const char* ext = SDL_AndroidGetExternalStoragePath(); ext && *ext) {
        android_ext_dir = ext;
        rmexe::ensure_user_rom_dirs(android_ext_dir);
    }
    if (data_dir.empty()) {
        if (const char* intr = SDL_AndroidGetInternalStoragePath(); intr && *intr) data_dir = intr;
        else if (!android_ext_dir.empty()) data_dir = android_ext_dir;
    }
    SDL_Log("RMEXE Android data_dir=%s ext_dir=%s", data_dir.c_str(), android_ext_dir.c_str());
    rmexe::bootstrap_android_assets(data_dir);
    if (asset_dir.empty()) asset_dir = data_dir;
    // Prefer internal data_dir (in-app SAF imports & bundled assets), fallback to external Android/data (adb push)
    if (!data_dir.empty()) search_dirs.push_back(data_dir);
    if (!android_ext_dir.empty() && android_ext_dir != data_dir) search_dirs.push_back(android_ext_dir);
#elif defined(__IPHONEOS__)
    if (data_dir.empty()) {
        // Prefer ~/Documents so files are directly visible & importable via the iPhone Files app (UIFileSharingEnabled)
        if (const char* home = std::getenv("HOME"); home && *home) {
            data_dir = std::string(home) + "/Documents";
        } else if (char* pref = SDL_GetPrefPath("rmexe", "recomp")) {
            data_dir = pref;
            SDL_free(pref);
        }
    }
    rmexe::ensure_user_rom_dirs(data_dir);
    if (asset_dir.empty()) asset_dir = data_dir;
    search_dirs.push_back(data_dir);
#endif

    std::string base_dir;
    if (char* b = SDL_GetBasePath()) {
        base_dir = b;
        SDL_free(b);
    }
    if (!asset_dir.empty() &&
        std::find(search_dirs.begin(), search_dirs.end(), asset_dir) == search_dirs.end()) {
        search_dirs.push_back(asset_dir);
    }
    if (!base_dir.empty() &&
        std::find(search_dirs.begin(), search_dirs.end(), base_dir) == search_dirs.end()) {
        search_dirs.push_back(base_dir);
    }

    std::string import_dest_root;
#if defined(__ANDROID__) || defined(__IPHONEOS__)
    import_dest_root = !data_dir.empty() ? data_dir : asset_dir;
#else
    if (!asset_dir.empty()) import_dest_root = asset_dir;
    else if (!base_dir.empty()) import_dest_root = base_dir;
    else import_dest_root = ".";
#endif

    std::vector<rmexe::CollectionTitle> titles;
    {
        rmexe::CollectionTitle pon;
        pon.id = "pon";
        pon.jp_zh_title = "ROCKMAN EXE PON";
        pon.en_title = "MEGAMAN BN PON";
        pon.subtitle = "PHANTOM OF NETWORK";
        pon.zh_pack_name = "pon_zh.json";
#if defined(RMEXE_HAVE_PON_JP) || defined(RMEXE_HAVE_PON_JP_V11)
        pon.jp.compiled = true;
        pon.jp.is_en = false;
        pon.jp.jar_rel = "assets/PoN_jp/bin/PoN.jar";
        pon.jp.sp_rel = "assets/PoN_jp/sp/PoN.sp";
        pon.jp.alt_jar_rel = "assets/PoN_jp_v11/bin/PoN.jar";
        pon.jp.alt_sp_rel = "assets/PoN_jp_v11/sp/PoN.sp";
#ifdef RMEXE_HAVE_PON_JP
        pon.jp.mod = &rmexe::game_pon_jp::get_game_module();
#endif
#ifdef RMEXE_HAVE_PON_JP_V11
        pon.jp.v11_mod = &rmexe::game_pon_jp_v11::get_game_module();
#endif
#endif
#ifdef RMEXE_HAVE_PON_EN
        pon.en.compiled = true;
        pon.en.is_en = true;
        pon.en.jar_rel = "assets/PoN/bin/PoN.jar";
        pon.en.sp_rel = "assets/PoN/sp/PoN.sp";
        pon.en.mod = &rmexe::game_pon_en::get_game_module();
#endif
        if (pon.jp.compiled || pon.en.compiled) titles.push_back(pon);
    }
    {
        rmexe::CollectionTitle lon;
        lon.id = "lon";
        lon.jp_zh_title = "ROCKMAN EXE LON";
        lon.en_title = "MEGAMAN BN LON";
        lon.subtitle = "LEGEND OF NETWORK";
        lon.zh_pack_name = "lon_zh.json";
#if defined(RMEXE_HAVE_LON_JP) || defined(RMEXE_HAVE_LON_JP_V11)
        lon.jp.compiled = true;
        lon.jp.is_en = false;
        lon.jp.jar_rel = "assets/LoN_jp/bin/LoN.jar";
        lon.jp.sp_rel = "assets/LoN_jp/sp/LoN.sp";
        lon.jp.alt_jar_rel = "assets/LoN_jp_v11/bin/LoN.jar";
        lon.jp.alt_sp_rel = "assets/LoN_jp_v11/sp/LoN.sp";
#ifdef RMEXE_HAVE_LON_JP
        lon.jp.mod = &rmexe::game_lon_jp::get_game_module();
#endif
#ifdef RMEXE_HAVE_LON_JP_V11
        lon.jp.v11_mod = &rmexe::game_lon_jp_v11::get_game_module();
#endif
#endif
#ifdef RMEXE_HAVE_LON_EN
        lon.en.compiled = true;
        lon.en.is_en = true;
        lon.en.jar_rel = "assets/LoN/bin/LoN.jar";
        lon.en.sp_rel = "assets/LoN/sp/LoN.sp";
        lon.en.mod = &rmexe::game_lon_en::get_game_module();
#endif
        if (lon.jp.compiled || lon.en.compiled) titles.push_back(lon);
    }

    auto rescan_fn = [&]() {
        rmexe::rescan_collection_titles(titles, search_dirs);
    };
    rescan_fn();

    int pick_title = 0;
    rmexe::LauncherLang pick_lang = has_req_lang ? req_lang : rmexe::LauncherLang::Zh;
    bool legacy_explicit_rom = false;

    auto find_first_ready_lang = [&](const rmexe::CollectionTitle& t, rmexe::LauncherLang preferred, rmexe::LauncherLang& out_l) {
        rmexe::LauncherLang order[3] = {
            preferred,
            rmexe::LauncherLang::Zh,
            rmexe::LauncherLang::Jp,
        };
        for (rmexe::LauncherLang l : order) {
            if (rmexe::is_lang_ready(t, l)) { out_l = l; return true; }
        }
        for (rmexe::LauncherLang l : {rmexe::LauncherLang::Zh, rmexe::LauncherLang::Jp, rmexe::LauncherLang::En}) {
            if (rmexe::is_lang_ready(t, l)) { out_l = l; return true; }
        }
        return false;
    };

    bool found_default = false;
    if (!has_req_lang) {
        for (rmexe::LauncherLang l : {rmexe::LauncherLang::Zh, rmexe::LauncherLang::Jp, rmexe::LauncherLang::En}) {
            for (int i = 0; i < static_cast<int>(titles.size()); ++i) {
                if (rmexe::is_lang_ready(titles[i], l)) {
                    pick_title = i;
                    pick_lang = l;
                    found_default = true;
                    break;
                }
            }
            if (found_default) break;
        }
    } else {
        for (int i = 0; i < static_cast<int>(titles.size()); ++i) {
            if (rmexe::is_lang_ready(titles[i], req_lang)) {
                pick_title = i;
                pick_lang = req_lang;
                found_default = true;
                break;
            }
        }
    }

    struct LauncherSDL {
        SDL_Window* window = nullptr;
        SDL_Renderer* renderer = nullptr;
        ~LauncherSDL() {
            // The menu clears both pointers when it handles its own shutdown.
            if (!window) return;
            if (renderer) SDL_DestroyRenderer(renderer);
            SDL_DestroyWindow(window);
            SDL_Quit();
        }
    } launcher_sdl;
    bool first_iteration = true;

    while (true) {
        bool proceed = false;
        if (first_iteration && !req_game.empty()) {
            auto find_title_idx = [&](const std::string& tid) -> int {
                for (int i = 0; i < static_cast<int>(titles.size()); ++i) {
                    if (tid == titles[i].id) return i;
                }
                return -1;
            };
            if (req_game == "pon_jp" || req_game == "lon_jp") {
                int idx = find_title_idx(req_game.substr(0, 3));
                if (idx >= 0) {
                    pick_title = idx;
                    pick_lang = (has_req_lang && req_lang == rmexe::LauncherLang::Jp) ? rmexe::LauncherLang::Jp : rmexe::LauncherLang::Zh;
                    legacy_explicit_rom = true;
                    proceed = titles[idx].jp.compiled;
                }
            } else if (req_game == "pon_en" || req_game == "lon_en") {
                int idx = find_title_idx(req_game.substr(0, 3));
                if (idx >= 0) {
                    pick_title = idx;
                    pick_lang = rmexe::LauncherLang::En;
                    legacy_explicit_rom = true;
                    proceed = titles[idx].en.compiled;
                }
            } else {
                int idx = find_title_idx(req_game);
                if (idx >= 0) {
                    pick_title = idx;
                    if (has_req_lang) {
                        pick_lang = req_lang;
                    } else {
                        find_first_ready_lang(titles[idx], rmexe::LauncherLang::Zh, pick_lang);
                    }
                    proceed = rmexe::variant_for_lang(titles[idx], pick_lang).compiled;
                }
            }
        } else if (headless) {
            proceed = first_iteration && found_default;
        } else {
            rescan_fn();
            proceed = rmexe::run_collection_launcher(titles, pick_title, pick_lang, import_dest_root, rescan_fn, scale, launcher_sdl.window, launcher_sdl.renderer);
        }
        first_iteration = false;

        if (!proceed || pick_title < 0 || pick_title >= static_cast<int>(titles.size())) {
            SDL_Log("RMEXE launcher exited without selecting a game (proceed=%d, pick_title=%d)", proceed ? 1 : 0, pick_title);
            return 0;
        }

        // Re-verify ROM variant on disk right before launching (guards against async/external swaps).
        rescan_fn();
        const auto& chosen_title = titles[pick_title];
        const auto& chosen_var = rmexe::variant_for_lang(chosen_title, pick_lang);
        const rmexe::GameModule* active_mod = chosen_var.active_mod();
        if (!chosen_var.compiled || !active_mod) {
            SDL_Log("RMEXE selected variant not compiled or ROM/module mismatch (title=%s, lang=%d, v11=%d)",
                    chosen_title.id, static_cast<int>(pick_lang), chosen_var.jar_is_v11 ? 1 : 0);
            if (!headless && req_game.empty()) {
                continue;
            }
            return 1;
        }

        if (legacy_explicit_rom) {
            if (!req_lang_raw.empty()) rmexe::set_cli_lang_mode(req_lang_raw);
            else rmexe::clear_cli_lang_mode();
        } else if (pick_lang == rmexe::LauncherLang::Zh) {
            rmexe::set_cli_lang_mode("zh");
        } else if (pick_lang == rmexe::LauncherLang::Jp) {
            rmexe::set_cli_lang_mode("orig");
        } else {
            rmexe::clear_cli_lang_mode();
        }

        std::string jar_path = !chosen_var.resolved_jar_path.empty()
                                   ? chosen_var.resolved_jar_path
                                   : rmexe::resolve_entry_path(chosen_var.jar_rel, search_dirs);
        std::string sp_path = !chosen_var.resolved_sp_path.empty()
                                  ? chosen_var.resolved_sp_path
                                  : rmexe::resolve_entry_path(chosen_var.sp_rel, search_dirs);
        std::string win_title = rmexe::title_for_lang(chosen_title, pick_lang);
        SDL_Log("RMEXE launching %s lang=%d (jar=%s, sp=%s)", chosen_title.id, static_cast<int>(pick_lang), jar_path.c_str(), sp_path.c_str());

        bool returned_to_launcher = false;
        {
            rmexe::DojaRuntime rt;
            if (launcher_sdl.window && launcher_sdl.renderer) {
                rt.attach_external_sdl(launcher_sdl.window, launcher_sdl.renderer);
            }
            if (!config_path.empty()) rt.set_config_path(config_path);
            if (!data_dir.empty()) rt.set_data_dir(data_dir);
            if (!asset_dir.empty()) rt.set_asset_dir(asset_dir);
            rt.set_touch_controls(touch_mode);
            rt.set_collection_mode(!headless);
            rt.set_headless(headless);
            rt.set_render_fps(fps);
            rt.set_fast_forward(fast_forward);
            if (max_frames > 0) rt.set_max_frames(max_frames);
            rt.set_game_module(active_mod);

            if (!rt.init(jar_path, sp_path, "", scale, win_title)) {
                SDL_Log("RMEXE DojaRuntime::init FAILED for %s", chosen_title.id);
                return 1;
            }

            try {
                active_mod->static_init(rt);
                rmexe::Ref app = active_mod->create_app_main(rt);
                active_mod->start_app(rt, app);
            } catch (const rmexe::ReturnToLauncherException&) {
                SDL_Log("RMEXE returned to collection launcher");
                returned_to_launcher = true;
            } catch (const rmexe::JavaException& ex) {
                SDL_Log("RMEXE Uncaught JavaException ref=%d", ex.exc_ref);
                std::cerr << "[Uncaught JavaException] ref=" << ex.exc_ref << "\n";
                return 2;
            } catch (const std::exception& ex) {
                SDL_Log("RMEXE Fatal Error: %s", ex.what());
                std::cerr << "[Fatal Error] " << ex.what() << "\n";
                return 3;
            }
        }
        if (!returned_to_launcher) {
            break;
        }
        legacy_explicit_rom = false;
    }
    return 0;
}
