#if !defined(__ANDROID__) && !defined(__IPHONEOS__)
#define SDL_MAIN_HANDLED
#endif
#include "doja_runtime.hpp"
#include "net_config.hpp"
#include "touch_controls.hpp"
#include "../common/cp932_table.hpp"
#include "../common/localization.hpp"
#include "../common/pvp_protocol.hpp"
#include "../common/ymu762_fm.hpp"

#if __has_include(<SDL2/SDL.h>)
#include <SDL2/SDL.h>
#else
#include <SDL.h>
#endif
#include <zlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif
#if defined(__linux__) && !defined(__ANDROID__)
#include <sys/prctl.h>
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include "../common/stb_truetype.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#define TSF_IMPLEMENTATION
#include "../common/tsf.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>

namespace rmexe {

DojaRuntime* g_runtime = nullptr;

// ============================================================================
// Portable CJK + English 12px Font Engine (EBLC/EBDT 12x12 Bitmap + stb_truetype)
// ============================================================================
namespace {

inline int default_doja_char_width(uint32_t cp) {
    return (cp < 0x80 || (cp >= 0xFF61 && cp <= 0xFF9F)) ? 6 : 12;
}

inline bool in_bounds(const std::vector<uint8_t>& buf, size_t off, size_t len) {
    return off <= buf.size() && len <= buf.size() - off;
}

inline bool read_u16_be(const std::vector<uint8_t>& buf, size_t off, uint16_t& out) {
    if (!in_bounds(buf, off, 2)) return false;
    out = static_cast<uint16_t>((static_cast<uint16_t>(buf[off]) << 8) |
                                static_cast<uint16_t>(buf[off + 1]));
    return true;
}

inline bool read_u32_be(const std::vector<uint8_t>& buf, size_t off, uint32_t& out) {
    if (!in_bounds(buf, off, 4)) return false;
    out = (static_cast<uint32_t>(buf[off]) << 24) |
          (static_cast<uint32_t>(buf[off + 1]) << 16) |
          (static_cast<uint32_t>(buf[off + 2]) << 8) |
          static_cast<uint32_t>(buf[off + 3]);
    return true;
}

inline int8_t read_i8(const std::vector<uint8_t>& buf, size_t off) {
    return static_cast<int8_t>(buf[off]);
}

inline bool has_font_extension(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& ch : ext) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return ext == ".ttf" || ext == ".ttc" || ext == ".otf";
}

inline std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

inline bool looks_like_pixel_font_path(const std::string& path) {
    std::string fn = to_lower_ascii(std::filesystem::path(path).filename().string());
    return fn.find("pixel") != std::string::npos ||
           fn.find("zpix") != std::string::npos ||
           fn.find("cubic") != std::string::npos ||
           fn.find("bitmap") != std::string::npos ||
           fn.find("unifont") != std::string::npos ||
           fn.find("misaki") != std::string::npos ||
           fn.find("galmuri") != std::string::npos ||
           fn.find("dotgothic") != std::string::npos ||
           fn.find("boutique") != std::string::npos ||
           fn == "msgothic.ttc" || fn == "simsun.ttc" || fn == "mingliu.ttc";
}

inline std::string friendly_font_display_name(const std::string& path_or_name, UiLang lang = UiLang::Zh) {
    std::filesystem::path p(path_or_name);
    std::string fn = to_lower_ascii(p.filename().string());
    if (fn.find("notosanssc") != std::string::npos || fn.find("noto_sans_sc") != std::string::npos ||
        fn.find("sourcehansans") != std::string::npos) {
        return ui_tr(lang, "思源黑体", "源ノ角ゴシック", "Noto Sans");
    }
    if (fn.find("sarasa") != std::string::npos) return ui_tr(lang, "更纱黑体", "更紗ゴシック", "Sarasa Gothic");
    if (fn.find("chillduan") != std::string::npos) return ui_tr(lang, "寒蝉端黑体", "ChillDuan", "ChillDuan");
    if (fn.find("wqy-microhei") != std::string::npos || fn.find("wqymicrohei") != std::string::npos) {
        return ui_tr(lang, "文泉驿微米黑", "WQY微米黒", "WQY MicroHei");
    }
    if (fn.find("wqy-zenhei") != std::string::npos || fn.find("wqyzenhei") != std::string::npos) {
        return ui_tr(lang, "文泉驿正黑", "WQY正黒", "WQY ZenHei");
    }
    if (fn.find("fusion-pixel") != std::string::npos || fn.find("fusion_pixel") != std::string::npos) {
        return ui_tr(lang, "缝合像素", "FusionPixel", "Fusion Pixel");
    }
    if (fn.find("zpix") != std::string::npos) return ui_tr(lang, "Zpix像素", "Zpix", "Zpix Pixel");
    if (fn.find("cubic_11") != std::string::npos || fn.find("cubic-11") != std::string::npos ||
        fn.find("cubic11") != std::string::npos) {
        return ui_tr(lang, "俐方体11号", "Cubic 11", "Cubic 11");
    }
    if (fn.find("unifont") != std::string::npos) return ui_tr(lang, "Unifont点阵", "Unifont", "Unifont");
    if (fn.find("msgothic") != std::string::npos) return "MS Gothic";
    if (fn.find("simsun") != std::string::npos) return ui_tr(lang, "宋体(点阵)", "SimSun", "SimSun");
    if (fn.find("mingliu") != std::string::npos) return ui_tr(lang, "细明体(点阵)", "MingLiU", "MingLiU");
    if (fn.find("msyh") != std::string::npos) return ui_tr(lang, "微软雅黑", "MS YaHei", "MS YaHei");
    if (fn.find("notosanscjk") != std::string::npos) return "Noto CJK";

    std::string stem = p.stem().string();
    if (stem.empty()) stem = p.filename().string();
    if (stem.size() > 14) stem = stem.substr(0, 12) + "..";
    return stem.empty() ? ui_tr_s(lang, "默认字体", "デフォルト", "Default Font") : stem;
}

// Premultiplied ARGB8888 Porter-Duff OVER compositing helpers for decoupled text overlays
inline void blend_pm_over(uint32_t& dst_pm, uint8_t sr, uint8_t sg, uint8_t sb, uint32_t sa) {
    if (sa == 0) return;
    uint32_t spr = (static_cast<uint32_t>(sr) * sa + 127u) / 255u;
    uint32_t spg = (static_cast<uint32_t>(sg) * sa + 127u) / 255u;
    uint32_t spb = (static_cast<uint32_t>(sb) * sa + 127u) / 255u;
    if (sa >= 255u || dst_pm == 0u) {
        dst_pm = (sa << 24) | (spr << 16) | (spg << 8) | spb;
        return;
    }
    uint32_t inv_a = 255u - sa;
    uint32_t da = (dst_pm >> 24) & 0xFFu;
    uint32_t dpr = (dst_pm >> 16) & 0xFFu;
    uint32_t dpg = (dst_pm >> 8) & 0xFFu;
    uint32_t dpb = dst_pm & 0xFFu;
    uint32_t oa = std::min<uint32_t>(255u, sa + (da * inv_a + 127u) / 255u);
    uint32_t opr = std::min<uint32_t>(255u, spr + (dpr * inv_a + 127u) / 255u);
    uint32_t opg = std::min<uint32_t>(255u, spg + (dpg * inv_a + 127u) / 255u);
    uint32_t opb = std::min<uint32_t>(255u, spb + (dpb * inv_a + 127u) / 255u);
    dst_pm = (oa << 24) | (opr << 16) | (opg << 8) | opb;
}

inline void blend_pm_pixel_over(uint32_t& dst_pm, uint32_t src_pm) {
    uint32_t sa = (src_pm >> 24) & 0xFFu;
    if (sa == 0) return;
    if (sa >= 255u || dst_pm == 0u) {
        dst_pm = src_pm;
        return;
    }
    uint32_t inv_a = 255u - sa;
    uint32_t spr = (src_pm >> 16) & 0xFFu;
    uint32_t spg = (src_pm >> 8) & 0xFFu;
    uint32_t spb = src_pm & 0xFFu;
    uint32_t da = (dst_pm >> 24) & 0xFFu;
    uint32_t dpr = (dst_pm >> 16) & 0xFFu;
    uint32_t dpg = (dst_pm >> 8) & 0xFFu;
    uint32_t dpb = dst_pm & 0xFFu;
    uint32_t oa = std::min<uint32_t>(255u, sa + (da * inv_a + 127u) / 255u);
    uint32_t opr = std::min<uint32_t>(255u, spr + (dpr * inv_a + 127u) / 255u);
    uint32_t opg = std::min<uint32_t>(255u, spg + (dpg * inv_a + 127u) / 255u);
    uint32_t opb = std::min<uint32_t>(255u, spb + (dpb * inv_a + 127u) / 255u);
    dst_pm = (oa << 24) | (opr << 16) | (opg << 8) | opb;
}

inline uint32_t composite_pm_over_opaque(uint32_t bg_rgb, uint32_t pm) {
    uint32_t sa = (pm >> 24) & 0xFFu;
    if (sa == 0) return bg_rgb | 0xFF000000u;
    if (sa >= 255u) return pm | 0xFF000000u;
    uint32_t inv_a = 255u - sa;
    uint32_t spr = (pm >> 16) & 0xFFu;
    uint32_t spg = (pm >> 8) & 0xFFu;
    uint32_t spb = pm & 0xFFu;
    uint32_t dr = (bg_rgb >> 16) & 0xFFu;
    uint32_t dg = (bg_rgb >> 8) & 0xFFu;
    uint32_t db = bg_rgb & 0xFFu;
    uint32_t nr = std::min<uint32_t>(255u, spr + (dr * inv_a + 127u) / 255u);
    uint32_t ng = std::min<uint32_t>(255u, spg + (dg * inv_a + 127u) / 255u);
    uint32_t nb = std::min<uint32_t>(255u, spb + (db * inv_a + 127u) / 255u);
    return 0xFF000000u | (nr << 16) | (ng << 8) | nb;
}

inline void attenuate_pm(uint32_t& dst_pm, uint32_t cover_alpha) {
    if (dst_pm == 0 || cover_alpha == 0) return;
    if (cover_alpha >= 255u) {
        dst_pm = 0;
        return;
    }
    uint32_t keep = 255u - cover_alpha;
    uint32_t da = ((dst_pm >> 24) & 0xFFu) * keep / 255u;
    uint32_t dpr = ((dst_pm >> 16) & 0xFFu) * keep / 255u;
    uint32_t dpg = ((dst_pm >> 8) & 0xFFu) * keep / 255u;
    uint32_t dpb = (dst_pm & 0xFFu) * keep / 255u;
    dst_pm = (da << 24) | (dpr << 16) | (dpg << 8) | dpb;
}

inline void clear_hd_block(uint32_t* hd_buf, int logic_w, int logic_h, int hd_scale, int x, int y) {
    if (!hd_buf || x < 0 || y < 0 || x >= logic_w || y >= logic_h) return;
    int hw = logic_w * hd_scale;
    int hy0 = y * hd_scale;
    int hx0 = x * hd_scale;
    for (int sy = 0; sy < hd_scale; ++sy) {
        uint32_t* row = hd_buf + (hy0 + sy) * hw + hx0;
        for (int sx = 0; sx < hd_scale; ++sx) {
            row[sx] = 0;
        }
    }
}

inline void attenuate_hd_block(uint32_t* hd_buf, int logic_w, int logic_h, int hd_scale, int x, int y, uint32_t cover_alpha) {
    if (!hd_buf || x < 0 || y < 0 || x >= logic_w || y >= logic_h || cover_alpha == 0) return;
    if (cover_alpha >= 255u) {
        clear_hd_block(hd_buf, logic_w, logic_h, hd_scale, x, y);
        return;
    }
    int hw = logic_w * hd_scale;
    int hy0 = y * hd_scale;
    int hx0 = x * hd_scale;
    for (int sy = 0; sy < hd_scale; ++sy) {
        uint32_t* row = hd_buf + (hy0 + sy) * hw + hx0;
        for (int sx = 0; sx < hd_scale; ++sx) {
            attenuate_pm(row[sx], cover_alpha);
        }
    }
}

std::atomic<bool> g_quit_signal{false};

void on_termination_signal(int sig) {
    g_quit_signal.store(true, std::memory_order_relaxed);
    std::signal(sig, SIG_DFL);
}

std::string get_exe_base_dir() {
    char* base = SDL_GetBasePath();
    if (!base) return "";
    std::string s(base);
    SDL_free(base);
    return s;
}

std::string resolve_runtime_path(const std::string& rel_or_abs, const std::string& base_dir) {
    if (rel_or_abs.empty()) return rel_or_abs;
    std::error_code ec;
    if (std::filesystem::exists(rel_or_abs, ec) || std::filesystem::path(rel_or_abs).is_absolute() || base_dir.empty()) {
        return rel_or_abs;
    }
    std::filesystem::path cand = std::filesystem::path(base_dir) / rel_or_abs;
    if (std::filesystem::exists(cand, ec)) {
        return cand.string();
    }
    return rel_or_abs;
}

struct StbFontEngine {
    struct CachedGlyph {
        bool valid = false;
        bool is_bitmap = false;
        int adv_x = 6;
        int xoff = 0;
        int yoff = 0;
        int width = 0;
        int rows = 0;
        std::vector<uint8_t> bmp;
    };

    struct FontFace {
        std::shared_ptr<const std::vector<uint8_t>> font_bytes;
        stbtt_fontinfo info{};
        std::string file_name;
        std::string display_name;
        bool user_selectable = false;
        float scale = 1.0f;
        float pixel_scale = 1.0f;
        bool has_cjk = false;
        bool has_eblc_12 = false;
        bool is_pixel_outline = false;
        uint32_t eblc_off = 0;
        uint32_t eblc_len = 0;
        uint32_t ebdt_off = 0;
        uint32_t ebdt_len = 0;
        uint32_t subtable_array_off = 0;
        uint32_t num_subtables = 0;
        std::unordered_map<int, int> hd_y_adjust_by_scale;
    };

    std::string cli_pixel_font_path;
    std::string cli_hd_font_path;
    std::unordered_map<std::string, std::shared_ptr<const std::vector<uint8_t>>> file_bytes_cache;
    std::vector<FontFace> pixel_faces;
    std::vector<FontFace> hd_faces;
    std::vector<std::string> pixel_loaded_keys;
    std::vector<std::string> hd_loaded_keys;
    std::vector<size_t> selectable_pixel_indices;
    std::vector<size_t> selectable_hd_indices;
    size_t active_pixel_idx = 0;
    size_t active_hd_idx = 0;
    bool loaded = false;
    bool initialized = false;
    std::unordered_map<uint32_t, CachedGlyph> pixel_cache;
    std::unordered_map<uint64_t, CachedGlyph> hd_cache;
    std::unordered_map<uint64_t, CachedGlyph> sized_cache;
    uint64_t font_gen = 1;

    size_t selectable_font_count(bool hd) const {
        return hd ? selectable_hd_indices.size() : selectable_pixel_indices.size();
    }

    size_t current_selectable_pos(bool hd) const {
        const auto& sel = hd ? selectable_hd_indices : selectable_pixel_indices;
        size_t active = hd ? active_hd_idx : active_pixel_idx;
        for (size_t i = 0; i < sel.size(); ++i) {
            if (sel[i] == active) return i;
        }
        return 0;
    }

    std::string current_font_display_name(bool hd, UiLang lang = UiLang::Zh) const {
        const auto& faces = hd ? hd_faces : pixel_faces;
        size_t active = hd ? active_hd_idx : active_pixel_idx;
        if (active < faces.size()) {
            if (!faces[active].file_name.empty()) {
                return friendly_font_display_name(faces[active].file_name, lang);
            }
            if (!faces[active].display_name.empty()) {
                return faces[active].display_name;
            }
        }
        return ui_tr(lang, "默认", "標準", "Default");
    }

    std::string current_font_filename(bool hd) const {
        const auto& faces = hd ? hd_faces : pixel_faces;
        size_t active = hd ? active_hd_idx : active_pixel_idx;
        if (active < faces.size()) return faces[active].file_name;
        return "";
    }

    bool select_font_by_name(bool hd, const std::string& target_name) {
        if (target_name.empty()) return false;
        const auto& faces = hd ? hd_faces : pixel_faces;
        const auto& sel = hd ? selectable_hd_indices : selectable_pixel_indices;
        std::string want = to_lower_ascii(std::filesystem::path(target_name).filename().string());
        for (size_t idx : sel) {
            if (idx < faces.size() && to_lower_ascii(faces[idx].file_name) == want) {
                if (hd) {
                    if (active_hd_idx != idx) {
                        active_hd_idx = idx;
                        hd_cache.clear();
                        sized_cache.clear();
                        ++font_gen;
                    }
                } else {
                    if (active_pixel_idx != idx) {
                        active_pixel_idx = idx;
                        pixel_cache.clear();
                        sized_cache.clear();
                        ++font_gen;
                    }
                }
                return true;
            }
        }
        return false;
    }

    std::string cycle_font(bool hd, int dir) {
        const auto& sel = hd ? selectable_hd_indices : selectable_pixel_indices;
        const auto& faces = hd ? hd_faces : pixel_faces;
        if (sel.empty() || faces.empty()) return "";
        size_t pos = current_selectable_pos(hd);
        size_t n = sel.size();
        size_t next_pos = (pos + n + (dir >= 0 ? 1u : (n - 1u))) % n;
        size_t next_idx = sel[next_pos];
        if (hd) {
            active_hd_idx = next_idx;
            hd_cache.clear();
            sized_cache.clear();
            ++font_gen;
        } else {
            active_pixel_idx = next_idx;
            pixel_cache.clear();
            sized_cache.clear();
            ++font_gen;
        }
        return faces[next_idx].file_name;
    }

    static std::string canonical_path_key(const std::string& path) {
        std::error_code ec;
        std::filesystem::path p(path);
        std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
        std::string key = ec ? p.lexically_normal().string() : canon.string();
#ifdef _WIN32
        for (char& ch : key) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
#endif
        return key;
    }

    static bool parse_eblc_12(FontFace& face, int sfnt_off) {
        if (sfnt_off < 0 || !face.font_bytes) return false;
        const auto& buf = *face.font_bytes;
        uint16_t num_tables = 0;
        if (!read_u16_be(buf, static_cast<size_t>(sfnt_off) + 4, num_tables)) return false;
        if (num_tables == 0 || num_tables > 256) return false;
        size_t dir_off = static_cast<size_t>(sfnt_off) + 12;
        if (!in_bounds(buf, dir_off, static_cast<size_t>(num_tables) * 16)) return false;

        uint32_t eblc_off = 0, eblc_len = 0;
        uint32_t ebdt_off = 0, ebdt_len = 0;
        uint32_t bloc_off = 0, bloc_len = 0;
        uint32_t bdat_off = 0, bdat_len = 0;

        for (uint16_t i = 0; i < num_tables; ++i) {
            size_t rec = dir_off + static_cast<size_t>(i) * 16;
            uint32_t toff = 0, tlen = 0;
            if (!read_u32_be(buf, rec + 8, toff) || !read_u32_be(buf, rec + 12, tlen)) continue;
            if (!in_bounds(buf, toff, tlen)) continue;
            if (std::memcmp(&buf[rec], "EBLC", 4) == 0) {
                eblc_off = toff; eblc_len = tlen;
            } else if (std::memcmp(&buf[rec], "EBDT", 4) == 0) {
                ebdt_off = toff; ebdt_len = tlen;
            } else if (std::memcmp(&buf[rec], "bloc", 4) == 0) {
                bloc_off = toff; bloc_len = tlen;
            } else if (std::memcmp(&buf[rec], "bdat", 4) == 0) {
                bdat_off = toff; bdat_len = tlen;
            }
        }

        if (eblc_len == 0 || ebdt_len == 0) {
            eblc_off = bloc_off; eblc_len = bloc_len;
            ebdt_off = bdat_off; ebdt_len = bdat_len;
        }
        if (eblc_len < 8 || ebdt_len < 4) return false;

        uint32_t num_sizes = 0;
        if (!read_u32_be(buf, static_cast<size_t>(eblc_off) + 4, num_sizes)) return false;
        if (num_sizes == 0 || num_sizes > 1024) return false;
        if (!in_bounds(buf, static_cast<size_t>(eblc_off) + 8, static_cast<size_t>(num_sizes) * 48)) {
            return false;
        }

        for (uint32_t s = 0; s < num_sizes; ++s) {
            size_t bo = static_cast<size_t>(eblc_off) + 8 + static_cast<size_t>(s) * 48;
            uint8_t ppem_x = buf[bo + 44];
            uint8_t ppem_y = buf[bo + 45];
            uint8_t bit_depth = buf[bo + 46];
            if (ppem_x != 12 || ppem_y != 12 || bit_depth != 1) continue;

            uint32_t sub_arr_rel = 0, num_sub = 0;
            if (!read_u32_be(buf, bo, sub_arr_rel) || !read_u32_be(buf, bo + 8, num_sub)) continue;
            if (sub_arr_rel > eblc_len || num_sub == 0 || num_sub > 65536) continue;
            uint64_t sub_arr_abs = static_cast<uint64_t>(eblc_off) + sub_arr_rel;
            if (sub_arr_abs > static_cast<uint64_t>(eblc_off) + eblc_len) continue;
            if (!in_bounds(buf, static_cast<size_t>(sub_arr_abs), static_cast<size_t>(num_sub) * 8)) continue;

            face.has_eblc_12 = true;
            face.eblc_off = eblc_off;
            face.eblc_len = eblc_len;
            face.ebdt_off = ebdt_off;
            face.ebdt_len = ebdt_len;
            face.subtable_array_off = static_cast<uint32_t>(sub_arr_abs);
            face.num_subtables = num_sub;
            return true;
        }
        return false;
    }

    static bool try_get_eblc_glyph(const FontFace& face, uint32_t cp, CachedGlyph& cg) {
        if (!face.has_eblc_12 || !face.font_bytes || cp > 0xFFFFu) return false;
        int gid_i = stbtt_FindGlyphIndex(&face.info, static_cast<int>(cp));
        if (gid_i <= 0 || gid_i > 0xFFFF) return false;
        uint16_t gid = static_cast<uint16_t>(gid_i);

        const auto& buf = *face.font_bytes;
        const size_t eblc_end = static_cast<size_t>(face.eblc_off) + face.eblc_len;
        const size_t ebdt_end = static_cast<size_t>(face.ebdt_off) + face.ebdt_len;

        for (uint32_t st = 0; st < face.num_subtables; ++st) {
            size_t entry = static_cast<size_t>(face.subtable_array_off) + static_cast<size_t>(st) * 8;
            uint16_t fg = 0, lg = 0;
            uint32_t add_off = 0;
            if (!read_u16_be(buf, entry, fg) || !read_u16_be(buf, entry + 2, lg) ||
                !read_u32_be(buf, entry + 4, add_off)) {
                continue;
            }
            if (gid < fg || gid > lg) continue;

            uint64_t ist64 = static_cast<uint64_t>(face.subtable_array_off) + add_off;
            if (ist64 + 8 > eblc_end) continue;
            size_t ist = static_cast<size_t>(ist64);

            uint16_t idx_fmt = 0, img_fmt = 0;
            uint32_t img_data_off = 0;
            if (!read_u16_be(buf, ist, idx_fmt) || !read_u16_be(buf, ist + 2, img_fmt) ||
                !read_u32_be(buf, ist + 4, img_data_off)) {
                continue;
            }
            if (img_data_off > face.ebdt_len) continue;
            uint64_t ebdt_base = static_cast<uint64_t>(face.ebdt_off) + img_data_off;

            bool found_glyph = false;
            uint64_t g_off64 = 0;
            uint32_t g_len = 0;
            bool has_const_metrics = false;
            uint8_t ch = 0, cw = 0, cadv = 0;
            int8_t cbx = 0, cby = 0;

            if (idx_fmt == 1) {
                size_t rel = static_cast<size_t>(gid - fg);
                size_t off_pos = ist + 8 + rel * 4;
                if (off_pos + 8 > eblc_end) continue;
                uint32_t o1 = 0, o2 = 0;
                if (read_u32_be(buf, off_pos, o1) && read_u32_be(buf, off_pos + 4, o2) && o2 > o1) {
                    g_off64 = ebdt_base + o1;
                    g_len = o2 - o1;
                    found_glyph = true;
                }
            } else if (idx_fmt == 2) {
                if (ist + 20 > eblc_end) continue;
                uint32_t img_sz = 0;
                if (!read_u32_be(buf, ist + 8, img_sz) || img_sz == 0) continue;
                ch = buf[ist + 12];
                cw = buf[ist + 13];
                cbx = read_i8(buf, ist + 14);
                cby = read_i8(buf, ist + 15);
                cadv = buf[ist + 16];
                has_const_metrics = true;
                g_off64 = ebdt_base + static_cast<uint64_t>(gid - fg) * img_sz;
                g_len = img_sz;
                found_glyph = true;
            } else if (idx_fmt == 3) {
                size_t rel = static_cast<size_t>(gid - fg);
                size_t off_pos = ist + 8 + rel * 2;
                if (off_pos + 4 > eblc_end) continue;
                uint16_t o1 = 0, o2 = 0;
                if (read_u16_be(buf, off_pos, o1) && read_u16_be(buf, off_pos + 2, o2) && o2 > o1) {
                    g_off64 = ebdt_base + o1;
                    g_len = static_cast<uint32_t>(o2 - o1);
                    found_glyph = true;
                }
            } else if (idx_fmt == 4) {
                if (ist + 12 > eblc_end) continue;
                uint32_t num_g = 0;
                if (!read_u32_be(buf, ist + 8, num_g) || num_g == 0) continue;
                if (static_cast<uint64_t>(ist) + 12 + (static_cast<uint64_t>(num_g) + 1) * 4 > eblc_end) continue;
                uint32_t lo = 0, hi = num_g;
                while (lo < hi) {
                    uint32_t mid = lo + (hi - lo) / 2;
                    uint16_t cgid = 0;
                    read_u16_be(buf, ist + 12 + static_cast<size_t>(mid) * 4, cgid);
                    if (cgid < gid) lo = mid + 1;
                    else hi = mid;
                }
                if (lo < num_g) {
                    size_t pair_off = ist + 12 + static_cast<size_t>(lo) * 4;
                    uint16_t cgid = 0, o1 = 0, o2 = 0;
                    if (read_u16_be(buf, pair_off, cgid) && cgid == gid &&
                        read_u16_be(buf, pair_off + 2, o1) && read_u16_be(buf, pair_off + 6, o2) && o2 > o1) {
                        g_off64 = ebdt_base + o1;
                        g_len = static_cast<uint32_t>(o2 - o1);
                        found_glyph = true;
                    }
                }
            } else if (idx_fmt == 5) {
                if (ist + 24 > eblc_end) continue;
                uint32_t img_sz = 0, num_g = 0;
                if (!read_u32_be(buf, ist + 8, img_sz) || img_sz == 0) continue;
                if (!read_u32_be(buf, ist + 20, num_g) || num_g == 0) continue;
                if (static_cast<uint64_t>(ist) + 24 + static_cast<uint64_t>(num_g) * 2 > eblc_end) continue;
                ch = buf[ist + 12];
                cw = buf[ist + 13];
                cbx = read_i8(buf, ist + 14);
                cby = read_i8(buf, ist + 15);
                cadv = buf[ist + 16];
                has_const_metrics = true;
                uint32_t lo = 0, hi = num_g;
                while (lo < hi) {
                    uint32_t mid = lo + (hi - lo) / 2;
                    uint16_t cgid = 0;
                    read_u16_be(buf, ist + 24 + static_cast<size_t>(mid) * 2, cgid);
                    if (cgid < gid) lo = mid + 1;
                    else hi = mid;
                }
                if (lo < num_g) {
                    uint16_t cgid = 0;
                    if (read_u16_be(buf, ist + 24 + static_cast<size_t>(lo) * 2, cgid) && cgid == gid) {
                        g_off64 = ebdt_base + static_cast<uint64_t>(lo) * img_sz;
                        g_len = img_sz;
                        found_glyph = true;
                    }
                }
            }

            if (!found_glyph) continue;
            if (g_off64 > ebdt_end || g_len > ebdt_end - g_off64) continue;
            size_t g_off = static_cast<size_t>(g_off64);

            uint8_t h = 0, w = 0, adv = 0;
            int8_t bx = 0, by = 0;
            size_t bmp_off = g_off;
            uint32_t hdr_sz = 0;
            bool byte_aligned = false;

            if (img_fmt == 1 || img_fmt == 2) {
                if (g_len < 5) return false;
                h = buf[g_off];
                w = buf[g_off + 1];
                bx = read_i8(buf, g_off + 2);
                by = read_i8(buf, g_off + 3);
                adv = buf[g_off + 4];
                hdr_sz = 5;
                bmp_off = g_off + 5;
                byte_aligned = (img_fmt == 1);
            } else if (img_fmt == 5) {
                if (!has_const_metrics) return false;
                h = ch; w = cw; bx = cbx; by = cby; adv = cadv;
                hdr_sz = 0;
                bmp_off = g_off;
                byte_aligned = false;
            } else if (img_fmt == 6 || img_fmt == 7) {
                if (g_len < 8) return false;
                h = buf[g_off];
                w = buf[g_off + 1];
                bx = read_i8(buf, g_off + 2);
                by = read_i8(buf, g_off + 3);
                adv = buf[g_off + 4];
                hdr_sz = 8;
                bmp_off = g_off + 8;
                byte_aligned = (img_fmt == 6);
            } else {
                return false;
            }

            if (w == 0 || h == 0) {
                cg.valid = true;
                cg.is_bitmap = true;
                cg.width = 0;
                cg.rows = 0;
                cg.xoff = 0;
                cg.yoff = 0;
                cg.adv_x = (adv > 0) ? static_cast<int>(adv) : default_doja_char_width(cp);
                cg.bmp.clear();
                return true;
            }
            if (w > 32 || h > 32) return false;

            uint32_t bpr = byte_aligned ? ((static_cast<uint32_t>(w) + 7u) / 8u) : 0u;
            uint32_t need_bytes = byte_aligned
                ? (bpr * static_cast<uint32_t>(h))
                : ((static_cast<uint32_t>(w) * static_cast<uint32_t>(h) + 7u) / 8u);
            if (hdr_sz + need_bytes > g_len || !in_bounds(buf, bmp_off, need_bytes)) return false;

            cg.width = static_cast<int>(w);
            cg.rows = static_cast<int>(h);
            cg.xoff = static_cast<int>(bx);
            cg.yoff = -static_cast<int>(by);
            cg.adv_x = (adv > 0) ? static_cast<int>(adv) : default_doja_char_width(cp);
            cg.bmp.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0);

            for (int ry = 0; ry < cg.rows; ++ry) {
                for (int rx = 0; rx < cg.width; ++rx) {
                    uint8_t byte_val = 0;
                    uint8_t mask = 0;
                    if (byte_aligned) {
                        byte_val = buf[bmp_off + static_cast<size_t>(ry) * bpr + static_cast<size_t>(rx >> 3)];
                        mask = static_cast<uint8_t>(0x80u >> (rx & 7));
                    } else {
                        size_t bit_idx = static_cast<size_t>(ry) * static_cast<size_t>(w) + static_cast<size_t>(rx);
                        byte_val = buf[bmp_off + (bit_idx >> 3)];
                        mask = static_cast<uint8_t>(0x80u >> (bit_idx & 7));
                    }
                    if ((byte_val & mask) != 0) {
                        cg.bmp[static_cast<size_t>(ry) * static_cast<size_t>(w) + static_cast<size_t>(rx)] = 255;
                    }
                }
            }
            cg.is_bitmap = true;
            cg.valid = true;
            return true;
        }
        return false;
    }

    bool try_load_face_into(std::vector<FontFace>& target_faces,
                            std::vector<std::string>& target_keys,
                            const std::string& path,
                            bool require_cjk,
                            bool require_eblc_only = false,
                            bool force_pixel_outline = false,
                            bool prefer_sc_ttc = false,
                            bool user_selectable = false) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) return false;

        std::string key = canonical_path_key(path);
        if (std::find(target_keys.begin(), target_keys.end(), key) != target_keys.end()) {
            return false;
        }

        std::shared_ptr<const std::vector<uint8_t>> bytes_ptr;
        auto cache_it = file_bytes_cache.find(key);
        if (cache_it != file_bytes_cache.end()) {
            bytes_ptr = cache_it->second;
        } else {
            std::ifstream f(path, std::ios::binary);
            if (!f) return false;
            auto vec = std::make_shared<std::vector<uint8_t>>(
                (std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()
            );
            if (vec->size() < 64) return false;
            bytes_ptr = vec;
            file_bytes_cache.emplace(key, bytes_ptr);
        }

        int ttc_idx = 0;
        if (prefer_sc_ttc && to_lower_ascii(path).find("notosanscjk") != std::string::npos) {
            if (stbtt_GetFontOffsetForIndex(bytes_ptr->data(), 2) >= 0) {
                ttc_idx = 2; // NotoSansCJK TTC index 2 is SC
            }
        }
        int offset = stbtt_GetFontOffsetForIndex(bytes_ptr->data(), ttc_idx);
        if (offset < 0) offset = stbtt_GetFontOffsetForIndex(bytes_ptr->data(), 0);
        if (offset < 0) return false;

        FontFace face{};
        face.font_bytes = bytes_ptr;
        if (!stbtt_InitFont(&face.info, face.font_bytes->data(), offset)) return false;

        face.file_name = std::filesystem::path(path).filename().string();
        face.display_name = friendly_font_display_name(face.file_name);
        face.user_selectable = user_selectable;

        face.has_cjk = (stbtt_FindGlyphIndex(&face.info, 0x3042) != 0 ||
                        stbtt_FindGlyphIndex(&face.info, 0x4E2D) != 0);
        if (require_cjk && !face.has_cjk) return false;

        parse_eblc_12(face, offset);
        if (require_eblc_only && !face.has_eblc_12) return false;

        face.scale = stbtt_ScaleForMappingEmToPixels(&face.info, 12.0f);
        if (face.scale <= 0.0f) {
            face.scale = stbtt_ScaleForPixelHeight(&face.info, 13.0f);
        }
        face.pixel_scale = stbtt_ScaleForMappingEmToPixels(&face.info, 12.0f);
        if (face.pixel_scale <= 0.0f) {
            face.pixel_scale = face.scale;
        }
        if (!face.has_eblc_12 && (force_pixel_outline || looks_like_pixel_font_path(path))) {
            face.is_pixel_outline = true;
        }

        target_keys.push_back(std::move(key));
        target_faces.push_back(std::move(face));
        return true;
    }

    void init(const std::string& base_dir, const std::string& extra_asset_dir = "") {
        if (initialized) return;
        initialized = true;
        pixel_faces.clear();
        hd_faces.clear();
        pixel_loaded_keys.clear();
        hd_loaded_keys.clear();
        selectable_pixel_indices.clear();
        selectable_hd_indices.clear();
        active_pixel_idx = 0;
        active_hd_idx = 0;
        pixel_cache.clear();
        hd_cache.clear();
        sized_cache.clear();
        ++font_gen;

        std::vector<std::string> asset_dirs;
        if (!extra_asset_dir.empty()) {
            asset_dirs.push_back((std::filesystem::path(extra_asset_dir) / "fonts").string());
            asset_dirs.push_back((std::filesystem::path(extra_asset_dir) / "assets" / "fonts").string());
        }
        if (!base_dir.empty()) {
            asset_dirs.push_back((std::filesystem::path(base_dir) / "fonts").string());
            asset_dirs.push_back((std::filesystem::path(base_dir) / "assets" / "fonts").string());
        }
        asset_dirs.push_back("fonts");
        asset_dirs.push_back("assets/fonts");

        std::vector<std::string> scanned_assets;
        for (const std::string& dir : asset_dirs) {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec)) continue;
            std::vector<std::string> extra;
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                if (ec) break;
                if (entry.is_regular_file(ec) && has_font_extension(entry.path())) {
                    extra.push_back(entry.path().string());
                }
            }
            std::sort(extra.begin(), extra.end());
            scanned_assets.insert(scanned_assets.end(), extra.begin(), extra.end());
        }

#ifdef _WIN32
        const char* win_dir = std::getenv("WINDIR");
        std::string wfonts = (win_dir && *win_dir) ? (std::string(win_dir) + "\\Fonts\\") : "C:\\Windows\\Fonts\\";
#endif

        // ---- Chain 1: 12px Pixel Font Faces ----
        if (!cli_pixel_font_path.empty()) {
            std::string p = resolve_runtime_path(cli_pixel_font_path, base_dir);
            try_load_face_into(pixel_faces, pixel_loaded_keys, p, false, false, true, false, true);
        }

        const char* pixel_priority_names[] = {
            "pixel12.ttf", "pixel12.ttc", "fusion-pixel.ttf", "zpix.ttf", "Cubic_11_1.100_R.ttf",
            "msgothic.ttc", "simsun.ttc", "unifont.ttf"
        };
        for (const std::string& dir : asset_dirs) {
            for (const char* name : pixel_priority_names) {
                try_load_face_into(pixel_faces, pixel_loaded_keys, (std::filesystem::path(dir) / name).string(), false, false, false, false, true);
            }
        }
        for (const std::string& p : scanned_assets) {
            if (looks_like_pixel_font_path(p)) {
                try_load_face_into(pixel_faces, pixel_loaded_keys, p, false, false, false, false, true);
            }
        }

        // System 12x12 EBLC/EBDT bitmap fonts (Windows & WSL2)
#ifdef _WIN32
        try_load_face_into(pixel_faces, pixel_loaded_keys, wfonts + "msgothic.ttc", false, true);
        try_load_face_into(pixel_faces, pixel_loaded_keys, wfonts + "simsun.ttc", false, true);
        try_load_face_into(pixel_faces, pixel_loaded_keys, wfonts + "mingliu.ttc", false, true);
#else
        try_load_face_into(pixel_faces, pixel_loaded_keys, "/mnt/c/Windows/Fonts/msgothic.ttc", false, true);
        try_load_face_into(pixel_faces, pixel_loaded_keys, "/mnt/c/Windows/Fonts/simsun.ttc", false, true);
        try_load_face_into(pixel_faces, pixel_loaded_keys, "/mnt/c/Windows/Fonts/mingliu.ttc", false, true);
#endif

        // Pixel vector fallback (only 1 CJK fallback so missing glyphs stay readable)
        std::vector<std::string> cjk_fallbacks;
        for (const std::string& dir : asset_dirs) {
            cjk_fallbacks.push_back((std::filesystem::path(dir) / "wqy-microhei.ttc").string());
        }
        if (!base_dir.empty()) {
            cjk_fallbacks.push_back((std::filesystem::path(base_dir) / "wqy-microhei.ttc").string());
        }
        cjk_fallbacks.push_back("wqy-microhei.ttc");
#ifdef _WIN32
        cjk_fallbacks.push_back(wfonts + "msyh.ttc");
        cjk_fallbacks.push_back(wfonts + "YuGothR.ttc");
        cjk_fallbacks.push_back(wfonts + "meiryo.ttc");
#elif defined(__ANDROID__)
        cjk_fallbacks.push_back("/system/fonts/NotoSansCJK-Regular.ttc");
        cjk_fallbacks.push_back("/system/fonts/NotoSerifCJK-Regular.ttc");
        cjk_fallbacks.push_back("/system/fonts/DroidSansFallback.ttf");
#else
        cjk_fallbacks.push_back("/usr/share/fonts/truetype/wqy/wqy-microhei.ttc");
        cjk_fallbacks.push_back("/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc");
        cjk_fallbacks.push_back("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc");
        cjk_fallbacks.push_back("/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc");
        cjk_fallbacks.push_back("/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc");
#endif
        for (const auto& p : cjk_fallbacks) {
            if (try_load_face_into(pixel_faces, pixel_loaded_keys, p, true)) break;
        }
        if (pixel_faces.empty()) {
            const char* fallback_paths[] = {
#ifdef _WIN32
                "C:\\Windows\\Fonts\\arial.ttf",
#elif defined(__ANDROID__)
                "/system/fonts/Roboto-Regular.ttf",
                "/system/fonts/DroidSans.ttf",
#else
                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
#endif
            };
            for (const char* p : fallback_paths) {
                if (try_load_face_into(pixel_faces, pixel_loaded_keys, p, false)) break;
            }
        }

        // ---- Chain 2: HD Smooth Vector Font Faces ----
        if (!cli_hd_font_path.empty()) {
            std::string p = resolve_runtime_path(cli_hd_font_path, base_dir);
            try_load_face_into(hd_faces, hd_loaded_keys, p, false, false, false, true, true);
        }

        const char* hd_priority_names[] = {
            "hd_zh.ttf", "hd_zh.otf", "hd_zh.ttc",
            "NotoSansSC-Medium.ttf", "NotoSansSC_500Medium.ttf", "NotoSansSC-Regular.ttf",
            "sarasa-ui-sc-regular.ttf", "ChillDuanSans_Medium.otf", "wqy-microhei.ttc"
        };
        for (const std::string& dir : asset_dirs) {
            for (const char* name : hd_priority_names) {
                try_load_face_into(hd_faces, hd_loaded_keys, (std::filesystem::path(dir) / name).string(), false, false, false, true, true);
            }
        }
        for (const std::string& p : scanned_assets) {
            if (!looks_like_pixel_font_path(p)) {
                try_load_face_into(hd_faces, hd_loaded_keys, p, false, false, false, true, true);
            }
        }

        std::vector<std::string> hd_sys_fallbacks;
#ifdef _WIN32
        hd_sys_fallbacks.push_back(wfonts + "msyh.ttc");
        hd_sys_fallbacks.push_back(wfonts + "NotoSansSC-VF.ttf");
        hd_sys_fallbacks.push_back(wfonts + "Deng.ttf");
        hd_sys_fallbacks.push_back(wfonts + "YuGothM.ttc");
        hd_sys_fallbacks.push_back(wfonts + "meiryo.ttc");
#elif defined(__ANDROID__)
        hd_sys_fallbacks.push_back("/system/fonts/NotoSansCJK-Regular.ttc");
        hd_sys_fallbacks.push_back("/system/fonts/DroidSansFallback.ttf");
#else
        hd_sys_fallbacks.push_back("/mnt/c/Windows/Fonts/msyh.ttc");
        hd_sys_fallbacks.push_back("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc");
        hd_sys_fallbacks.push_back("/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc");
        hd_sys_fallbacks.push_back("/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc");
        hd_sys_fallbacks.push_back("/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc");
        hd_sys_fallbacks.push_back("/usr/share/fonts/truetype/wqy/wqy-microhei.ttc");
#endif
        for (const auto& p : hd_sys_fallbacks) {
            if (try_load_face_into(hd_faces, hd_loaded_keys, p, true, false, false, true)) break;
        }
        if (hd_faces.empty()) {
            const char* fallback_paths[] = {
#ifdef _WIN32
                "C:\\Windows\\Fonts\\arial.ttf",
#else
                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
#endif
            };
            for (const char* p : fallback_paths) {
                if (try_load_face_into(hd_faces, hd_loaded_keys, p, false)) break;
            }
        }

        for (size_t i = 0; i < pixel_faces.size(); ++i) {
            if (pixel_faces[i].user_selectable) selectable_pixel_indices.push_back(i);
        }
        if (selectable_pixel_indices.empty() && !pixel_faces.empty()) {
            selectable_pixel_indices.push_back(0);
        }
        active_pixel_idx = selectable_pixel_indices.empty() ? 0 : selectable_pixel_indices[0];

        for (size_t i = 0; i < hd_faces.size(); ++i) {
            if (hd_faces[i].user_selectable) selectable_hd_indices.push_back(i);
        }
        if (selectable_hd_indices.empty() && !hd_faces.empty()) {
            selectable_hd_indices.push_back(0);
        }
        active_hd_idx = selectable_hd_indices.empty() ? 0 : selectable_hd_indices[0];

        loaded = !pixel_faces.empty() || !hd_faces.empty();
    }

    const CachedGlyph* get_glyph(uint32_t cp) {
        if (pixel_faces.empty()) return nullptr;
        auto it = pixel_cache.find(cp);
        if (it != pixel_cache.end()) {
            return it->second.valid ? &it->second : nullptr;
        }

        CachedGlyph cg{};
        const size_t n_pix = pixel_faces.size();
        const size_t pref_pix = (active_pixel_idx < n_pix) ? active_pixel_idx : 0;
        auto pix_idx_at = [&](size_t step) -> size_t {
            if (step == 0) return pref_pix;
            return (step <= pref_pix) ? (step - 1) : step;
        };

        // Pass 1: Respect active selection then priority order across EBLC/EBDT strikes and dedicated pixel-outline fonts
        for (size_t step = 0; step < n_pix; ++step) {
            const auto& face = pixel_faces[pix_idx_at(step)];
            if (face.has_eblc_12) {
                if (try_get_eblc_glyph(face, cp, cg)) {
                    auto [ins_it, _] = pixel_cache.emplace(cp, std::move(cg));
                    return &ins_it->second;
                }
            } else if (face.is_pixel_outline) {
                int gidx = stbtt_FindGlyphIndex(&face.info, static_cast<int>(cp));
                if (gidx == 0) continue;

                int adv_raw = 0, lsb_raw = 0;
                stbtt_GetCodepointHMetrics(&face.info, static_cast<int>(cp), &adv_raw, &lsb_raw);
                int adv_px = static_cast<int>(std::lround(adv_raw * face.pixel_scale));

                int w = 0, h = 0, xoff = 0, yoff = 0;
                unsigned char* raw_bmp = stbtt_GetCodepointBitmap(&face.info, face.pixel_scale, face.pixel_scale, static_cast<int>(cp), &w, &h, &xoff, &yoff);
                if (raw_bmp && w > 0 && h > 0 && w < 64 && h < 64) {
                    cg.width = w;
                    cg.rows = h;
                    cg.xoff = xoff;
                    if (h <= 12) {
                        if (yoff < -10) yoff = -10;
                        else if (yoff + h > 2) yoff = 2 - h;
                    }
                    cg.yoff = yoff;
                    cg.bmp.resize(static_cast<size_t>(w * h));
                    for (int k = 0; k < w * h; ++k) {
                        cg.bmp[k] = (raw_bmp[k] >= 112) ? 255 : 0;
                    }
                } else {
                    cg.xoff = 0;
                    cg.yoff = 0;
                }
                if (raw_bmp) stbtt_FreeBitmap(raw_bmp, nullptr);

                int def_w = default_doja_char_width(cp);
                cg.adv_x = (cp < 0x80u && cg.width + std::max(0, cg.xoff) > def_w && adv_px > def_w) ? adv_px : def_w;
                cg.is_bitmap = true;
                cg.valid = true;
                auto [ins_it, _] = pixel_cache.emplace(cp, std::move(cg));
                return &ins_it->second;
            }
        }

        // Pass 2: Vector outline fallback via stb_truetype
        for (size_t step = 0; step < n_pix; ++step) {
            const auto& face = pixel_faces[pix_idx_at(step)];
            int gidx = stbtt_FindGlyphIndex(&face.info, static_cast<int>(cp));
            if (gidx == 0 && !(cp <= 0x7Fu && step + 1 == n_pix)) {
                continue;
            }

            int adv_raw = 0, lsb_raw = 0;
            stbtt_GetCodepointHMetrics(&face.info, static_cast<int>(cp), &adv_raw, &lsb_raw);
            int adv_px = static_cast<int>(std::lround(adv_raw * face.scale));
            cg.adv_x = (adv_px > 0) ? adv_px : default_doja_char_width(cp);

            int w = 0, h = 0, xoff = 0, yoff = 0;
            unsigned char* raw_bmp = stbtt_GetCodepointBitmap(&face.info, face.scale, face.scale, static_cast<int>(cp), &w, &h, &xoff, &yoff);
            if (raw_bmp && w > 0 && h > 0 && w < 64 && h < 64) {
                cg.width = w;
                cg.rows = h;
                cg.xoff = xoff;
                cg.yoff = yoff;
                cg.bmp.assign(raw_bmp, raw_bmp + (w * h));
            }
            if (raw_bmp) {
                stbtt_FreeBitmap(raw_bmp, nullptr);
            }
            cg.is_bitmap = false;
            cg.valid = true;
            auto [ins_it, _] = pixel_cache.emplace(cp, std::move(cg));
            return &ins_it->second;
        }

        pixel_cache.emplace(cp, std::move(cg));
        return nullptr;
    }

    const CachedGlyph* get_hd_glyph(uint32_t cp, int hd_scale) {
        if (hd_faces.empty()) return nullptr;
        hd_scale = std::clamp(hd_scale, 2, 4);
        uint64_t key = (static_cast<uint64_t>(hd_scale) << 32) | static_cast<uint64_t>(cp);
        auto it = hd_cache.find(key);
        if (it != hd_cache.end()) {
            return it->second.valid ? &it->second : nullptr;
        }

        CachedGlyph cg{};
        const size_t n_hd = hd_faces.size();
        const size_t pref_hd = (active_hd_idx < n_hd) ? active_hd_idx : 0;
        for (size_t step = 0; step < n_hd; ++step) {
            size_t i = (step == 0) ? pref_hd : ((step <= pref_hd) ? (step - 1) : step);
            auto& face = hd_faces[i];
            int gidx = stbtt_FindGlyphIndex(&face.info, static_cast<int>(cp));
            if (gidx == 0 && !(cp <= 0x7Fu && step + 1 == n_hd)) {
                continue;
            }

            float px_em = 11.0f * static_cast<float>(hd_scale);
            float scale_y = stbtt_ScaleForMappingEmToPixels(&face.info, px_em);
            if (scale_y <= 0.0f) {
                scale_y = stbtt_ScaleForPixelHeight(&face.info, 11.5f * static_cast<float>(hd_scale));
            }

            int hd_y_adjust = 0;
            auto yit = face.hd_y_adjust_by_scale.find(hd_scale);
            if (yit != face.hd_y_adjust_by_scale.end()) {
                hd_y_adjust = yit->second;
            } else {
                int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
                int ref_cp = 0x56FD; // '国'
                if (stbtt_FindGlyphIndex(&face.info, ref_cp) == 0) {
                    ref_cp = (stbtt_FindGlyphIndex(&face.info, 0x4E2D) != 0) ? 0x4E2D : 'H';
                }
                stbtt_GetCodepointBitmapBox(&face.info, ref_cp, scale_y, scale_y, &bx0, &by0, &bx1, &by1);
                hd_y_adjust = static_cast<int>(std::lround(-4.5f * static_cast<float>(hd_scale) - 0.5f * static_cast<float>(by0 + by1)));
                face.hd_y_adjust_by_scale[hd_scale] = hd_y_adjust;
            }

            int cell_w = default_doja_char_width(cp) * hd_scale;
            int adv_raw = 0, lsb_raw = 0;
            stbtt_GetCodepointHMetrics(&face.info, static_cast<int>(cp), &adv_raw, &lsb_raw);
            int raw_adv = static_cast<int>(std::lround(adv_raw * scale_y));
            float scale_x = scale_y;
            if (raw_adv > cell_w && raw_adv > 0) {
                scale_x = scale_y * (static_cast<float>(cell_w) / static_cast<float>(raw_adv));
            }

            int w = 0, h = 0, xoff = 0, yoff = 0;
            unsigned char* raw_bmp = stbtt_GetCodepointBitmap(&face.info, scale_x, scale_y, static_cast<int>(cp), &w, &h, &xoff, &yoff);
            int eff_adv = std::min(cell_w, static_cast<int>(std::lround(adv_raw * scale_x)));
            cg.xoff = xoff + (cell_w - eff_adv) / 2;
            cg.yoff = yoff + hd_y_adjust;
            cg.adv_x = cell_w;
            cg.is_bitmap = false;
            cg.valid = true;
            if (raw_bmp && w > 0 && h > 0 && w < 256 && h < 256) {
                cg.width = w;
                cg.rows = h;
                cg.bmp.assign(raw_bmp, raw_bmp + (w * h));
            }
            if (raw_bmp) {
                stbtt_FreeBitmap(raw_bmp, nullptr);
            }
            auto [ins_it, _] = hd_cache.emplace(key, std::move(cg));
            return &ins_it->second;
        }

        hd_cache.emplace(key, std::move(cg));
        return nullptr;
    }

    const CachedGlyph* get_sized_glyph(uint32_t cp, int target_px, bool prefer_hd_face) {
        if (hd_faces.empty() && pixel_faces.empty()) return nullptr;
        target_px = std::clamp(target_px, 6, 96);
        uint64_t key = (static_cast<uint64_t>(prefer_hd_face ? 1u : 0u) << 40) |
                       (static_cast<uint64_t>(target_px) << 32) |
                       static_cast<uint64_t>(cp);
        auto it = sized_cache.find(key);
        if (it != sized_cache.end()) {
            return it->second.valid ? &it->second : nullptr;
        }

        auto try_list = [&](const std::vector<FontFace>& faces, size_t active_idx, bool allow_last_ascii_fallback) -> const CachedGlyph* {
            const size_t n = faces.size();
            if (n == 0) return nullptr;
            const size_t pref = (active_idx < n) ? active_idx : 0;
            for (size_t step = 0; step < n; ++step) {
                size_t i = (step == 0) ? pref : ((step <= pref) ? (step - 1) : step);
                const auto& face = faces[i];
                int gidx = stbtt_FindGlyphIndex(&face.info, static_cast<int>(cp));
                if (gidx == 0 && !(allow_last_ascii_fallback && cp <= 0x7Fu && step + 1 == n)) {
                    continue;
                }
                float scale = stbtt_ScaleForPixelHeight(&face.info, static_cast<float>(target_px));
                if (scale <= 0.0f) continue;

                int adv_raw = 0, lsb_raw = 0;
                stbtt_GetCodepointHMetrics(&face.info, static_cast<int>(cp), &adv_raw, &lsb_raw);
                int adv_px = static_cast<int>(std::lround(adv_raw * scale));
                if (adv_px <= 0) {
                    adv_px = std::max(1, (cp < 0x80u) ? (target_px / 2) : target_px);
                }

                CachedGlyph cg{};
                cg.adv_x = adv_px;
                cg.is_bitmap = false;
                cg.valid = true;

                int w = 0, h = 0, xoff = 0, yoff = 0;
                unsigned char* raw_bmp = stbtt_GetCodepointBitmap(&face.info, scale, scale, static_cast<int>(cp), &w, &h, &xoff, &yoff);
                if (raw_bmp && w > 0 && h > 0 && w < 256 && h < 256) {
                    cg.width = w;
                    cg.rows = h;
                    cg.xoff = xoff;
                    cg.yoff = yoff;
                    cg.bmp.resize(static_cast<size_t>(w * h));
                    if (!prefer_hd_face && target_px <= 11) {
                        for (int k = 0; k < w * h; ++k) {
                            int v = static_cast<int>(raw_bmp[k]) * 3 / 2;
                            cg.bmp[k] = static_cast<uint8_t>(std::min(255, v));
                        }
                    } else {
                        std::memcpy(cg.bmp.data(), raw_bmp, static_cast<size_t>(w * h));
                    }
                }
                if (raw_bmp) stbtt_FreeBitmap(raw_bmp, nullptr);

                auto [ins_it, _] = sized_cache.emplace(key, std::move(cg));
                return &ins_it->second;
            }
            return nullptr;
        };

        if (prefer_hd_face) {
            if (const auto* g = try_list(hd_faces, active_hd_idx, pixel_faces.empty())) return g;
            if (const auto* g = try_list(pixel_faces, active_pixel_idx, true)) return g;
        } else {
            if (const auto* g = try_list(pixel_faces, active_pixel_idx, hd_faces.empty())) return g;
            if (const auto* g = try_list(hd_faces, active_hd_idx, true)) return g;
        }

        CachedGlyph empty{};
        sized_cache.emplace(key, std::move(empty));
        return nullptr;
    }
};

static StbFontEngine g_ft;
static loc::LocalizationManager g_loc;

// Convert Shift-JIS (CP932) bytes to UTF-8 string
std::string cp932_to_utf8(const uint8_t* data, size_t len) {
    return cp932::decode_to_utf8(data, len);
}

// Convert UTF-8 string back to CP932 bytes
std::vector<uint8_t> utf8_to_cp932(const std::string& utf8) {
    return cp932::encode_from_utf8(utf8);
}

// Decode UTF-8 into Unicode codepoints (UTF-32) for accurate Java char indexing
std::vector<uint32_t> utf8_to_codepoints(const std::string& s) {
    std::vector<uint32_t> cps;
    size_t i = 0;
    while (i < s.size()) {
        uint8_t c = static_cast<uint8_t>(s[i]);
        if (c < 0x80) {
            cps.push_back(c);
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            uint32_t cp = ((c & 0x1F) << 6) | (static_cast<uint8_t>(s[i + 1]) & 0x3F);
            cps.push_back(cp);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            uint32_t cp = ((c & 0x0F) << 12) |
                          ((static_cast<uint8_t>(s[i + 1]) & 0x3F) << 6) |
                          (static_cast<uint8_t>(s[i + 2]) & 0x3F);
            cps.push_back(cp);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            uint32_t cp = ((c & 0x07) << 18) |
                          ((static_cast<uint8_t>(s[i + 1]) & 0x3F) << 12) |
                          ((static_cast<uint8_t>(s[i + 2]) & 0x3F) << 6) |
                          (static_cast<uint8_t>(s[i + 3]) & 0x3F);
            cps.push_back(cp);
            i += 4;
        } else {
            cps.push_back(c);
            i += 1;
        }
    }
    return cps;
}

std::string codepoints_to_utf8(const std::vector<uint32_t>& cps, size_t start, size_t end) {
    std::string out;
    for (size_t i = start; i < end && i < cps.size(); ++i) {
        uint32_t cp = cps[i];
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// ============================================================================
// Self-contained ZIP / JarInflater extractor using zlib
// ============================================================================
inline uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool extract_zip_entry(const uint8_t* zip_data, size_t zip_size, const std::string& target_name, std::vector<uint8_t>& out) {
    std::string clean_target = target_name;
    while (!clean_target.empty() && clean_target[0] == '/') {
        clean_target.erase(0, 1);
    }

    size_t pos = 0;
    while (pos + 30 <= zip_size) {
        if ( zip_data[pos] != 'P' || zip_data[pos + 1] != 'K') {
            break;
        }
        uint8_t sig2 = zip_data[pos + 2];
        uint8_t sig3 = zip_data[pos + 3];
        if (sig2 != 3 || sig3 != 4) {
            break; // Reached central directory
        }
        uint16_t flags = read_le16(zip_data + pos + 6);
        uint16_t method = read_le16(zip_data + pos + 8);
        uint32_t comp_size = read_le32(zip_data + pos + 18);
        uint32_t uncomp_size = read_le32(zip_data + pos + 22);
        uint16_t name_len = read_le16(zip_data + pos + 26);
        uint16_t extra_len = read_le16(zip_data + pos + 28);

        std::string entry_name(reinterpret_cast<const char*>(zip_data + pos + 30), name_len);
        size_t data_start = pos + 30 + name_len + extra_len;

        // If bit 3 of general purpose flag is set and sizes are 0 in local header, scan central directory
        if ((flags & 0x0008) && comp_size == 0) {
            // Find central directory entry for this file
            for (size_t cpos = data_start; cpos + 46 <= zip_size; ++cpos) {
                if (zip_data[cpos] == 'P' && zip_data[cpos + 1] == 'K' && zip_data[cpos + 2] == 1 && zip_data[cpos + 3] == 2) {
                    uint16_t cname_len = read_le16(zip_data + cpos + 28);
                    uint16_t cextra_len = read_le16(zip_data + cpos + 30);
                    uint16_t ccomment_len = read_le16(zip_data + cpos + 32);
                    if (cpos + 46 + cname_len <= zip_size) {
                        std::string cname(reinterpret_cast<const char*>(zip_data + cpos + 46), cname_len);
                        if (cname == entry_name) {
                            comp_size = read_le32(zip_data + cpos + 20);
                            uncomp_size = read_le32(zip_data + cpos + 24);
                            break;
                        }
                    }
                    cpos += 45 + cname_len + cextra_len + ccomment_len;
                }
            }
        }

        if (entry_name == clean_target && data_start + comp_size <= zip_size) {
            if (method == 0) {
                out.assign(zip_data + data_start, zip_data + data_start + comp_size);
                return true;
            } else if (method == 8) {
                out.resize(uncomp_size > 0 ? uncomp_size : comp_size * 4 + 4096);
                z_stream strm{};
                strm.next_in = const_cast<Bytef*>(zip_data + data_start);
                strm.avail_in = comp_size;
                strm.next_out = out.data();
                strm.avail_out = out.size();
                if (inflateInit2(&strm, -MAX_WBITS) != Z_OK) return false;
                int ret = inflate(&strm, Z_FINISH);
                while (ret == Z_OK || ret == Z_BUF_ERROR) {
                    if (strm.avail_in == 0) break;
                    size_t old_sz = out.size();
                    out.resize(old_sz * 2);
                    strm.next_out = out.data() + strm.total_out;
                    strm.avail_out = out.size() - strm.total_out;
                    ret = inflate(&strm, Z_FINISH);
                }
                out.resize(strm.total_out);
                inflateEnd(&strm);
                return true;
            }
        }

        pos = data_start + comp_size;
        if ((flags & 0x0008) && pos + 16 <= zip_size) {
            if (zip_data[pos] == 'P' && zip_data[pos + 1] == 'K' && zip_data[pos + 2] == 7 && zip_data[pos + 3] == 8) {
                pos += 16;
            }
        }
    }
    return false;
}

// ============================================================================
// Self-contained GIF87a / GIF89a Indexed Decoder (for PalettedImage & Image)
// ============================================================================
bool decode_gif(const uint8_t* data, size_t size, ImageData& img_out, PaletteData& pal_out) {
    if (size < 13 || std::memcmp(data, "GIF8", 4) != 0) {
        return false;
    }
    int width = data[6] | (data[7] << 8);
    int height = data[8] | (data[9] << 8);
    uint8_t packed = data[10];
    bool has_gct = (packed & 0x80) != 0;
    int gct_size = 1 << ((packed & 0x07) + 1);

    size_t pos = 13;
    if (has_gct && pos + gct_size * 3 <= size) {
        pal_out.count = gct_size;
        for (int i = 0; i < gct_size; ++i) {
            uint8_t r = data[pos + i * 3 + 0];
            uint8_t g = data[pos + i * 3 + 1];
            uint8_t b = data[pos + i * 3 + 2];
            pal_out.entries[i] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
                                 (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        }
        pos += gct_size * 3;
    }

    int transparent_idx = -1;
    img_out.width = width;
    img_out.height = height;
    img_out.is_paletted = true;
    img_out.source_gif_hash = loc::fnv1a_64(data, size);
    img_out.zh_indices.clear();
    img_out.zh_indices_gen = 0;
    img_out.indices.assign(width * height, 0);

    while (pos < size) {
        uint8_t intro = data[pos++];
        if (intro == 0x3B) {
            break; // Trailer
        } else if (intro == 0x21) {
            // Extension
            if (pos >= size) break;
            uint8_t label = data[pos++];
            if (label == 0xF9 && pos + 6 <= size) {
                // Graphic Control Extension
                uint8_t block_sz = data[pos++];
                if (block_sz >= 4) {
                    uint8_t gce_flags = data[pos];
                    if (gce_flags & 0x01) {
                        transparent_idx = data[pos + 3];
                    }
                }
                pos += block_sz;
                while (pos < size && data[pos] != 0) {
                    pos += 1 + data[pos];
                }
                if (pos < size) pos++; // Skip block terminator
            } else {
                while (pos < size && data[pos] != 0) {
                    pos += 1 + data[pos];
                }
                if (pos < size) pos++;
            }
        } else if (intro == 0x2C) {
            // Image Descriptor
            if (pos + 9 > size) break;
            int left = data[pos] | (data[pos + 1] << 8);
            int top = data[pos + 2] | (data[pos + 3] << 8);
            int iw = data[pos + 4] | (data[pos + 5] << 8);
            int ih = data[pos + 6] | (data[pos + 7] << 8);
            uint8_t ipacked = data[pos + 8];
            bool has_lct = (ipacked & 0x80) != 0;
            bool interlaced = (ipacked & 0x40) != 0;
            int lct_size = 1 << ((ipacked & 0x07) + 1);
            pos += 9;

            if (has_lct && pos + lct_size * 3 <= size) {
                pal_out.count = lct_size;
                for (int i = 0; i < lct_size; ++i) {
                    uint8_t r = data[pos + i * 3 + 0];
                    uint8_t g = data[pos + i * 3 + 1];
                    uint8_t b = data[pos + i * 3 + 2];
                    pal_out.entries[i] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
                                         (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
                }
                pos += lct_size * 3;
            }

            if (pos >= size) break;
            int lzw_min_code_size = data[pos++];
            if (lzw_min_code_size < 2 || lzw_min_code_size > 8) break;

            // Gather sub-blocks
            std::vector<uint8_t> lzw_bytes;
            while (pos < size) {
                uint8_t bsize = data[pos++];
                if (bsize == 0) break;
                if (pos + bsize > size) break;
                lzw_bytes.insert(lzw_bytes.end(), data + pos, data + pos + bsize);
                pos += bsize;
            }

            // LZW decode
            const int clear_code = 1 << lzw_min_code_size;
            const int end_code = clear_code + 1;
            int code_size = lzw_min_code_size + 1;
            int next_code = end_code + 1;

            std::vector<int> prefix(4096, -1);
            std::vector<uint8_t> suffix(4096, 0);
            std::vector<uint8_t> first_byte(4096, 0);
            for (int c = 0; c < clear_code; ++c) {
                suffix[c] = static_cast<uint8_t>(c);
                first_byte[c] = static_cast<uint8_t>(c);
            }

            size_t bit_pos = 0;
            size_t total_bits = lzw_bytes.size() * 8;
            auto read_code = [&]() -> int {
                if (bit_pos + code_size > total_bits) return -1;
                int code = 0;
                for (int b = 0; b < code_size; ++b) {
                    size_t bp = bit_pos + b;
                    if (lzw_bytes[bp >> 3] & (1 << (bp & 7))) {
                        code |= (1 << b);
                    }
                }
                bit_pos += code_size;
                return code;
            };

            std::vector<uint8_t> decoded;
            decoded.reserve(iw * ih);
            std::vector<uint8_t> stack_buf;
            int old_code = -1;

            while (decoded.size() < static_cast<size_t>(iw * ih)) {
                int code = read_code();
                if (code < 0 || code == end_code) break;
                if (code == clear_code) {
                    code_size = lzw_min_code_size + 1;
                    next_code = end_code + 1;
                    old_code = -1;
                    continue;
                }

                int in_code = code;
                stack_buf.clear();
                if (code >= next_code) {
                    if (old_code < 0) break;
                    stack_buf.push_back(first_byte[old_code]);
                    code = old_code;
                }
                while (code >= clear_code) {
                    stack_buf.push_back(suffix[code]);
                    code = prefix[code];
                }
                stack_buf.push_back(suffix[code]);
                uint8_t first_ch = stack_buf.back();

                for (auto it = stack_buf.rbegin(); it != stack_buf.rend(); ++it) {
                    if (decoded.size() < static_cast<size_t>(iw * ih)) {
                        decoded.push_back(*it);
                    }
                }

                if (old_code >= 0 && next_code < 4096) {
                    prefix[next_code] = old_code;
                    suffix[next_code] = first_ch;
                    first_byte[next_code] = first_byte[old_code];
                    next_code++;
                    if (next_code == (1 << code_size) && code_size < 12) {
                        code_size++;
                    }
                }
                old_code = in_code;
            }

            // Copy decoded pixels into img_out.indices
            auto map_row = [&](int r) -> int {
                if (!interlaced) return r;
                const int pass_start[4] = {0, 4, 2, 1};
                const int pass_step[4] = {8, 8, 4, 2};
                int row_idx = r;
                for (int p = 0; p < 4; ++p) {
                    int count_in_pass = (ih - pass_start[p] + pass_step[p] - 1) / pass_step[p];
                    if (ih <= pass_start[p]) count_in_pass = 0;
                    if (row_idx < count_in_pass) {
                        return pass_start[p] + row_idx * pass_step[p];
                    }
                    row_idx -= count_in_pass;
                }
                return r;
            };

            for (int y = 0; y < ih; ++y) {
                int dy = top + map_row(y);
                if (dy < 0 || dy >= height) continue;
                for (int x = 0; x < iw; ++x) {
                    int dx = left + x;
                    if (dx < 0 || dx >= width) continue;
                    size_t src_i = static_cast<size_t>(y * iw + x);
                    if (src_i < decoded.size()) {
                        img_out.indices[dy * width + dx] = decoded[src_i];
                    }
                }
            }
            break;
        } else {
            break;
        }
    }

    img_out.transparent_index = transparent_idx;
    return true;
}

// ============================================================================
// Dual-Backend MLD Audio Engine: GM Wavetable (TinySoundFont SF2) + Yamaha MA-5 FM
// ============================================================================
inline bool has_sf2_extension(const std::filesystem::path& p) {
    std::string ext = to_lower_ascii(p.extension().string());
    return ext == ".sf2";
}

inline std::string friendly_sf2_display_name(const std::string& path_or_name) {
    std::filesystem::path p(path_or_name);
    std::string fn = to_lower_ascii(p.filename().string());
    if (fn.find("generaluser") != std::string::npos) return "GeneralUser GS";
    if (fn.find("timgm6mb") != std::string::npos || fn.find("timgm") != std::string::npos) return "TimGM 6MB";
    if (fn.find("fluidr3") != std::string::npos) return "FluidR3 GM";
    if (fn.find("sc-55") != std::string::npos || fn.find("sc55") != std::string::npos ||
        fn.find("scc1") != std::string::npos) return "Roland SC-55";
    if (fn.find("yxg50") != std::string::npos || fn.find("syxg50") != std::string::npos) return "Yamaha XG";
    if (fn.find("ma-5") != std::string::npos || fn.find("ma5") != std::string::npos ||
        fn.find("ymu765") != std::string::npos) return "Yamaha MA-5";
    if (fn.find("faith") != std::string::npos || fn.find("doja") != std::string::npos) return "DoJa Faith";
    if (fn.find("8mbgmsfx") != std::string::npos) return "8MB GM SFX";
    if (fn.find("microgm") != std::string::npos) return "MicroGM";

    std::string stem = p.stem().string();
    if (stem.empty()) stem = p.filename().string();
    if (stem.size() > 14) stem = stem.substr(0, 12) + "..";
    return stem.empty() ? "SoundFont" : stem;
}

struct MldSound {
    std::vector<uint8_t> raw_mld;
    std::vector<int16_t> pcm; // Interleaved Stereo L/R (2 * total_frames)
    size_t total_frames = 0;
    size_t loop_start_frame = 0;
    size_t loop_end_frame = 0;
    bool has_loop = false;
    bool synthesized = false;
    bool synth_queued = false;
    uint32_t synth_gen = 0;
    int32_t duration_ms = 250;
};

struct MldAudioEngine {
    static constexpr int SAMPLE_RATE = 44100;
    static constexpr int NUM_PORTS = 4;

    struct SoundFontEntry {
        std::string path;
        std::string file_name;
        std::string display_name;
    };

    struct PortState {
        int sound_id = -1;
        size_t frame_pos = 0;
        int volume = 100;
        bool playing = false;
        bool waiting_synth = false;
        bool loop = false;
        Ref active_presenter = 0;
        int64_t queued_time_ms = 0;
        int64_t start_time_ms = 0;
        int32_t duration_ms = 0;
    };

    SDL_AudioDeviceID dev_id = 0;
    std::mutex mtx;
    std::mutex sf2_mtx;
    std::vector<std::shared_ptr<MldSound>> sounds;
    std::unordered_map<uint64_t, int> mld_cache;
    PortState ports[NUM_PORTS];
    int master_volume = 100;
    bool muted = false;

    // SoundFont Wavetable + FM Retro dual-backend state
    std::vector<SoundFontEntry> sf2_list;
    int active_sf2_idx = -1;     // 0..sf2_list.size()-1 = SF2 Wavetable; -1 = Yamaha MA-5 FM
    bool sf2_initialized = false;
    std::string cli_sf2_path;
    int cli_synth_mode = -1;     // -1 = unset, 0 = FM, 1 = SF2
    tsf* loaded_sf2 = nullptr;
    int loaded_sf2_idx = -2;
    uint32_t current_synth_gen = 1;

    // Background MLD synthesis worker so first-time BGM/SE rendering never stalls the main game thread
    std::mutex synth_mtx;
    std::condition_variable synth_cv;
    std::thread synth_thread;
    bool synth_stop = false;
    std::deque<std::pair<int, uint32_t>> synth_hi_q;
    std::deque<std::pair<int, uint32_t>> synth_lo_q;

    void init_soundfonts(const std::string& base_dir, const std::string& extra_asset_dir = "") {
        std::lock_guard<std::mutex> lk(sf2_mtx);
        if (sf2_initialized) return;
        sf2_initialized = true;
        sf2_list.clear();
        active_sf2_idx = -1;

        std::vector<std::string> seen_names;
        auto try_register_sf2 = [&](const std::string& raw_path) {
            if (raw_path.empty()) return;
            std::error_code ec;
            std::filesystem::path p(raw_path);
            if (!std::filesystem::is_regular_file(p, ec)) return;
            if (!has_sf2_extension(p)) return;
            std::string fname = p.filename().string();
            std::string key = to_lower_ascii(fname);
            for (const auto& s : seen_names) {
                if (s == key) return;
            }
            seen_names.push_back(key);
            sf2_list.push_back({p.string(), fname, friendly_sf2_display_name(fname)});
        };

        // 1. Explicit CLI --soundfont override gets index 0 priority
        if (!cli_sf2_path.empty()) {
            try_register_sf2(resolve_runtime_path(cli_sf2_path, base_dir));
        }

        // 2. Scan soundfonts/ and assets/soundfonts/ directories
        std::vector<std::string> sf2_dirs;
        if (!extra_asset_dir.empty()) {
            sf2_dirs.push_back((std::filesystem::path(extra_asset_dir) / "soundfonts").string());
            sf2_dirs.push_back((std::filesystem::path(extra_asset_dir) / "assets" / "soundfonts").string());
        }
        if (!base_dir.empty()) {
            sf2_dirs.push_back((std::filesystem::path(base_dir) / "soundfonts").string());
            sf2_dirs.push_back((std::filesystem::path(base_dir) / "assets" / "soundfonts").string());
        }
        sf2_dirs.push_back("soundfonts");
        sf2_dirs.push_back("assets/soundfonts");
#if defined(__linux__) && !defined(__ANDROID__)
        sf2_dirs.push_back("/usr/share/sounds/sf2");
        sf2_dirs.push_back("/usr/share/soundfonts");
#endif

        // Prioritize GeneralUser-GS / TimGM / SC-55 if present in local asset dirs
        const char* priority_names[] = {
            "GeneralUser-GS.sf2", "GeneralUser_GS.sf2", "default.sf2", "gm.sf2",
            "TimGM6mb.sf2", "FluidR3_GM.sf2"
        };
        for (const std::string& dir : sf2_dirs) {
            for (const char* name : priority_names) {
                try_register_sf2((std::filesystem::path(dir) / name).string());
            }
        }
        for (const std::string& dir : sf2_dirs) {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec)) continue;
            std::vector<std::string> found;
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                if (ec) break;
                if (entry.is_regular_file(ec) && has_sf2_extension(entry.path())) {
                    found.push_back(entry.path().string());
                }
            }
            std::sort(found.begin(), found.end());
            for (const std::string& f : found) {
                try_register_sf2(f);
            }
        }

        // Default to first discovered SoundFont (GM wavetable), or FM fallback if none exist
        if (!sf2_list.empty()) {
            active_sf2_idx = 0;
        }
        if (cli_synth_mode == 0) {
            active_sf2_idx = -1;
        } else if (cli_synth_mode == 1 && !sf2_list.empty()) {
            active_sf2_idx = 0;
        }
    }

    int total_synth_choices() const {
        // sf2_list.size() SoundFonts + 1 built-in Yamaha MA-5 FM retro synth
        return static_cast<int>(sf2_list.size()) + 1;
    }

    int current_synth_choice_pos() const {
        if (active_sf2_idx >= 0 && active_sf2_idx < static_cast<int>(sf2_list.size())) {
            return active_sf2_idx;
        }
        return static_cast<int>(sf2_list.size()); // Last choice = Yamaha MA-5 FM
    }

    bool is_sf2_mode() const {
        return active_sf2_idx >= 0 && active_sf2_idx < static_cast<int>(sf2_list.size());
    }

    std::string current_sf2_filename() const {
        if (active_sf2_idx >= 0 && active_sf2_idx < static_cast<int>(sf2_list.size())) {
            return sf2_list[static_cast<size_t>(active_sf2_idx)].file_name;
        }
        return "";
    }

    std::string current_synth_display_name() const {
        if (active_sf2_idx >= 0 && active_sf2_idx < static_cast<int>(sf2_list.size())) {
            return sf2_list[static_cast<size_t>(active_sf2_idx)].display_name;
        }
        return "Yamaha MA-5 FM";
    }

    void select_synth_from_config(bool want_sf2, const std::string& sf2_name) {
        std::lock_guard<std::mutex> lk(sf2_mtx);
        if (!want_sf2 || sf2_list.empty()) {
            active_sf2_idx = -1;
            return;
        }
        if (!sf2_name.empty()) {
            std::string target = to_lower_ascii(std::filesystem::path(sf2_name).filename().string());
            for (size_t i = 0; i < sf2_list.size(); ++i) {
                if (to_lower_ascii(sf2_list[i].file_name) == target) {
                    active_sf2_idx = static_cast<int>(i);
                    return;
                }
            }
        }
        active_sf2_idx = 0;
    }

    void apply_cli_synth_override() {
        std::lock_guard<std::mutex> lk(sf2_mtx);
        if (!cli_sf2_path.empty() && !sf2_list.empty()) {
            active_sf2_idx = 0;
        }
        if (cli_synth_mode == 0) {
            active_sf2_idx = -1;
        } else if (cli_synth_mode == 1 && !sf2_list.empty()) {
            if (active_sf2_idx < 0) active_sf2_idx = 0;
        }
    }

    tsf* acquire_sf2_copy() {
        std::lock_guard<std::mutex> lk(sf2_mtx);
        if (active_sf2_idx < 0 || active_sf2_idx >= static_cast<int>(sf2_list.size())) {
            return nullptr;
        }
        if (loaded_sf2 == nullptr || loaded_sf2_idx != active_sf2_idx) {
            if (loaded_sf2 != nullptr) {
                tsf_close(loaded_sf2);
                loaded_sf2 = nullptr;
                loaded_sf2_idx = -2;
            }
            const auto& entry = sf2_list[static_cast<size_t>(active_sf2_idx)];
            loaded_sf2 = tsf_load_filename(entry.path.c_str());
            if (loaded_sf2 != nullptr) {
                loaded_sf2_idx = active_sf2_idx;
            } else {
                std::cerr << "Warning: failed to load SoundFont " << entry.path << "; falling back to Yamaha FM.\n";
                return nullptr;
            }
        }
        return tsf_copy(loaded_sf2);
    }

    void release_sf2_copy(tsf* copy) {
        if (!copy) return;
        std::lock_guard<std::mutex> lk(sf2_mtx);
        tsf_close(copy);
    }

    void ensure_synth_worker_locked() {
        if (synth_thread.joinable()) return;
        synth_stop = false;
        synth_thread = std::thread([this]() {
            tsf* worker_sf2 = nullptr;
            int worker_sf2_idx = -2;
            auto sync_worker_sf2 = [&]() {
                int want_idx = -1;
                std::string want_path;
                {
                    std::lock_guard<std::mutex> lk(sf2_mtx);
                    want_idx = (active_sf2_idx >= 0 && active_sf2_idx < static_cast<int>(sf2_list.size()))
                        ? active_sf2_idx : -1;
                    if (want_idx >= 0) {
                        want_path = sf2_list[static_cast<size_t>(want_idx)].path;
                    }
                }
                if (want_idx == worker_sf2_idx) return;
                if (worker_sf2 != nullptr) {
                    tsf_close(worker_sf2);
                    worker_sf2 = nullptr;
                }
                worker_sf2_idx = want_idx;
                if (want_idx >= 0 && !want_path.empty()) {
                    worker_sf2 = tsf_load_filename(want_path.c_str());
                    if (!worker_sf2) {
                        std::cerr << "Warning: failed to load SoundFont " << want_path << "; falling back to Yamaha FM.\n";
                    }
                }
            };

            for (;;) {
                std::pair<int, uint32_t> job{-1, 0};
                {
                    std::unique_lock<std::mutex> lk(synth_mtx);
                    synth_cv.wait(lk, [this]() {
                        return synth_stop || !synth_hi_q.empty() || !synth_lo_q.empty();
                    });
                    if (synth_stop) break;
                    if (!synth_hi_q.empty()) {
                        job = synth_hi_q.front();
                        synth_hi_q.pop_front();
                    } else {
                        job = synth_lo_q.front();
                        synth_lo_q.pop_front();
                    }
                }

                int sid = job.first;
                uint32_t target_gen = job.second;
                std::shared_ptr<MldSound> snd_ptr;
                {
                    std::lock_guard<std::mutex> lk(mtx);
                    if (current_synth_gen != target_gen) continue;
                    if (sid < 0 || static_cast<size_t>(sid) >= sounds.size()) continue;
                    snd_ptr = sounds[static_cast<size_t>(sid)];
                    if (!snd_ptr || snd_ptr->raw_mld.empty()) continue;
                    if (snd_ptr->synthesized && snd_ptr->synth_gen == target_gen) {
                        snd_ptr->synth_queued = false;
                        continue;
                    }
                }

                sync_worker_sf2();
                MldSound tmp;
                tmp.raw_mld = snd_ptr->raw_mld;
                synthesize_mld_impl(tmp, true, worker_sf2);

                {
                    std::lock_guard<std::mutex> lk(mtx);
                    snd_ptr->synth_queued = false;
                    if (current_synth_gen == target_gen) {
                        snd_ptr->pcm = std::move(tmp.pcm);
                        snd_ptr->total_frames = tmp.total_frames;
                        snd_ptr->loop_start_frame = tmp.loop_start_frame;
                        snd_ptr->loop_end_frame = tmp.loop_end_frame;
                        snd_ptr->has_loop = tmp.has_loop;
                        snd_ptr->duration_ms = tmp.duration_ms;
                        snd_ptr->synth_gen = target_gen;
                        snd_ptr->synthesized = true;
                        for (int p = 0; p < NUM_PORTS; ++p) {
                            if (ports[p].playing && ports[p].sound_id == sid) {
                                if (snd_ptr->total_frames == 0) {
                                    ports[p].playing = false;
                                    ports[p].waiting_synth = false;
                                } else {
                                    if (ports[p].waiting_synth) {
                                        ports[p].waiting_synth = false;
                                        ports[p].frame_pos = 0;
                                        ports[p].start_time_ms = 0; // Armed: start duration clock once PCM begins
                                        ports[p].duration_ms = snd_ptr->duration_ms;
                                    } else if (ports[p].frame_pos >= snd_ptr->total_frames) {
                                        ports[p].frame_pos = snd_ptr->has_loop ? snd_ptr->loop_start_frame : 0;
                                    }
                                }
                            }
                        }
                    }
                }
            }

            if (worker_sf2 != nullptr) {
                tsf_close(worker_sf2);
                worker_sf2 = nullptr;
            }
        });
    }

    void stop_synth_worker() {
        std::thread to_join;
        {
            std::lock_guard<std::mutex> lk(synth_mtx);
            synth_stop = true;
            synth_hi_q.clear();
            synth_lo_q.clear();
            synth_cv.notify_all();
            if (synth_thread.joinable()) {
                to_join = std::move(synth_thread);
            }
        }
        if (to_join.joinable()) {
            to_join.join();
        }
    }

    void enqueue_synth(int sound_id, uint32_t gen, bool high_priority, bool front_urgent = false) {
        if (dev_id == 0 || sound_id < 0) return;
        std::lock_guard<std::mutex> lk(synth_mtx);
        if (synth_stop) return;
        ensure_synth_worker_locked();
        if (high_priority) {
            if (front_urgent) {
                synth_hi_q.emplace_front(sound_id, gen);
            } else {
                synth_hi_q.emplace_back(sound_id, gen);
            }
        } else {
            synth_lo_q.emplace_back(sound_id, gen);
        }
        synth_cv.notify_one();
    }

    void invalidate_and_hot_resynth() {
        uint32_t new_gen = 0;
        std::vector<int> active_sound_ids;
        {
            std::lock_guard<std::mutex> lk(mtx);
            new_gen = ++current_synth_gen;
            for (int p = 0; p < NUM_PORTS; ++p) {
                if (ports[p].playing && ports[p].sound_id >= 0 &&
                    static_cast<size_t>(ports[p].sound_id) < sounds.size()) {
                    int sid = ports[p].sound_id;
                    if (std::find(active_sound_ids.begin(), active_sound_ids.end(), sid) == active_sound_ids.end()) {
                        active_sound_ids.push_back(sid);
                    }
                }
            }
            // Free cached PCM for inactive sounds; keep active ports playing seamlessly until swapped
            for (size_t i = 0; i < sounds.size(); ++i) {
                if (!sounds[i] || sounds[i]->raw_mld.empty()) continue;
                bool is_active = std::find(active_sound_ids.begin(), active_sound_ids.end(), static_cast<int>(i)) != active_sound_ids.end();
                sounds[i]->synth_queued = false;
                if (!is_active) {
                    sounds[i]->synthesized = false;
                    sounds[i]->pcm.clear();
                    sounds[i]->pcm.shrink_to_fit();
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(synth_mtx);
            synth_hi_q.clear();
            synth_lo_q.clear();
        }
        if (dev_id == 0 || active_sound_ids.empty()) return;

        for (int sid : active_sound_ids) {
            enqueue_synth(sid, new_gen, true);
        }
    }

    void cycle_synth(int dir) {
        int total = total_synth_choices();
        if (total <= 1) return;
        {
            std::lock_guard<std::mutex> lk(sf2_mtx);
            int cur = current_synth_choice_pos();
            int next = (cur + dir + total) % total;
            active_sf2_idx = (next < static_cast<int>(sf2_list.size())) ? next : -1;
        }
        invalidate_and_hot_resynth();
    }

    void init_sdl_audio() {
        if (dev_id != 0) return;
        {
            std::lock_guard<std::mutex> lk(synth_mtx);
            synth_stop = false;
        }
        SDL_AudioSpec want{}, have{};
        want.freq = SAMPLE_RATE;
        want.format = AUDIO_S16SYS;
        want.channels = 2; // Hardware Stereo for MFi5 Panpot & Room DSP
        want.samples = 1024;
        want.callback = &MldAudioEngine::sdl_audio_callback;
        want.userdata = this;
        dev_id = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (dev_id != 0) {
            SDL_PauseAudioDevice(dev_id, 0);
        } else {
            std::cerr << "SDL_OpenAudioDevice warning: " << SDL_GetError() << "\n";
        }
    }

    ~MldAudioEngine() {
        shutdown_sdl_audio();
        std::lock_guard<std::mutex> lk(sf2_mtx);
        if (loaded_sf2 != nullptr) {
            tsf_close(loaded_sf2);
            loaded_sf2 = nullptr;
            loaded_sf2_idx = -2;
        }
    }

    void shutdown_sdl_audio() {
        if (dev_id != 0) {
            SDL_PauseAudioDevice(dev_id, 1);
            SDL_CloseAudioDevice(dev_id);
            dev_id = 0;
        }
        stop_synth_worker();
        std::lock_guard<std::mutex> lk(mtx);
        for (int i = 0; i < NUM_PORTS; ++i) {
            ports[i] = PortState{};
        }
        sounds.clear();
        mld_cache.clear();
    }

    static void SDLCALL sdl_audio_callback(void* userdata, Uint8* stream, int len) {
        auto* self = static_cast<MldAudioEngine*>(userdata);
        int16_t* out = reinterpret_cast<int16_t*>(stream);
        int num_frames = len / static_cast<int>(2 * sizeof(int16_t));
        std::lock_guard<std::mutex> lk(self->mtx);

        int eff_vol = self->muted ? 0 : self->master_volume;
        for (int f = 0; f < num_frames; ++f) {
            int32_t mix_l = 0;
            int32_t mix_r = 0;
            for (int p = 0; p < NUM_PORTS; ++p) {
                PortState& ps = self->ports[p];
                if (!ps.playing || ps.sound_id < 0 || static_cast<size_t>(ps.sound_id) >= self->sounds.size()) {
                    continue;
                }
                const MldSound& snd = *self->sounds[ps.sound_id];
                if (!snd.synthesized) {
                    // Still rendering in background worker; keep port armed until PCM arrives.
                    continue;
                }
                if (snd.total_frames == 0 || snd.pcm.size() < snd.total_frames * 2) {
                    ps.playing = false;
                    continue;
                }
                if (ps.loop && snd.has_loop && ps.frame_pos >= snd.loop_end_frame) {
                    ps.frame_pos = snd.loop_start_frame;
                } else if (ps.frame_pos >= snd.total_frames) {
                    if (ps.loop) {
                        ps.frame_pos = snd.has_loop ? snd.loop_start_frame : 0;
                    } else {
                        ps.playing = false;
                        continue;
                    }
                }
                size_t idx = ps.frame_pos * 2;
                ps.frame_pos++;
                mix_l += (static_cast<int32_t>(snd.pcm[idx]) * ps.volume) / 100;
                mix_r += (static_cast<int32_t>(snd.pcm[idx + 1]) * ps.volume) / 100;
            }
            mix_l = (mix_l * eff_vol) / 100;
            mix_r = (mix_r * eff_vol) / 100;
            out[f * 2]     = static_cast<int16_t>(std::clamp(mix_l, -32768, 32767));
            out[f * 2 + 1] = static_cast<int16_t>(std::clamp(mix_r, -32768, 32767));
        }
    }

    static uint16_t read_be16(const uint8_t* p) {
        return static_cast<uint16_t>((p[0] << 8) | p[1]);
    }

    static uint32_t read_be32(const uint8_t* p) {
        return (static_cast<uint32_t>(p[0]) << 24) |
               (static_cast<uint32_t>(p[1]) << 16) |
               (static_cast<uint32_t>(p[2]) << 8) |
               static_cast<uint32_t>(p[3]);
    }

    static std::vector<int16_t> decode_g726_4bit(const uint8_t* data, size_t len) {
        // ITU-T G.726 32kbps (4-bit) ADPCM decoder for NTT DoCoMo MFi adat (format 0x81)
        struct Float11 {
            int sign = 0;
            int exp = 0;
            int mant = 32;
        };
        auto clip = [](int v, int lo, int hi) -> int {
            return std::max(lo, std::min(hi, v));
        };
        auto sgn = [](int v) -> int { return v < 0 ? -1 : 1; };
        auto to_float11 = [](int v) -> Float11 {
            Float11 f;
            f.sign = v < 0 ? 1 : 0;
            if (f.sign) v = -v;
            if (v == 0) {
                f.exp = 0;
                f.mant = 32;
            } else {
                int e = 0;
                int tmp = v;
                while (tmp > 1) { tmp >>= 1; ++e; }
                f.exp = e + 1;
                f.mant = (v << 6) >> f.exp;
            }
            return f;
        };
        auto fmul = [](const Float11& l, const Float11& r) -> int {
            int e = l.exp + r.exp;
            int res = ((l.mant * r.mant) + 0x30) >> 4;
            res = (e > 19) ? (res << (e - 19)) : (res >> (19 - e));
            return (l.sign ^ r.sign) ? -res : res;
        };

        static constexpr int kInvQuant[16] = {
            -32768, 4, 135, 213, 273, 323, 373, 425,
            425, 373, 323, 273, 213, 135, 4, -32768
        };
        static constexpr int kAdapt[16] = {
            -12, 18, 41, 64, 112, 198, 355, 1122,
            1122, 355, 198, 112, 64, 41, 18, -12
        };
        static constexpr int kSpeed[16] = {
            0, 0, 0, 1, 1, 1, 3, 7,
            7, 3, 1, 1, 1, 0, 0, 0
        };

        Float11 sr[2] = {};
        Float11 dq[6] = {};
        int a[2] = {0, 0};
        int b[6] = {0, 0, 0, 0, 0, 0};
        int pk[2] = {1, 1};
        int ap = 0, yu = 544, yl = 34816, dms = 0, dml = 0, td = 0, se = 0, sez = 0, y = 544;

        std::vector<int16_t> out;
        out.reserve(len * 2);
        for (size_t i = 0; i < len; ++i) {
            uint8_t byte = data[i];
            for (int nib_idx = 0; nib_idx < 2; ++nib_idx) {
                int code = (nib_idx == 0) ? (byte & 0x0F) : ((byte >> 4) & 0x0F);
                int dql = kInvQuant[code] + (y >> 2);
                int dqv = 0;
                if (dql >= 0) {
                    int ex = (dql >> 7) & 15;
                    int ma = 128 + (dql & 127);
                    dqv = (ma << ex) >> 7;
                }
                int yli = yl >> 15;
                int ylf = (yl >> 10) & 31;
                int thr = (yli > 9) ? (31 << 10) : ((32 + ylf) << yli);
                int tr = (td == 1 && dqv > ((3 * thr) >> 2)) ? 1 : 0;
                int sign = code >> 3;
                if (sign) dqv = -dqv;

                int rec = se + dqv;
                int pk0 = (sez + dqv) != 0 ? sgn(sez + dqv) : 0;
                int dq0 = (dqv != 0) ? sgn(dqv) : 0;
                if (tr) {
                    a[0] = a[1] = 0;
                    for (int k = 0; k < 6; ++k) b[k] = 0;
                } else {
                    int fa1 = clip((-a[0] * pk[0] * pk0) >> 5, -256, 255);
                    a[1] = clip(a[1] + 128 * pk0 * pk[1] + fa1 - (a[1] >> 7), -12288, 12288);
                    a[0] = clip(a[0] + 192 * pk0 * pk[0] - (a[0] >> 8), -(15360 - a[1]), 15360 - a[1]);
                    for (int k = 0; k < 6; ++k) {
                        b[k] += 128 * dq0 * sgn(-dq[k].sign) - (b[k] >> 8);
                    }
                }

                pk[1] = pk[0];
                pk[0] = (pk0 != 0) ? pk0 : 1;
                sr[1] = sr[0];
                sr[0] = to_float11(rec);
                for (int k = 5; k > 0; --k) dq[k] = dq[k - 1];
                dq[0] = to_float11(dqv);
                dq[0].sign = sign;

                td = (a[1] < -11776) ? 1 : 0;
                dms += (kSpeed[code] << 4) + ((-dms) >> 5);
                dml += (kSpeed[code] << 4) + ((-dml) >> 7);
                if (tr) {
                    ap = 256;
                } else {
                    ap += (-ap) >> 4;
                    if (y <= 1535 || td != 0 || std::abs((dms << 2) - dml) >= (dml >> 3)) {
                        ap += 0x20;
                    }
                }
                yu = clip(y + kAdapt[code] + ((-y) >> 5), 544, 5120);
                yl += yu + ((-yl) >> 6);
                int al = (ap >= 256) ? 64 : (ap >> 2);
                int slow = yl >> 6;
                y = slow + ((yu - slow) * al) / 64;

                se = 0;
                for (int k = 0; k < 6; ++k) {
                    se += fmul(to_float11(b[k] >> 2), dq[k]);
                }
                sez = se >> 1;
                for (int k = 0; k < 2; ++k) {
                    se += fmul(to_float11(a[k] >> 2), sr[k]);
                }
                se >>= 1;

                out.push_back(static_cast<int16_t>(clip(rec, -8192, 8191) * 4));
            }
        }
        return out;
    }

    static uint64_t hash_mld_bytes(const uint8_t* data, size_t size) {
        uint64_t h = 14695981039346656037ULL ^ static_cast<uint64_t>(size);
        for (size_t i = 0; i < size; ++i) {
            h ^= static_cast<uint64_t>(data[i]);
            h *= 1099511628211ULL;
        }
        return h;
    }

    int load_mld(const uint8_t* data, size_t size) {
        if (size >= 10 && std::memcmp(data, "melo", 4) == 0) {
            uint64_t h = hash_mld_bytes(data, size);
            int id = -1;
            uint32_t gen = 0;
            bool should_prewarm = false;
            {
                std::lock_guard<std::mutex> lk(mtx);
                auto it = mld_cache.find(h);
                if (it != mld_cache.end()) {
                    return it->second;
                }
                auto snd = std::make_shared<MldSound>();
                snd->raw_mld.assign(data, data + size);
                // Fast 0.01ms metadata scan for duration_ms & has_loop; PCM renders asynchronously.
                synthesize_mld_impl(*snd, false, nullptr);
                id = static_cast<int>(sounds.size());
                gen = current_synth_gen;
                if (dev_id != 0) {
                    snd->synth_queued = true;
                    should_prewarm = true;
                }
                sounds.push_back(std::move(snd));
                mld_cache[h] = id;
            }
            if (should_prewarm) {
                enqueue_synth(id, gen, false);
            }
            return id;
        }
        auto snd = std::make_shared<MldSound>();
        snd->synthesized = true;
        std::lock_guard<std::mutex> lk(mtx);
        int id = static_cast<int>(sounds.size());
        sounds.push_back(std::move(snd));
        return id;
    }

    static void synthesize_mld_impl(MldSound& snd, bool render_pcm, tsf* sf2_inst = nullptr) {
        const uint8_t* data = snd.raw_mld.data();
        const size_t size = snd.raw_mld.size();
        if (size < 10 || std::memcmp(data, "melo", 4) != 0) {
            snd.synthesized = true;
            return;
        }

        const auto& rom = audio::ym_rom();

        uint32_t file_len = read_be32(data + 4);
        uint16_t hdr_len = read_be16(data + 8);
        size_t p = 10 + hdr_len;
        size_t end = std::min(size, static_cast<size_t>(8 + file_len));

        struct AdpcmClip {
            int sample_rate = 8000;
            std::vector<int16_t> samples;
        };
        std::vector<AdpcmClip> adpcm_clips;

        struct TempoChange {
            int32_t tick;
            double sec_per_tick;
        };
        struct TickFloatEv {
            int32_t tick;
            float val;
        };
        struct TickProgEv {
            int32_t tick;
            int prog;
            bool is_drum;
        };
        struct FrameFloatEv {
            size_t frame;
            float val;
        };
        struct FramePanEv {
            size_t frame;
            float pan_l;
            float pan_r;
        };
        struct NoteEv {
            int32_t start_tick;
            int32_t end_tick;
            int ch;
            int midi_note;
            int velocity;
            int prog;
            int ch_vol;
            int init_pan;
            bool is_drum;
        };
        struct AdpcmEv {
            int32_t tick;
            int ch;
            int res_idx;
            int vel;
            int ch_vol;
            int ch_pan;
        };

        std::vector<TempoChange> tempos = {{0, 60.0 / (120.0 * 48.0)}};
        std::vector<TickProgEv>  ch_prog_ticks[16];
        std::vector<TickFloatEv> ch_pitch_ticks[16];
        std::vector<TickFloatEv> ch_mod_ticks[16];
        std::vector<TickFloatEv> ch_vol_ticks[16];
        std::vector<TickFloatEv> ch_pan_ticks[16];
        std::vector<NoteEv> notes;
        std::vector<AdpcmEv> adpcm_evs;

        int32_t loop_start_tick = 0;
        int32_t loop_end_tick = 0;
        bool has_loop = false;
        bool has_dsp_fx = false;
        int master_mld_vol = 110; // MFi5 0xB0 master volume (0..127)
        int32_t max_tick = 0;

        int bank[16] = {0};
        int prog[16] = {0};
        int ch_vol[16];
        int ch_pan[16];
        int bend_range[16];
        int bend_msb[16];
        int bend_lsb[16];
        bool is_drum[16] = {false};
        int adpcm_ch_vol[16];
        int adpcm_ch_pan[16];
        for (int i = 0; i < 16; ++i) {
            ch_vol[i] = 52;
            ch_pan[i] = 32;
            adpcm_ch_vol[i] = 63;
            adpcm_ch_pan[i] = 32;
            bend_range[i] = 2;
            bend_msb[i] = 32;
            bend_lsb[i] = 32; // MFi3 fine pitch bend center is 32 (0x20)
        }
        is_drum[9] = true; // MFi2/MFi5 trac 2 voice 1 (ch 9) is standard percussion

        int trac_idx = 0;
        while (p + 8 <= end) {
            const uint8_t* tag = data + p;
            uint32_t clen = read_be32(data + p + 4);
            p += 8;
            if (p + clen > end) break;

            if (std::memcmp(tag, "adat", 4) == 0 && clen > 13) {
                uint16_t ahdr = read_be16(data + p);
                size_t aoff = std::min<size_t>(clen, 2 + ahdr);
                AdpcmClip clip;
                if (ahdr >= 11 && data[p + 2] == 0x81) {
                    size_t sp_pos = p + 4;
                    size_t sp_end = p + aoff;
                    while (sp_pos + 6 <= sp_end) {
                        uint16_t slen = read_be16(data + sp_pos + 4);
                        if (sp_pos + 6 + slen > sp_end) break;
                        if (std::memcmp(data + sp_pos, "adpm", 4) == 0 && slen >= 3) {
                            int sr_khz = data[sp_pos + 6];
                            if (sr_khz > 0) clip.sample_rate = sr_khz * 1000;
                        }
                        sp_pos += 6 + slen;
                    }
                }
                clip.samples = decode_g726_4bit(data + p + aoff, clen - aoff);
                adpcm_clips.push_back(std::move(clip));
            } else if (std::memcmp(tag, "trac", 4) == 0 && trac_idx < 4) {
                size_t tp = p;
                size_t tend = p + clen;
                int32_t ticks = 0;
                while (tp + 4 <= tend) {
                    uint8_t dt = data[tp];
                    uint8_t st = data[tp + 1];
                    ticks += dt;
                    if (st == 0xFF) {
                        uint8_t cmd = data[tp + 2];
                        if (cmd >= 0xF0) {
                            if (tp + 5 > tend) break;
                            uint16_t slen = read_be16(data + tp + 3);
                            if (tp + 5 + slen <= tend && slen >= 3 &&
                                ((data[tp + 5] == 0x01 && data[tp + 6] == 0x40) || data[tp + 5] == 0x71)) {
                                has_dsp_fx = true; // Yamaha MA-5 / MFi3 DSP reverb/chorus SysEx
                            }
                            tp += 5 + slen;
                        } else {
                            uint8_t arg = data[tp + 3];
                            if (cmd == 0xDC) {
                                ticks += static_cast<int32_t>(arg) * 256;
                            } else if (cmd == 0xB0) {
                                master_mld_vol = std::clamp<int>(arg & 0x7F, 24, 127);
                            } else if (cmd >= 0xC0 && cmd <= 0xCF) {
                                int tb = cmd & 0x07;
                                int tpqn = 24 << std::max(0, tb - 2);
                                int bpm = std::max<int>(1, arg);
                                tempos.push_back({ticks, 60.0 / (static_cast<double>(bpm) * tpqn)});
                            } else if (cmd == 0xDD) {
                                if (arg == 0) {
                                    loop_start_tick = ticks;
                                } else if (arg == 1) {
                                    loop_end_tick = ticks;
                                    has_loop = true;
                                }
                            } else if (cmd == 0xBA) {
                                int d_ch = (arg >> 3) & 0x0F;
                                is_drum[d_ch] = (arg & 7) == 1;
                                ch_prog_ticks[d_ch].push_back({ticks, prog[d_ch], is_drum[d_ch]});
                            } else if (cmd == 0xE1) {
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                int bval = arg & 0x3F;
                                if (bval == 52) {
                                    is_drum[ch] = true;
                                    bank[ch] = 0;
                                } else {
                                    bank[ch] = (bval & 1) << 6;
                                }
                            } else if (cmd == 0xE0) {
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                prog[ch] = bank[ch] | (arg & 0x3F);
                                ch_prog_ticks[ch].push_back({ticks, prog[ch], is_drum[ch]});
                            } else if (cmd == 0xE2) {
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                ch_vol[ch] = arg & 0x3F;
                                ch_vol_ticks[ch].push_back({ticks, static_cast<float>(ch_vol[ch]) / 63.0f});
                            } else if (cmd == 0xE3) {
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                ch_pan[ch] = arg & 0x3F;
                                ch_pan_ticks[ch].push_back({ticks, static_cast<float>(ch_pan[ch])});
                            } else if (cmd == 0xE7) {
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                bend_range[ch] = std::max(1, static_cast<int>(arg & 0x3F));
                            } else if (cmd == 0xE9) {
                                // MFi3 Pitch Bend Fine latch (center = 32; executed by immediately following 0xE4)
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                bend_lsb[ch] = arg & 0x3F;
                            } else if (cmd == 0xE4 || cmd == 0xE8) {
                                // 0xE4 = Pitch Bend Coarse execute; 0xE8 = Pitch Bend Fine immediate execute (both centered at 32)
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                if (cmd == 0xE4) {
                                    bend_msb[ch] = arg & 0x3F;
                                } else {
                                    bend_lsb[ch] = arg & 0x3F;
                                }
                                double coarse = static_cast<double>(bend_msb[ch] - 32);
                                double fine   = static_cast<double>(bend_lsb[ch] - 32) / 32.0;
                                float semi = static_cast<float>(((coarse + fine) / 32.0) * bend_range[ch]);
                                ch_pitch_ticks[ch].push_back({ticks, semi});
                            } else if (cmd == 0xEA) {
                                // MFi3 Modulation Depth (vibrato, 0..63)
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                float mod_norm = static_cast<float>(arg & 0x3F) / 63.0f;
                                ch_mod_ticks[ch].push_back({ticks, mod_norm});
                            }
                            tp += 4;
                        }
                    } else if ((st & 0x3F) == 0x3F) {
                        uint8_t cmd = data[tp + 2];
                        if (st == 0x7F) {
                            if (cmd < 0x80) {
                                if (tp + 5 > tend) break;
                                uint8_t arg1 = data[tp + 3];
                                uint8_t arg2 = data[tp + 4];
                                if (cmd == 0x00) {
                                    int v = (arg1 >> 6) & 3;
                                    int ch = trac_idx * 4 + v;
                                    int res_idx = arg1 & 0x3F;
                                    int vel = arg2 & 0x3F;
                                    adpcm_evs.push_back({ticks, ch, res_idx, vel, adpcm_ch_vol[ch], adpcm_ch_pan[ch]});
                                }
                                tp += 5;
                            } else if (cmd < 0xF0) {
                                uint8_t arg = data[tp + 3];
                                int v = (arg >> 6) & 3;
                                int ch = trac_idx * 4 + v;
                                if (cmd == 0x80) {
                                    adpcm_ch_vol[ch] = arg & 0x3F;
                                } else if (cmd == 0x81) {
                                    adpcm_ch_pan[ch] = arg & 0x3F;
                                }
                                tp += 4;
                            } else {
                                if (tp + 5 > tend) break;
                                uint16_t slen = read_be16(data + tp + 3);
                                tp += 5 + slen;
                            }
                        } else {
                            // Non-0x7F special envelope (0x3F / 0xBF)
                            tp += 4;
                        }
                    } else {
                        uint8_t gate = data[tp + 2];
                        uint8_t vel_oct = data[tp + 3];
                        int v = (st >> 6) & 3;
                        int ch = trac_idx * 4 + v;
                        int key_off = st & 0x3F;
                        int vel = (vel_oct >> 2) & 0x3F;
                        int ob = vel_oct & 3;
                        int osh = (ob == 0) ? 0 : (ob == 1 ? 1 : (ob == 2 ? -2 : -1));
                        // MFi standard: melodic pitch 0 = A2 (MIDI 45), percussion (mode 1) pitch 0 = B1 (MIDI 35)
                        int base_note = is_drum[ch] ? 35 : 45;
                        int midi_note = base_note + key_off + osh * 12;
                        if (gate > 0) {
                            notes.push_back({
                                ticks, ticks + gate, ch, midi_note, vel,
                                prog[ch], ch_vol[ch], ch_pan[ch], is_drum[ch]
                            });
                            max_tick = std::max(max_tick, ticks + gate);
                        }
                        tp += 4;
                    }
                }
                max_tick = std::max(max_tick, ticks);
                trac_idx++;
            }
            p += clen;
        }

        std::sort(tempos.begin(), tempos.end(), [](const TempoChange& a, const TempoChange& b) {
            return a.tick < b.tick;
        });

        auto tick_to_sec = [&](int32_t target_tick) -> double {
            double sec = 0.0;
            int32_t cur_tick = 0;
            double cur_spt = tempos[0].sec_per_tick;
            for (const auto& tc : tempos) {
                if (tc.tick >= target_tick) break;
                if (tc.tick > cur_tick) {
                    sec += (tc.tick - cur_tick) * cur_spt;
                    cur_tick = tc.tick;
                }
                cur_spt = tc.sec_per_tick;
            }
            if (target_tick > cur_tick) {
                sec += (target_tick - cur_tick) * cur_spt;
            }
            return sec;
        };

        double total_sec = tick_to_sec(max_tick);
        if (!has_loop && !notes.empty()) {
            // Allow natural SE / Jingle release tail so final notes don't cut off abruptly
            total_sec += 0.16;
        }
        if (!adpcm_clips.empty()) {
            if (!adpcm_evs.empty()) {
                for (const auto& ae : adpcm_evs) {
                    if (ae.res_idx >= 0 && static_cast<size_t>(ae.res_idx) < adpcm_clips.size()) {
                        const auto& clip = adpcm_clips[ae.res_idx];
                        double clip_sec = static_cast<double>(clip.samples.size()) / static_cast<double>(clip.sample_rate);
                        total_sec = std::max(total_sec, tick_to_sec(ae.tick) + clip_sec);
                    }
                }
            } else {
                const auto& clip = adpcm_clips[0];
                double clip_sec = static_cast<double>(clip.samples.size()) / static_cast<double>(clip.sample_rate);
                total_sec = std::max(total_sec, clip_sec);
            }
        }
        total_sec = std::clamp(total_sec, 0.08, 300.0);

        size_t total_frames = static_cast<size_t>(total_sec * SAMPLE_RATE) + 1;
        snd.total_frames = total_frames;
        if (has_loop && loop_end_tick > loop_start_tick) {
            snd.has_loop = true;
            snd.loop_start_frame = std::min(total_frames - 1, static_cast<size_t>(tick_to_sec(loop_start_tick) * SAMPLE_RATE));
            snd.loop_end_frame = std::min(total_frames, static_cast<size_t>(tick_to_sec(loop_end_tick) * SAMPLE_RATE));
        }
        snd.duration_ms = std::max<int32_t>(80, static_cast<int32_t>(total_sec * 1000.0));

        if (!render_pcm) {
            return;
        }

        std::vector<float> mix_l(total_frames, 0.0f);
        std::vector<float> mix_r(total_frames, 0.0f);

        const float inv_sr = 1.0f / static_cast<float>(SAMPLE_RATE);

        if (sf2_inst != nullptr) {
            // ================================================================
            // General MIDI PCM Wavetable Rendering via TinySoundFont (SF2)
            // ================================================================
            enum class TsfEvType : uint8_t {
                Prog = 0,
                Vol = 1,
                Pan = 2,
                Pitch = 3,
                Mod = 4,
                NoteOff = 5,
                NoteOn = 6
            };
            struct TsfEv {
                size_t frame;
                TsfEvType type;
                uint8_t ch;
                uint8_t a;     // prog or midi_note
                uint8_t b;     // is_drum or velocity
                float fval;
            };

            std::vector<TsfEv> evs;
            evs.reserve(notes.size() * 2 + 256);
            for (int ch = 0; ch < 16; ++ch) {
                for (const auto& ev : ch_prog_ticks[ch]) {
                    size_t fr = static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE);
                    if (fr < total_frames) {
                        evs.push_back({fr, TsfEvType::Prog, static_cast<uint8_t>(ch),
                                       static_cast<uint8_t>(ev.prog & 127), static_cast<uint8_t>(ev.is_drum ? 1 : 0), 0.0f});
                    }
                }
                for (const auto& ev : ch_vol_ticks[ch]) {
                    size_t fr = static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE);
                    if (fr < total_frames) {
                        evs.push_back({fr, TsfEvType::Vol, static_cast<uint8_t>(ch), 0, 0, ev.val});
                    }
                }
                for (const auto& ev : ch_pan_ticks[ch]) {
                    size_t fr = static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE);
                    if (fr < total_frames) {
                        evs.push_back({fr, TsfEvType::Pan, static_cast<uint8_t>(ch), 0, 0, ev.val});
                    }
                }
                for (const auto& ev : ch_pitch_ticks[ch]) {
                    size_t fr = static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE);
                    if (fr < total_frames) {
                        evs.push_back({fr, TsfEvType::Pitch, static_cast<uint8_t>(ch), 0, 0, ev.val});
                    }
                }
                for (const auto& ev : ch_mod_ticks[ch]) {
                    size_t fr = static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE);
                    if (fr < total_frames) {
                        evs.push_back({fr, TsfEvType::Mod, static_cast<uint8_t>(ch), 0, 0, ev.val});
                    }
                }
            }
            for (const auto& n : notes) {
                size_t s0 = static_cast<size_t>(tick_to_sec(n.start_tick) * SAMPLE_RATE);
                size_t s1 = static_cast<size_t>(tick_to_sec(n.end_tick) * SAMPLE_RATE);
                if (s0 >= total_frames) continue;
                int key = std::clamp(n.midi_note, 0, 127);
                uint8_t vel = static_cast<uint8_t>(std::clamp(n.velocity, 1, 63));
                evs.push_back({s0, TsfEvType::NoteOn, static_cast<uint8_t>(n.ch & 15), static_cast<uint8_t>(key), vel, 0.0f});
                if (s1 > s0 && s1 < total_frames) {
                    evs.push_back({s1, TsfEvType::NoteOff, static_cast<uint8_t>(n.ch & 15), static_cast<uint8_t>(key), 0, 0.0f});
                }
            }
            std::stable_sort(evs.begin(), evs.end(), [](const TsfEv& a, const TsfEv& b) {
                if (a.frame != b.frame) return a.frame < b.frame;
                return static_cast<uint8_t>(a.type) < static_cast<uint8_t>(b.type);
            });

            tsf_reset(sf2_inst);
            tsf_set_output(sf2_inst, TSF_STEREO_INTERLEAVED, SAMPLE_RATE, 0.0f);
            tsf_set_max_voices(sf2_inst, 128);

            const float def_vol_norm = 52.0f / 63.0f;
            float cur_semi[16] = {0.0f};
            float cur_mod[16] = {0.0f};
            for (int ch = 0; ch < 16; ++ch) {
                tsf_channel_set_presetnumber(sf2_inst, ch, 0, (ch == 9) ? 1 : 0);
                tsf_channel_set_volume(sf2_inst, ch, def_vol_norm * def_vol_norm);
                tsf_channel_set_pan(sf2_inst, ch, 0.5f);
                tsf_channel_set_pitchrange(sf2_inst, ch, 24.0f);
                tsf_channel_set_tuning(sf2_inst, ch, 0.0f);
            }

            const float sf2_master_gain = (static_cast<float>(master_mld_vol) / 110.0f) * 0.32f;
            constexpr size_t kBlockFrames = 64;
            float block_buf[kBlockFrames * 2];
            double vib_phase = 0.0;
            size_t ev_idx = 0;
            size_t cur_frame = 0;

            while (cur_frame < total_frames) {
                while (ev_idx < evs.size() && evs[ev_idx].frame <= cur_frame) {
                    const TsfEv& e = evs[ev_idx++];
                    switch (e.type) {
                        case TsfEvType::Prog:
                            tsf_channel_set_presetnumber(sf2_inst, e.ch, e.b ? 0 : static_cast<int>(e.a), e.b ? 1 : 0);
                            break;
                        case TsfEvType::Vol: {
                            float vn = std::clamp(e.fval, 0.0f, 1.0f);
                            tsf_channel_set_volume(sf2_inst, e.ch, vn * vn);
                            break;
                        }
                        case TsfEvType::Pan: {
                            float pn = (std::abs(e.fval - 32.0f) < 0.5f) ? 0.5f : std::clamp(e.fval / 63.0f, 0.0f, 1.0f);
                            tsf_channel_set_pan(sf2_inst, e.ch, pn);
                            break;
                        }
                        case TsfEvType::Pitch:
                            cur_semi[e.ch] = e.fval;
                            tsf_channel_set_tuning(sf2_inst, e.ch, cur_semi[e.ch]);
                            break;
                        case TsfEvType::Mod:
                            cur_mod[e.ch] = e.fval;
                            if (e.fval <= 0.001f) {
                                tsf_channel_set_tuning(sf2_inst, e.ch, cur_semi[e.ch]);
                            }
                            break;
                        case TsfEvType::NoteOff:
                            tsf_channel_note_off(sf2_inst, e.ch, e.a);
                            break;
                        case TsfEvType::NoteOn: {
                            float vn = std::clamp(static_cast<float>(e.b) / 63.0f, 0.02f, 1.0f);
                            tsf_channel_note_on(sf2_inst, e.ch, e.a, vn);
                            break;
                        }
                    }
                }

                size_t next_frame = total_frames;
                if (ev_idx < evs.size() && evs[ev_idx].frame < next_frame) {
                    next_frame = evs[ev_idx].frame;
                }
                size_t step = std::min(kBlockFrames, next_frame - cur_frame);
                if (step == 0) continue;

                // Apply 5.8 Hz vibrato LFO on channels with active MFi3 modulation depth (0xEA)
                vib_phase += 5.8 * static_cast<double>(step) * inv_sr;
                float lfo_val = rom.sample_car(audio::WS_SINE, vib_phase);
                for (int ch = 0; ch < 16; ++ch) {
                    if (cur_mod[ch] > 0.001f) {
                        float vib_semi = cur_mod[ch] * 0.34f * lfo_val;
                        tsf_channel_set_tuning(sf2_inst, ch, cur_semi[ch] + vib_semi);
                    }
                }

                tsf_render_float(sf2_inst, block_buf, static_cast<int>(step), 0);
                for (size_t i = 0; i < step; ++i) {
                    mix_l[cur_frame + i] = block_buf[i * 2] * sf2_master_gain;
                    mix_r[cur_frame + i] = block_buf[i * 2 + 1] * sf2_master_gain;
                }
                cur_frame += step;
            }

            // Wrap release tails seamlessly across the loop boundary for looping BGM tracks
            if (snd.has_loop && snd.loop_end_frame > snd.loop_start_frame) {
                size_t loop_len = snd.loop_end_frame - snd.loop_start_frame;
                size_t tail_frames = std::min<size_t>(loop_len, static_cast<size_t>(SAMPLE_RATE / 2));
                tsf_note_off_all(sf2_inst);
                size_t done = 0;
                while (done < tail_frames && tsf_active_voice_count(sf2_inst) > 0) {
                    size_t step = std::min(kBlockFrames, tail_frames - done);
                    tsf_render_float(sf2_inst, block_buf, static_cast<int>(step), 0);
                    for (size_t i = 0; i < step; ++i) {
                        size_t pos = done + i;
                        float fade = 1.0f - static_cast<float>(pos) / static_cast<float>(tail_frames);
                        float g = sf2_master_gain * fade;
                        mix_l[snd.loop_start_frame + pos] += block_buf[i * 2] * g;
                        mix_r[snd.loop_start_frame + pos] += block_buf[i * 2 + 1] * g;
                    }
                    done += step;
                }
            }
        } else {
        // Convert per-channel parameter events to sorted sample-frame timelines for O(1) cursor lookup
        auto calc_pan_gains = [](float pan_val, float& out_l, float& out_r) {
            // Map 0..63 across natural 78% stereo stage (theta in [0.11..0.89] * pi/2)
            float norm = std::clamp(pan_val / 63.0f, 0.0f, 1.0f);
            float theta = (0.11f + 0.78f * norm) * 1.5707963268f;
            out_l = std::cos(theta);
            out_r = std::sin(theta);
        };

        std::vector<FrameFloatEv> ch_pitches[16];
        std::vector<FrameFloatEv> ch_mods[16];
        std::vector<FrameFloatEv> ch_vols[16];
        std::vector<FramePanEv>   ch_pans[16];
        for (int ch = 0; ch < 16; ++ch) {
            for (const auto& ev : ch_pitch_ticks[ch]) {
                ch_pitches[ch].push_back({static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE), ev.val});
            }
            for (const auto& ev : ch_mod_ticks[ch]) {
                ch_mods[ch].push_back({static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE), ev.val});
            }
            for (const auto& ev : ch_vol_ticks[ch]) {
                ch_vols[ch].push_back({static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE), ev.val});
            }
            for (const auto& ev : ch_pan_ticks[ch]) {
                float pl = 0.7071f, pr = 0.7071f;
                calc_pan_gains(ev.val, pl, pr);
                ch_pans[ch].push_back({static_cast<size_t>(tick_to_sec(ev.tick) * SAMPLE_RATE), pl, pr});
            }
        }

        const float master_track_gain = (static_cast<float>(master_mld_vol) / 110.0f) * 0.275f;

        // Per-channel cursors (notes within each channel are monotonically ordered in start_tick)
        size_t cur_pitch_idx[16] = {0};
        size_t cur_mod_idx[16]   = {0};
        size_t cur_vol_idx[16]   = {0};
        size_t cur_pan_idx[16]   = {0};

        uint32_t lfsr = 0xACE1u;

        for (const auto& n : notes) {
            size_t s0 = static_cast<size_t>(tick_to_sec(n.start_tick) * SAMPLE_RATE);
            size_t s1 = static_cast<size_t>(tick_to_sec(n.end_tick) * SAMPLE_RATE);
            if (s0 >= total_frames) continue;

            const int ch = n.ch & 15;
            const audio::YmFmPatch patch = (!n.is_drum && n.prog < 118)
                ? audio::get_ymu762_patch(n.prog)
                : audio::YmFmPatch{};

            // Determine release tail duration accurately per instrument / drum / SE
            double rel_sec = 0.08;
            if (n.is_drum) {
                if (n.midi_note == 49 || n.midi_note == 52 || n.midi_note == 57 ||
                    n.midi_note == 51 || n.midi_note == 59) {
                    rel_sec = 0.55; // Crash / Ride shimmer tail
                } else if (n.midi_note == 46 || n.midi_note == 53 || n.midi_note == 54 || n.midi_note == 55) {
                    rel_sec = 0.30; // Open hat / Splash / Tambourine / Bell
                } else {
                    rel_sec = 0.16; // Kick / Snare / Tom / Closed Hat
                }
            } else if (n.prog == 127) {
                rel_sec = 0.42; // Explosion rumble tail
            } else if (n.prog >= 118) {
                rel_sec = 0.14;
            } else {
                rel_sec = std::clamp(3.8 / static_cast<double>(std::max(8.0f, patch.rel_rate)), 0.035, 0.28);
            }

            size_t s_end = std::min(total_frames, s1 + static_cast<size_t>(rel_sec * SAMPLE_RATE));
            if (s_end <= s0) continue;

            const float vel_norm = static_cast<float>(n.velocity) / 63.0f;
            // Expressive quadratic-weighted velocity curve preserving dynamic contrast
            const float vel_gain = (0.10f + 0.90f * vel_norm * vel_norm) * master_track_gain;
            if (vel_gain <= 0.0005f) continue;

            // Advance channel baseline cursors up to s0
            auto advance_to = [](const auto& vec, size_t& idx, size_t frame) {
                while (idx > 0 && vec[idx].frame > frame) --idx;
                while (idx + 1 < vec.size() && vec[idx + 1].frame <= frame) ++idx;
            };
            advance_to(ch_pitches[ch], cur_pitch_idx[ch], s0);
            advance_to(ch_mods[ch],    cur_mod_idx[ch],   s0);
            advance_to(ch_vols[ch],    cur_vol_idx[ch],   s0);
            advance_to(ch_pans[ch],    cur_pan_idx[ch],   s0);

            size_t p_idx   = cur_pitch_idx[ch];
            size_t m_idx   = cur_mod_idx[ch];
            size_t v_idx   = cur_vol_idx[ch];
            size_t pan_idx = cur_pan_idx[ch];

            float init_pl = 0.7071f, init_pr = 0.7071f;
            if (n.is_drum) {
                // Subtle natural kit stereo placement (hats slightly right, toms across stereo field)
                float drum_pan = 32.0f;
                if (n.midi_note == 42 || n.midi_note == 44 || n.midi_note == 46) drum_pan = 41.0f;
                else if (n.midi_note == 51 || n.midi_note == 53 || n.midi_note == 59) drum_pan = 44.0f;
                else if (n.midi_note == 49 || n.midi_note == 55) drum_pan = 22.0f;
                else if (n.midi_note == 50 || n.midi_note == 48) drum_pan = 24.0f;
                else if (n.midi_note == 45 || n.midi_note == 47) drum_pan = 33.0f;
                else if (n.midi_note == 41 || n.midi_note == 43) drum_pan = 42.0f;
                calc_pan_gains(drum_pan, init_pl, init_pr);
            } else {
                calc_pan_gains(static_cast<float>(n.init_pan), init_pl, init_pr);
            }

            const double base_freq = 440.0 * std::pow(2.0, (n.midi_note - 69) / 12.0);
            const float gate_dur = static_cast<float>(std::max<size_t>(1, s1 - s0)) * inv_sr;

            if (n.is_drum) {
                // ============================================================
                // Yamaha MA-3 / DoCoMo Flip-Phone Percussion Kit (Multiplicative Envelopes)
                // ============================================================
                double ph1 = 0.0, ph2 = 0.0, ph3 = 0.0;
                float prev_noise = 0.0f;
                float bp_state = 0.0f;
                const float drum_amp = vel_gain * (static_cast<float>(n.ch_vol) / 63.0f);
                const int dn = n.midi_note;

                float r1 = 18.0f, r2 = 45.0f, r3 = 90.0f;
                if (dn == 35 || dn == 36) { r1 = (dn == 36) ? 26.0f : 30.0f; r2 = 52.0f; r3 = 95.0f; }
                else if (dn == 37) { r1 = 62.0f; }
                else if (dn == 38 || dn == 40) { r1 = (dn == 40) ? 42.0f : 34.0f; r2 = (dn == 40) ? 23.0f : 19.0f; r3 = 55.0f; }
                else if (dn == 42 || dn == 44 || dn == 46) { r1 = (dn == 46) ? 10.5f : ((dn == 44) ? 42.0f : 56.0f); }
                else if (dn == 49 || dn == 52 || dn == 55 || dn == 57) { r1 = (dn == 55) ? 9.5f : ((dn == 52) ? 7.5f : 5.6f); }
                else if (dn == 51 || dn == 53 || dn == 59) { r1 = (dn == 53) ? 9.0f : 7.2f; r2 = 16.0f; }
                else if (dn == 62 || dn == 67) { r1 = (dn == 67) ? 22.0f : 28.0f; r2 = 45.0f; r3 = 60.0f; }
                else if (dn == 69 || dn == 70) { r1 = 42.0f; }
                else if (dn == 79) { r1 = 14.0f; }
                else { r1 = 17.5f; r2 = 28.0f; r3 = 50.0f; }

                const float m_e1 = std::exp(-r1 * inv_sr);
                const float m_e2 = std::exp(-r2 * inv_sr);
                const float m_e3 = std::exp(-r3 * inv_sr);
                float e1 = 1.0f, e2 = 1.0f, e3 = 1.0f;

                double tom_base = 130.0;
                if (dn <= 41) tom_base = 86.0;
                else if (dn <= 43) tom_base = 105.0;
                else if (dn <= 45) tom_base = 128.0;
                else if (dn <= 47) tom_base = 152.0;
                else if (dn <= 48) tom_base = 178.0;
                else tom_base = 208.0;

                for (size_t s = s0; s < s_end; ++s) {
                    float t = static_cast<float>(s - s0) * inv_sr;
                    lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
                    float noise = (static_cast<float>(lfsr & 0xFFFF) * (1.0f / 32768.0f)) - 1.0f;
                    float hp_noise = noise - prev_noise;
                    prev_noise = noise;
                    bp_state += 0.24f * (noise - bp_state);
                    float mid_noise = bp_state - 0.35f * prev_noise;

                    float out_s = 0.0f;

                    if (dn == 35 || dn == 36) {
                        double kf = 47.0 + 138.0 * e2;
                        ph1 += kf * inv_sr;
                        ph2 += (kf * 2.4) * inv_sr;
                        float click_mod = rom.sample_mod(audio::WS_SINE, ph2) * (0.32f * e3);
                        out_s = rom.sample_car(audio::WS_SINE, ph1 + click_mod) * e1 * 1.75f;
                    } else if (dn == 37) {
                        ph1 += 435.0 * inv_sr;
                        ph2 += 1210.0 * inv_sr;
                        float mod = rom.sample_mod(audio::WS_PULSE_SINE, ph2) * 0.35f * e1;
                        out_s = (rom.sample_car(audio::WS_SINE, ph1 + mod) * 0.85f + hp_noise * 0.25f) * e1 * 1.35f;
                    } else if (dn == 38 || dn == 40) {
                        bool tight = (dn == 40);
                        double sf = (tight ? 205.0 : 184.0) + 75.0 * e3;
                        ph1 += sf * inv_sr;
                        ph2 += (sf * 1.58) * inv_sr;
                        float body = rom.sample_car(audio::WS_SINE, ph1 + rom.sample_mod(audio::WS_SINE, ph2) * 0.25f * e1);
                        out_s = (body * e1 * 0.72f + (0.65f * mid_noise + 0.35f * hp_noise) * e2 * 0.92f) * 1.35f;
                    } else if (dn == 39) {
                        float env = 0.0f;
                        if (t < 0.011f) env = 1.0f - t * 65.0f;
                        else if (t < 0.022f) env = 1.0f - (t - 0.011f) * 65.0f;
                        else env = 0.88f * e1;
                        out_s = mid_noise * std::max(0.0f, env) * 1.45f;
                    } else if (dn == 42 || dn == 44 || dn == 46) {
                        ph1 += 508.0 * inv_sr;
                        ph2 += 819.0 * inv_sr;
                        ph3 += 1487.0 * inv_sr;
                        float m1 = rom.sample_mod(audio::WS_PULSE_SINE, ph2 * 1.351);
                        float m2 = rom.sample_mod(audio::WS_ABS_SINE, ph3);
                        float metal = rom.sample_car(audio::WS_SINE, ph1 + 0.38f * m1 + 0.28f * m2);
                        out_s = (0.42f * metal + 0.58f * hp_noise * 0.7f) * e1 * 0.92f;
                    } else if (dn == 49 || dn == 52 || dn == 55 || dn == 57) {
                        ph1 += 462.0 * inv_sr;
                        ph2 += 978.0 * inv_sr;
                        ph3 += 1690.0 * inv_sr;
                        float m = rom.sample_mod(audio::WS_ABS_SINE, ph2) * 0.52f +
                                  rom.sample_mod(audio::WS_PULSE_SINE, ph3) * 0.36f;
                        float metal = rom.sample_car(audio::WS_SINE, ph1 + m);
                        out_s = (0.48f * metal + 0.52f * (0.6f * hp_noise + 0.4f * mid_noise)) * e1 * 0.95f;
                    } else if (dn == 51 || dn == 53 || dn == 59) {
                        bool bell = (dn == 53);
                        ph1 += (bell ? 880.0 : 587.0) * inv_sr;
                        ph2 += (bell ? 2402.0 : 1602.0) * inv_sr;
                        float ping = rom.sample_car(audio::WS_SINE, ph1 + rom.sample_mod(audio::WS_SINE, ph2) * 0.32f * e1);
                        out_s = (ping * e1 * (bell ? 0.82f : 0.58f) + hp_noise * e2 * 0.32f) * 1.0f;
                    } else if (dn == 54) {
                        float env = (t < 0.015f) ? (1.0f - t * 45.0f) : (0.85f * e1);
                        ph1 += 2650.0 * inv_sr;
                        ph2 += 5480.0 * inv_sr;
                        float jingle = rom.sample_car(audio::WS_SINE, ph1 + rom.sample_mod(audio::WS_SINE, ph2) * 0.4f);
                        out_s = (0.55f * jingle + 0.45f * hp_noise * 0.7f) * env * 0.92f;
                    } else if (dn == 62 || dn == 67) {
                        bool agogo = (dn == 67);
                        double f0 = agogo ? 698.0 : (295.0 + 45.0 * e2);
                        ph1 += f0 * inv_sr;
                        ph2 += (f0 * (agogo ? 1.414 : 2.15)) * inv_sr;
                        float mod = rom.sample_mod(audio::WS_SINE, ph2) * (agogo ? 0.32f : 0.24f * e3);
                        out_s = rom.sample_car(audio::WS_SINE, ph1 + mod) * e1 * 1.25f;
                    } else if (dn == 69 || dn == 70) {
                        float atk = std::min(1.0f, t * 140.0f);
                        out_s = hp_noise * (atk * e1) * 0.85f;
                    } else if (dn == 79) {
                        float atk = std::min(1.0f, t * 80.0f);
                        double cf = 740.0 + 180.0 * rom.sample_car(audio::WS_SINE, t * 6.0);
                        ph1 += cf * inv_sr;
                        ph2 += (cf * 2.0) * inv_sr;
                        out_s = rom.sample_car(audio::WS_SINE, ph1 + rom.sample_mod(audio::WS_SINE, ph2) * 0.22f) * (atk * e1) * 1.05f;
                    } else {
                        double tf = tom_base * (1.0 + 0.48 * e2);
                        ph1 += tf * inv_sr;
                        ph2 += (tf * 1.62) * inv_sr;
                        float mod = rom.sample_mod(audio::WS_SINE, ph2) * (0.24f * e3);
                        out_s = rom.sample_car(audio::WS_SINE, ph1 + mod) * e1 * 1.45f;
                    }

                    e1 *= m_e1;
                    e2 *= m_e2;
                    e3 *= m_e3;

                    float v = out_s * drum_amp;
                    mix_l[s] += v * init_pl;
                    mix_r[s] += v * init_pr;
                }
                continue;
            }

            if (n.prog >= 118) {
                // ============================================================
                // Special Rockman EXE Battle SE Programs (118..127)
                // ============================================================
                double ph1 = 0.0, ph2 = 0.0;
                float prev_noise = 0.0f;
                float lp_noise = 0.0f;
                float cur_pl = init_pl, cur_pr = init_pr;
                float cur_vol = static_cast<float>(n.ch_vol) / 63.0f;
                float cur_semi = 0.0f;

                for (size_t s = s0; s < s_end; ++s) {
                    if (((s - s0) & 15) == 0) {
                        while (p_idx + 1 < ch_pitches[ch].size() && ch_pitches[ch][p_idx + 1].frame <= s) ++p_idx;
                        if (p_idx < ch_pitches[ch].size() && ch_pitches[ch][p_idx].frame <= s) cur_semi = ch_pitches[ch][p_idx].val;
                        while (v_idx + 1 < ch_vols[ch].size() && ch_vols[ch][v_idx + 1].frame <= s) ++v_idx;
                        if (v_idx < ch_vols[ch].size() && ch_vols[ch][v_idx].frame <= s) cur_vol = ch_vols[ch][v_idx].val;
                        while (pan_idx + 1 < ch_pans[ch].size() && ch_pans[ch][pan_idx + 1].frame <= s) ++pan_idx;
                        if (pan_idx < ch_pans[ch].size() && ch_pans[ch][pan_idx].frame <= s) {
                            cur_pl = ch_pans[ch][pan_idx].pan_l;
                            cur_pr = ch_pans[ch][pan_idx].pan_r;
                        }
                    }

                    float t = static_cast<float>(s - s0) * inv_sr;
                    lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
                    float noise = (static_cast<float>(lfsr & 0xFFFF) * (1.0f / 32768.0f)) - 1.0f;
                    float hp_noise = noise - prev_noise;
                    prev_noise = noise;

                    double f_bent = base_freq * std::pow(2.0, cur_semi / 12.0);
                    float out_s = 0.0f;

                    if (n.prog == 118) {
                        // 118: Synth Drum (Buster / Laser / Synth Tom downward FM sweep!)
                        float env = (s < s1) ? std::exp(-t * 14.0f) : std::exp(-gate_dur * 14.0f) * std::exp(-(t - gate_dur) * 38.0f);
                        double sf = f_bent * (0.42 + 1.65 * std::exp(-t * 22.0f));
                        ph1 += sf * inv_sr;
                        ph2 += (sf * 1.5) * inv_sr;
                        float mod = rom.sample_mod(audio::WS_SINE, ph2) * (0.36f * std::exp(-t * 25.0f));
                        out_s = rom.sample_car(audio::WS_SINE, ph1 + mod) * env * 1.35f;
                    } else if (n.prog == 119) {
                        // 119: Reverse Cymbal (Battle Start / Chip-In rising metallic shimmer!)
                        float env = 0.0f;
                        if (s < s1) {
                            float u = std::clamp(t / std::max(0.015f, gate_dur), 0.0f, 1.0f);
                            env = u * u;
                        } else {
                            env = std::exp(-(t - gate_dur) * 28.0f);
                        }
                        ph1 += (f_bent * 1.45) * inv_sr;
                        ph2 += (f_bent * 3.17) * inv_sr;
                        float metal = rom.sample_car(audio::WS_SINE, ph1 + rom.sample_mod(audio::WS_ABS_SINE, ph2) * 0.48f);
                        out_s = (0.46f * metal + 0.54f * hp_noise * 0.72f) * env * 1.15f;
                    } else if (n.prog == 127) {
                        // 127: Gunshot / Explosion (Heavy sub impact + roaring rumble tail!)
                        float env = std::exp(-t * 8.5f);
                        lp_noise += 0.14f * (noise - lp_noise);
                        double ef = 34.0 + 115.0 * std::exp(-t * 32.0f);
                        ph1 += ef * inv_sr;
                        ph2 += (ef * 2.1) * inv_sr;
                        float sub = rom.sample_car(audio::WS_SINE, ph1 + rom.sample_mod(audio::WS_ABS_SINE, ph2) * 0.45f);
                        out_s = (sub * std::exp(-t * 18.0f) * 0.85f + lp_noise * env * 1.25f) * 1.45f;
                    } else if (n.prog == 122 || n.prog == 126) {
                        // 122/126: Seashore / Applause / Wind SE
                        float atk = std::min(1.0f, t / std::max(0.01f, 0.25f * gate_dur));
                        float env = (s < s1) ? atk : std::exp(-(t - gate_dur) * 16.0f);
                        float cutoff = 0.10f + 0.18f * (0.5f + 0.5f * std::sin(t * 9.0f));
                        lp_noise += cutoff * (noise - lp_noise);
                        out_s = (lp_noise - 0.3f * hp_noise) * env * 1.05f;
                    } else {
                        // 120 (Fret Noise) / 123 (Bird Tweet / PET Chirp) & misc SE
                        float env = (s < s1) ? std::exp(-t * 10.0f) : std::exp(-(t - gate_dur) * 35.0f);
                        double cf = f_bent * (1.8 + 0.35 * std::sin(t * 110.0));
                        ph1 += cf * inv_sr;
                        ph2 += (cf * 2.5) * inv_sr;
                        out_s = rom.sample_car(audio::WS_SINE, ph1 + rom.sample_mod(audio::WS_SINE, ph2) * 0.32f) * env * 1.05f;
                    }

                    float v = out_s * vel_gain * cur_vol;
                    mix_l[s] += v * cur_pl;
                    mix_r[s] += v * cur_pr;
                }
                continue;
            }

            // ================================================================
            // Authentic 4-Operator (Dual 2-Op) Yamaha MA-3 / MA-5 Melodic FM
            // ================================================================
            // Key-Scale Level (KSL) softens upper-register FM brightness so high leads sing cleanly
            float high_oct = std::max(0.0f, static_cast<float>(n.midi_note - 66) / 12.0f);
            float ksl_scale = 1.0f / (1.0f + patch.ksl * high_oct);
            // Dynamic velocity sensitivity on FM modulation index (louder notes = brighter harmonics!)
            float vel_idx_scale = (0.58f + 0.42f * vel_norm) * ksl_scale;

            const float idx1_atk = patch.idx1_atk * vel_idx_scale;
            const float idx1_sus = patch.idx1_sus * vel_idx_scale;
            const float idx2_atk = patch.idx2_atk * vel_idx_scale;
            const float idx2_sus = patch.idx2_sus * vel_idx_scale;
            const bool use_pair2 = (patch.mix2 > 0.001f);
            const float detune2_mul = use_pair2 ? std::pow(2.0f, patch.detune2_cents / 1200.0f) : 1.0f;
            const float pair_norm = 1.0f / (1.0f + patch.mix2 * 0.65f);

            // Multiplicative per-sample envelope coefficients (zero std::exp in inner loop!)
            const float mod1_mul = std::exp(-patch.mod1_dec * inv_sr);
            const float mod2_mul = std::exp(-patch.mod2_dec * inv_sr);
            const float dec1_mul = std::exp(-patch.dec1_rate * inv_sr);
            const float dec2_mul = (patch.dec2_rate > 0.0f) ? std::exp(-patch.dec2_rate * inv_sr) : 1.0f;
            const float rel_mul  = std::exp(-patch.rel_rate * inv_sr);
            const float atk_inc  = 1.0f / std::max(1.0f, patch.atk_sec * SAMPLE_RATE);

            float mod1_env = patch.brass_swell ? (idx1_atk * 0.25f) : idx1_atk;
            float mod2_env = idx2_atk;
            const float swell_inc = patch.brass_swell ? ((idx1_atk * 0.75f) / (0.032f * SAMPLE_RATE)) : 0.0f;
            const size_t swell_end_s = s0 + static_cast<size_t>(0.032f * SAMPLE_RATE);

            float car_env = 0.0f;
            float sus_cur = patch.sus_level;
            bool in_attack = true;

            double ph_c1 = 0.0, ph_m1 = 0.0;
            double ph_c2 = 0.0, ph_m2 = 0.0;
            float fb1_p0 = 0.0f, fb1_p1 = 0.0f;
            float fb2_p0 = 0.0f, fb2_p1 = 0.0f;
            double lfo_ph = 0.0;

            float cur_semi = 0.0f;
            float cur_mod  = 0.0f;
            float cur_vol  = static_cast<float>(n.ch_vol) / 63.0f;
            float cur_pl   = init_pl;
            float cur_pr   = init_pr;
            double step_base = base_freq * inv_sr;

            for (size_t s = s0; s < s_end; ++s) {
                // Control-rate update every 16 samples (2756 Hz) for MFi5 pitch bend, vibrato, vol & pan
                if (((s - s0) & 15) == 0) {
                    while (p_idx + 1 < ch_pitches[ch].size() && ch_pitches[ch][p_idx + 1].frame <= s) ++p_idx;
                    if (p_idx < ch_pitches[ch].size() && ch_pitches[ch][p_idx].frame <= s) cur_semi = ch_pitches[ch][p_idx].val;

                    while (m_idx + 1 < ch_mods[ch].size() && ch_mods[ch][m_idx + 1].frame <= s) ++m_idx;
                    if (m_idx < ch_mods[ch].size() && ch_mods[ch][m_idx].frame <= s) cur_mod = ch_mods[ch][m_idx].val;

                    while (v_idx + 1 < ch_vols[ch].size() && ch_vols[ch][v_idx + 1].frame <= s) ++v_idx;
                    if (v_idx < ch_vols[ch].size() && ch_vols[ch][v_idx].frame <= s) cur_vol = ch_vols[ch][v_idx].val;

                    while (pan_idx + 1 < ch_pans[ch].size() && ch_pans[ch][pan_idx + 1].frame <= s) ++pan_idx;
                    if (pan_idx < ch_pans[ch].size() && ch_pans[ch][pan_idx].frame <= s) {
                        cur_pl = ch_pans[ch][pan_idx].pan_l;
                        cur_pr = ch_pans[ch][pan_idx].pan_r;
                    }

                    // Advance 5.8 Hz Yamaha vibrato LFO over 16 samples
                    lfo_ph += 5.8 * 16.0 * inv_sr;
                    float vib_depth_semi = cur_mod * 0.34f; // Up to ~34 cents at MFi5 mod=63
                    if (vib_depth_semi < 0.02f && (s - s0) > static_cast<size_t>(0.24 * SAMPLE_RATE)) {
                        vib_depth_semi = 0.035f; // Subtle 3.5-cent warmth on long sustained notes
                    }
                    float total_semi = cur_semi + vib_depth_semi * rom.sample_car(audio::WS_SINE, lfo_ph);
                    step_base = (base_freq * std::pow(2.0, total_semi * (1.0 / 12.0))) * inv_sr;
                }

                // Carrier ADSR + D2R envelope
                if (s < s1) {
                    if (in_attack) {
                        car_env += atk_inc;
                        if (car_env >= 1.0f) {
                            car_env = 1.0f;
                            in_attack = false;
                        }
                    } else {
                        sus_cur *= dec2_mul;
                        car_env = sus_cur + (car_env - sus_cur) * dec1_mul;
                    }
                } else {
                    car_env *= rel_mul;
                }

                // Modulator envelopes (with optional acoustic brass lip-bloom ramp)
                if (patch.brass_swell && s < swell_end_s) {
                    mod1_env = std::min(idx1_atk, mod1_env + swell_inc);
                } else {
                    mod1_env = idx1_sus + (mod1_env - idx1_sus) * mod1_mul;
                }

                // Operator Pair 1 (2-sample averaged feedback eliminates Nyquist harshness!)
                ph_m1 += step_base * patch.ratio_m1;
                ph_c1 += step_base * patch.ratio_c1;
                float fb1_sig = 0.5f * (fb1_p0 + fb1_p1) * patch.fb1;
                float m1_raw = rom.sample_mod(patch.ws_m1, ph_m1 + fb1_sig);
                fb1_p1 = fb1_p0;
                fb1_p0 = m1_raw;
                float out_osc = rom.sample_car(patch.ws_c1, ph_c1 + m1_raw * mod1_env);

                // Operator Pair 2 (4-Op layer when active)
                if (use_pair2) {
                    mod2_env = idx2_sus + (mod2_env - idx2_sus) * mod2_mul;
                    double step2 = step_base * detune2_mul;
                    ph_m2 += step2 * patch.ratio_m2;
                    ph_c2 += step2 * patch.ratio_c2;
                    float fb2_sig = 0.5f * (fb2_p0 + fb2_p1) * patch.fb2;
                    float m2_raw = rom.sample_mod(patch.ws_m2, ph_m2 + fb2_sig);
                    fb2_p1 = fb2_p0;
                    fb2_p0 = m2_raw;
                    float c2_out = rom.sample_car(patch.ws_c2, ph_c2 + m2_raw * mod2_env);
                    out_osc = (out_osc + c2_out * patch.mix2) * pair_norm;
                }

                // Optional woodwind/flute attack breath chiff (first 22ms)
                if (patch.breath_chiff > 0.0f && (s - s0) < static_cast<size_t>(0.022 * SAMPLE_RATE)) {
                    lfsr = (lfsr >> 1) ^ (-(lfsr & 1u) & 0xB400u);
                    float nval = (static_cast<float>(lfsr & 0xFFFF) * (1.0f / 32768.0f)) - 1.0f;
                    float c_env = 1.0f - static_cast<float>(s - s0) / (0.022f * SAMPLE_RATE);
                    out_osc += nval * patch.breath_chiff * c_env;
                }

                float v = out_osc * car_env * patch.gain * vel_gain * cur_vol;
                mix_l[s] += v * cur_pl;
                mix_r[s] += v * cur_pr;
            }
        }
        } // end FM backend branch

        // Mix G.726 ADPCM sampled-audio resource clips (upsampled to 44.1kHz stereo)
        if (!adpcm_clips.empty()) {
            auto mix_adpcm_clip = [&](const AdpcmClip& clip, size_t start_frame, float vol_scale, float pan_val) {
                if (clip.samples.empty() || start_frame >= total_frames) return;
                float norm = std::clamp(pan_val / 63.0f, 0.0f, 1.0f);
                float theta = norm * 1.5707963268f;
                float gain_l = std::cos(theta) * vol_scale;
                float gain_r = std::sin(theta) * vol_scale;
                double rate_ratio = static_cast<double>(clip.sample_rate) / static_cast<double>(SAMPLE_RATE);
                for (size_t f = start_frame; f < total_frames; ++f) {
                    double src_pos = static_cast<double>(f - start_frame) * rate_ratio;
                    size_t idx0 = static_cast<size_t>(src_pos);
                    if (idx0 >= clip.samples.size()) break;
                    size_t idx1 = std::min(clip.samples.size() - 1, idx0 + 1);
                    double frac = src_pos - idx0;
                    double val = (1.0 - frac) * clip.samples[idx0] + frac * clip.samples[idx1];
                    float sv = static_cast<float>(val / 32768.0);
                    mix_l[f] += sv * gain_l;
                    mix_r[f] += sv * gain_r;
                }
            };

            if (adpcm_evs.empty()) {
                mix_adpcm_clip(adpcm_clips[0], 0, 0.72f, 32.0f);
            } else {
                for (const auto& ae : adpcm_evs) {
                    if (ae.res_idx < 0 || static_cast<size_t>(ae.res_idx) >= adpcm_clips.size()) continue;
                    size_t s0 = static_cast<size_t>(tick_to_sec(ae.tick) * SAMPLE_RATE);
                    float vscale = (static_cast<float>(std::max(1, ae.vel)) / 63.0f) *
                                   (static_cast<float>(std::max(1, ae.ch_vol)) / 63.0f) * 0.78f;
                    mix_adpcm_clip(adpcm_clips[ae.res_idx], s0, vscale, static_cast<float>(ae.ch_pan));
                }
            }
        }

        // Stereo Early-Reflection / Micro-Room DSP for BGM tracks
        if ((snd.has_loop || has_dsp_fx) && total_frames > 1200) {
            constexpr size_t kDelayL = 582; // ~13.2 ms
            constexpr size_t kDelayR = 869; // ~19.7 ms
            const float kWet = (sf2_inst != nullptr) ? 0.080f : 0.115f;
            float lp_l = 0.0f, lp_r = 0.0f;

            // Pre-warm filter state from end of loop so loop-back reflection is seamless
            if (snd.has_loop && snd.loop_end_frame > snd.loop_start_frame + kDelayR) {
                for (size_t f = snd.loop_end_frame - kDelayR; f < snd.loop_end_frame; ++f) {
                    lp_l += 0.42f * (mix_l[f] - lp_l);
                    lp_r += 0.42f * (mix_r[f] - lp_r);
                }
            }

            std::vector<float> wet_l(total_frames, 0.0f);
            std::vector<float> wet_r(total_frames, 0.0f);
            for (size_t f = 0; f < total_frames; ++f) {
                size_t src_l = (f >= kDelayL) ? (f - kDelayL)
                    : (snd.has_loop && snd.loop_end_frame > kDelayL ? (snd.loop_end_frame - (kDelayL - f)) : 0);
                size_t src_r = (f >= kDelayR) ? (f - kDelayR)
                    : (snd.has_loop && snd.loop_end_frame > kDelayR ? (snd.loop_end_frame - (kDelayR - f)) : 0);
                lp_l += 0.42f * (mix_l[src_l] - lp_l);
                lp_r += 0.42f * (mix_r[src_r] - lp_r);
                // Cross-coupled stereo reflection adds flip-phone MA-5 spaciousness
                wet_l[f] = lp_r * kWet;
                wet_r[f] = lp_l * kWet;
            }
            for (size_t f = 0; f < total_frames; ++f) {
                mix_l[f] += wet_l[f];
                mix_r[f] += wet_r[f];
            }
        }

        // Click-free 64-frame micro-crossfade right before loop_end_frame
        if (snd.has_loop && snd.loop_end_frame > snd.loop_start_frame + 128 && snd.loop_start_frame >= 64) {
            constexpr size_t kXf = 64;
            for (size_t k = 0; k < kXf; ++k) {
                float a = static_cast<float>(k) / static_cast<float>(kXf);
                size_t fe = snd.loop_end_frame - kXf + k;
                size_t fs = snd.loop_start_frame - kXf + k;
                mix_l[fe] = (1.0f - a) * mix_l[fe] + a * mix_l[fs];
                mix_r[fe] = (1.0f - a) * mix_r[fe] + a * mix_r[fs];
            }
        }

        // Convert stereo float mix to interleaved int16 PCM with smooth tanh soft-limiter
        snd.pcm.resize(total_frames * 2);
        auto soft_sat = [is_sf2 = (sf2_inst != nullptr)](float x) -> int16_t {
            // Smooth asymptotic tanh limiter: transparent at normal levels, zero hard-clipping on peaks
            float y = is_sf2 ? std::tanh(x * 1.05f) : std::clamp((x / (1.0f + 0.28f * std::abs(x))) * 1.24f, -1.0f, 1.0f);
            return static_cast<int16_t>(y * 30500.0f);
        };
        for (size_t f = 0; f < total_frames; ++f) {
            snd.pcm[f * 2]     = soft_sat(mix_l[f]);
            snd.pcm[f * 2 + 1] = soft_sat(mix_r[f]);
        }
        snd.synthesized = true;
    }

    void play_port(int port, int sound_id, int volume, Ref presenter_ref, int64_t now_ms) {
        if (port < 0 || port >= NUM_PORTS) return;
        bool need_hi_synth = false;
        bool is_short_se = false;
        uint32_t target_gen = 0;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (sound_id < 0 || static_cast<size_t>(sound_id) >= sounds.size()) return;
            auto& snd_ptr = sounds[static_cast<size_t>(sound_id)];
            target_gen = current_synth_gen;
            if (dev_id != 0 && (!snd_ptr->synthesized || snd_ptr->synth_gen != target_gen)) {
                snd_ptr->synth_queued = true;
                need_hi_synth = true;
                is_short_se = (port != 0 || !snd_ptr->has_loop);
            }
            const MldSound& snd = *snd_ptr;
            PortState& ps = ports[port];
            ps.sound_id = sound_id;
            ps.frame_pos = 0;
            ps.volume = std::clamp(volume, 0, 100);
            ps.playing = true;
            ps.waiting_synth = need_hi_synth && !snd.synthesized;
            ps.loop = (port == 0 && snd.has_loop);
            ps.active_presenter = presenter_ref;
            ps.queued_time_ms = now_ms;
            ps.start_time_ms = ps.waiting_synth ? 0 : now_ms;
            ps.duration_ms = snd.duration_ms;
        }
        if (need_hi_synth) {
            enqueue_synth(sound_id, target_gen, true, is_short_se);
        }
    }

    void stop_port(int port, Ref presenter_ref) {
        if (port < 0 || port >= NUM_PORTS) return;
        std::lock_guard<std::mutex> lk(mtx);
        PortState& ps = ports[port];
        if (ps.active_presenter == presenter_ref) {
            ps.playing = false;
            ps.waiting_synth = false;
            ps.frame_pos = 0;
        }
    }

    void set_port_volume(int port, Ref presenter_ref, int volume) {
        if (port < 0 || port >= NUM_PORTS) return;
        std::lock_guard<std::mutex> lk(mtx);
        PortState& ps = ports[port];
        if (ps.active_presenter == presenter_ref) {
            ps.volume = std::clamp(volume, 0, 100);
        }
    }

    int32_t get_current_time(int port, Ref presenter_ref, int64_t now_ms) {
        if (port < 0 || port >= NUM_PORTS) return 0;
        std::lock_guard<std::mutex> lk(mtx);
        PortState& ps = ports[port];
        if (!ps.playing || ps.active_presenter != presenter_ref) {
            return 0;
        }
        if (ps.waiting_synth) {
            if (now_ms - ps.queued_time_ms >= 5000) {
                ps.playing = false;
                ps.waiting_synth = false;
                return 0;
            }
            return 1;
        }
        if (ps.start_time_ms == 0) {
            ps.start_time_ms = now_ms;
        }
        int64_t elapsed = std::max<int64_t>(1, now_ms - ps.start_time_ms);
        if (!ps.loop && elapsed >= ps.duration_ms) {
            ps.playing = false;
            return 0;
        }
        return static_cast<int32_t>(elapsed);
    }
};

static MldAudioEngine g_audio;

// ============================================================================
// Flip-Phone Softkey Bar, Customizable Keybindings & Pause/Settings Overlay
// ============================================================================
enum BindAction : int {
    ACT_UP = 0,
    ACT_DOWN,
    ACT_LEFT,
    ACT_RIGHT,
    ACT_SELECT,
    ACT_CANCEL,
    ACT_SOFT1,
    ACT_SOFT2,
    ACT_POUND,
    ACT_KEY1,
    ACT_KEY4,
    ACT_TURBO,
    ACT_COUNT
};

static constexpr int PAD_BTN_LT = 100;
static constexpr int PAD_BTN_RT = 101;

struct ActionBinding {
    const char* cfg_id;
    const char* label_zh;
    const char* label_jp;
    const char* label_en;
    int doja_key; // -1 for emulator-only action (e.g. ACT_TURBO)
    SDL_Keycode keys[2];
    int pad_btn;  // SDL_GameControllerButton (-1 == unbound)

    const char* label(UiLang lang) const {
        return ui_tr(lang, label_zh, label_jp, label_en);
    }

    // Live physical state tracking
    bool key_down[2] = {false, false};
    bool pad_down = false;
    bool axis_down = false;
    bool touch_down = false;
    bool effective_down = false;
};

static net::CapcomServiceState g_capcom_local;
static pvp::PvpClientSession g_pvp;

struct HttpConnState {
    std::string url;
    std::string method = "GET";
    std::unordered_map<std::string, std::string> req_headers;
    std::shared_ptr<StreamData> req_stream;
    net::HttpResponse resp;
    bool connected = false;
};

static std::unordered_map<Ref, HttpConnState> g_http_conns;

static uint32_t entropy_mix32() {
    static std::atomic<uint32_t> s_seq{0};
    uint64_t x = 0x9E3779B97F4A7C15ULL * static_cast<uint64_t>(s_seq.fetch_add(1, std::memory_order_relaxed) + 1u);
    try {
        std::random_device rd;
        x ^= static_cast<uint64_t>(rd()) << 32;
        x ^= static_cast<uint64_t>(rd());
    } catch (...) {
    }
    x ^= static_cast<uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    x ^= static_cast<uint64_t>(
        std::chrono::system_clock::now().time_since_epoch().count()) << 13;
#ifdef _WIN32
    x ^= static_cast<uint64_t>(GetCurrentProcessId()) << 21;
#else
    x ^= static_cast<uint64_t>(getpid()) << 21;
#endif
    uintptr_t stack_addr = reinterpret_cast<uintptr_t>(&x);
    x ^= static_cast<uint64_t>(stack_addr);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x = x ^ (x >> 31);
    return static_cast<uint32_t>(x & 0xFFFFFFFFu);
}

static std::string generate_random_uid() {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "NV%06X", entropy_mix32() & 0xFFFFFFu);
    return std::string(buf);
}

static std::string generate_pvp_session_nonce() {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%06X", entropy_mix32() & 0xFFFFFFu);
    return std::string(buf);
}

#pragma pack(push, 1)
struct AutosaveFileHeader {
    char magic[8];
    uint32_t version;
    uint32_t game_kind; // 0 = PoN, 1 = LoN
    int64_t timestamp;
    uint32_t manual_crc_at_save;
    int64_t manual_ts_hint;
    int32_t sina_no;
    int32_t back_menu;
    int32_t map_no;
    int32_t machi_no;
    int32_t now_hp;
    int32_t max_hp;
    int32_t zenny;
    uint32_t payload_size;
    uint32_t payload_crc;
};
#pragma pack(pop)

static uint32_t fnv1a_32(const uint8_t* data, size_t len) {
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint32_t>(data[i]);
        h *= 0x01000193u;
    }
    return h;
}

static int32_t read_be32(const uint8_t* p) {
    uint32_t u = (static_cast<uint32_t>(p[0]) << 24) |
                 (static_cast<uint32_t>(p[1]) << 16) |
                 (static_cast<uint32_t>(p[2]) << 8) |
                 static_cast<uint32_t>(p[3]);
    return static_cast<int32_t>(u);
}

static int64_t file_mtime_unix_sec(const std::string& path) {
    if (path.empty()) return 0;
    std::error_code ec;
    auto ftime = std::filesystem::last_write_time(path, ec);
    if (ec) return 0;
    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now()
    );
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count());
}

static std::string format_save_timestamp(int64_t ts) {
    if (ts <= 0) return "--:--";
    std::time_t tt = static_cast<std::time_t>(ts);
    std::tm tm_buf{};
#ifdef _WIN32
    std::tm* lt = std::localtime(&tt);
    if (!lt) return "--:--";
    tm_buf = *lt;
#else
    if (!localtime_r(&tt, &tm_buf)) return "--:--";
#endif
    char out[32];
    std::snprintf(out, sizeof(out), "%02d-%02d %02d:%02d",
                  tm_buf.tm_mon + 1, tm_buf.tm_mday, tm_buf.tm_hour, tm_buf.tm_min);
    return std::string(out);
}

static bool parse_raw_save_payload(const uint8_t* payload, size_t len, bool is_lon, SaveSlotSummary& out) {
    const size_t need = is_lon ? (548u * 4u) : (437u * 4u);
    if (!payload || len < need) return false;
    int32_t max_hp = read_be32(payload + 3 * 4);
    if (max_hp <= 0) return false;
    out.exists = true;
    out.map_no = read_be32(payload + 0 * 4);
    out.max_hp = max_hp;
    out.now_hp = read_be32(payload + 4 * 4);
    out.zenny = read_be32(payload + 5 * 4);
    out.back_menu = read_be32(payload + 16 * 4);
    const size_t machi_idx = is_lon ? 443u : 354u;
    const size_t sina_idx = is_lon ? 444u : 355u;
    out.machi_no = read_be32(payload + machi_idx * 4);
    out.sina_no = read_be32(payload + sina_idx * 4);
    return true;
}

struct FpsOverlayTracker {
    using Clock = std::chrono::steady_clock;
    Clock::time_point window_start{};
    Clock::time_point last_tick_tp{};
    bool has_window = false;
    bool has_last_tick = false;
    int present_count = 0;
    int logic_count = 0;
    double max_tick_ms = 0.0;
    double cur_display_fps = 0.0;
    double cur_logic_hz = 0.0;
    double cur_max_tick_ms = 0.0;
    uint32_t text_gen = 0;
    std::string cached_text;
    uint32_t cached_color = 0xFF88FFAAu;

    void reset() {
        has_window = false;
        has_last_tick = false;
        present_count = 0;
        logic_count = 0;
        max_tick_ms = 0.0;
        cur_display_fps = 0.0;
        cur_logic_hz = 0.0;
        cur_max_tick_ms = 0.0;
        cached_text.clear();
        cached_color = 0xFF88FFAAu;
        ++text_gen;
    }

    void pause_break() {
        has_window = false;
        has_last_tick = false;
        present_count = 0;
        logic_count = 0;
        max_tick_ms = 0.0;
    }

    void on_logic_tick(Clock::time_point now) {
        if (!has_window) {
            window_start = now;
            has_window = true;
        }
        if (has_last_tick) {
            double dt_ms = std::chrono::duration<double, std::milli>(now - last_tick_tp).count();
            if (dt_ms > max_tick_ms) max_tick_ms = dt_ms;
        }
        last_tick_tp = now;
        has_last_tick = true;
        ++logic_count;
    }

    void on_present(Clock::time_point now, bool high_fps_mode) {
        if (!has_window) {
            window_start = now;
            has_window = true;
        }
        ++present_count;
        double elapsed_ms = std::chrono::duration<double, std::milli>(now - window_start).count();
        if (elapsed_ms >= 250.0) {
            double sec = elapsed_ms / 1000.0;
            cur_display_fps = static_cast<double>(present_count) / sec;
            cur_logic_hz = static_cast<double>(logic_count) / sec;
            cur_max_tick_ms = max_tick_ms;
            window_start = now;
            present_count = 0;
            logic_count = 0;
            max_tick_ms = 0.0;

            int disp_i = static_cast<int>(std::lround(cur_display_fps));
            int logic_i = static_cast<int>(std::lround(cur_logic_hz));
            int max_i = static_cast<int>(std::lround(cur_max_tick_ms));
            char buf[48];
            if (max_i > 0) {
                std::snprintf(buf, sizeof(buf), "%dFPS %dHz %dms", disp_i, logic_i, max_i);
            } else {
                std::snprintf(buf, sizeof(buf), "%dFPS %dHz", disp_i, logic_i);
            }
            double target_fps = high_fps_mode ? 60.0 : 16.0;
            uint32_t col = 0xFF88FFAAu;
            if (cur_display_fps < target_fps * 0.70 || cur_max_tick_ms >= 95.0) {
                col = 0xFFFF7070u;
            } else if (cur_display_fps < target_fps * 0.88 || cur_max_tick_ms >= 75.0) {
                col = 0xFFFFD866u;
            }
            if (cached_text != buf || cached_color != col) {
                cached_text = buf;
                cached_color = col;
                ++text_gen;
            }
        }
    }

    const std::string& display_text() const {
        static const std::string kWarmup = "--FPS --Hz";
        return cached_text.empty() ? kWarmup : cached_text;
    }
};

struct UiInputManager {
    std::string config_path = "controls.cfg";
    std::string asset_dir;
    std::string data_dir;
    bool show_softkey_bar = true;
    bool high_fps_mode = true; // true = 60 FPS (Interp or GBA-Feel), false = 15 FPS original flip-phone rate
    bool gba_feel_mode = false; // true (with high_fps_mode) = Mode B: 60 Hz GBA-Feel sub-tick mode
    bool show_fps_overlay = false;
    bool hd_font_mode = true;  // true = native window-resolution HD smooth font (default), false = 12px pixel font
    std::string hd_font_name;
    std::string pixel_font_name;
    bool audio_use_sf2 = true; // true = GM SoundFont wavetable (default when .sf2 available), false = Yamaha MA-5 FM
    std::string soundfont_name;
    bool has_cfg_audio_synth = false;
    bool is_fullscreen = false;
    std::string soft_label_left;
    std::string soft_label_right;

    // Network & PvP settings (persisted in controls.cfg, overridable via CLI)
    bool online_mode = false;
    std::string server_url = "127.0.0.1:8765";
    std::string player_uid = generate_random_uid();
    std::string pvp_session_nonce = generate_pvp_session_nonce();
    std::string player_name = "ROCKMAN";

    std::string effective_pvp_uid() const {
        return cli_player_uid.empty() ? (player_uid + "-" + pvp_session_nonce) : cli_player_uid;
    }
    bool pvp_bo3_mode = false;
    bool is_lon_game = false;
    bool is_en_rom = false;
    int pvp_menu_choice = 0; // 0 = Create Room, 1 = Join Room

    bool has_cli_net_override = false;
    bool cli_online_mode = false;
    bool has_cli_fps_override = false;
    bool cli_high_fps_mode = true;
    bool has_cli_gba_feel = false;
    bool cli_gba_feel = false;
    bool has_cli_show_fps = false;
    bool cli_show_fps = false;
    bool has_cli_font_mode = false;
    bool cli_hd_font_mode = true;
    bool has_cli_pvp_bo3 = false;
    bool cli_pvp_bo3 = false;
    loc::LangMode lang_mode = loc::LangMode::Auto;
    bool has_cli_lang_override = false;
    loc::LangMode cli_lang_mode = loc::LangMode::Auto;
    std::string cli_translation_path;
    std::string exe_base_dir;
    std::string cli_server_url;
    std::string cli_player_uid;
    std::string cli_player_name;
    std::string custom_sav_path;
    int cli_pvp_mode = 0;         // 0 = none, 1 = create, 2 = join
    uint32_t cli_pvp_room_id = 0;
    int cli_pvp_join_retries = 0;

    AssistConfig assist_cfg;
    AssistConfig cli_assist_cfg;
    bool has_cli_assist_buster = false;
    bool has_cli_assist_damage = false;
    bool has_cli_assist_encounter = false;
    bool has_cli_assist_wild_boss = false;
    bool has_cli_assist_show_ex_boss = false;
    bool has_cli_assist_ex_boss_tier = false;
    bool has_cli_assist_zenny = false;
    bool has_cli_assist_run_speed = false;
    bool has_cli_assist_auto_full_hp = false;
    bool has_cli_assist_always_escape = false;
    bool has_cli_assist_custom_gauge = false;
    bool has_cli_assist_drop_rank = false;
    bool assist_hold_down = false;
    AssistHudStatus assist_hud;

    std::string toast_text;
    int toast_frames = 0;
    bool auto_save_enabled = true;
    uint64_t autosave_badge_until_ms = 0;

    int64_t paused_duration_ms = 0;
    int64_t turbo_bonus_ms = 0;

    ActionBinding binds[ACT_COUNT];
    TouchOverlayController touch;
    std::vector<SDL_GameController*> controllers;
    uint32_t display_buf[240 * 260] = {0};
    int hd_scale = 3;
    std::vector<uint32_t> display_buf_hd;
    std::vector<uint32_t> uploaded_hd;
    bool uploaded_pix_valid = false;
    uint64_t uploaded_scene_sig = 0;
    std::chrono::steady_clock::time_point last_present_tp = std::chrono::steady_clock::now();
    uint64_t total_presents = 0;
    FpsOverlayTracker fps_tracker;

    UiInputManager() {
        reset_defaults();
    }

    UiLang effective_ui_lang() const {
        if (is_en_rom) return UiLang::En;
        if (lang_mode == loc::LangMode::Zh) return UiLang::Zh;
        if (lang_mode == loc::LangMode::Orig) return UiLang::Jp;
        return g_loc.is_enabled() ? UiLang::Zh : UiLang::Jp;
    }

    const char* tr(const char* zh, const char* jp, const char* en) const {
        return ui_tr(effective_ui_lang(), zh, jp, en);
    }

    void reset_defaults() {
        binds[ACT_UP]     = {"up",     "上移",     "上",       "Up",       0x11, {SDLK_UP,    SDLK_w},        SDL_CONTROLLER_BUTTON_DPAD_UP};
        binds[ACT_DOWN]   = {"down",   "下移",     "下",       "Down",     0x13, {SDLK_DOWN,  SDLK_s},        SDL_CONTROLLER_BUTTON_DPAD_DOWN};
        binds[ACT_LEFT]   = {"left",   "左移",     "左",       "Left",     0x10, {SDLK_LEFT,  SDLK_a},        SDL_CONTROLLER_BUTTON_DPAD_LEFT};
        binds[ACT_RIGHT]  = {"right",  "右移",     "右",       "Right",    0x12, {SDLK_RIGHT, SDLK_d},        SDL_CONTROLLER_BUTTON_DPAD_RIGHT};
        binds[ACT_SELECT] = {"select", "决定/A",   "決定/A",   "OK/A",     0x14, {SDLK_z,     SDLK_j},        SDL_CONTROLLER_BUTTON_A};
        binds[ACT_CANCEL] = {"cancel", "取消/B",   "戻る/B",   "Cancel/B", 0x0A, {SDLK_x,     SDLK_k},        SDL_CONTROLLER_BUTTON_B};
        binds[ACT_SOFT1]  = {"soft1",  "左软键/L", "左ソフト", "Soft1/L",  0x15, {SDLK_q,     SDLK_u},        SDL_CONTROLLER_BUTTON_LEFTSHOULDER};
        binds[ACT_SOFT2]  = {"soft2",  "右软键/R", "右ソフト", "Soft2/R",  0x16, {SDLK_e,     SDLK_i},        SDL_CONTROLLER_BUTTON_RIGHTSHOULDER};
        binds[ACT_POUND]  = {"pound",  "井号/#",   "#キー",    "Pound/#",  0x0B, {SDLK_c,     SDLK_l},        SDL_CONTROLLER_BUTTON_X};
        binds[ACT_KEY1]   = {"key1",   "上翻页/1", "頁上/1",   "PgUp/1",   0x01, {SDLK_1,     SDLK_PAGEUP},   PAD_BTN_LT};
        binds[ACT_KEY4]   = {"key4",   "下翻页/4", "頁下/4",   "PgDn/4",   0x04, {SDLK_4,     SDLK_PAGEDOWN}, PAD_BTN_RT};
        binds[ACT_TURBO]  = {"turbo",  "按住倍速", "倍速",     "Turbo",    -1,   {SDLK_TAB,   SDLK_BACKQUOTE}, SDL_CONTROLLER_BUTTON_Y};
    }

    void clear_held_states() {
        assist_hold_down = false;
        for (int i = 0; i < ACT_COUNT; ++i) {
            binds[i].key_down[0] = false;
            binds[i].key_down[1] = false;
            binds[i].pad_down = false;
            binds[i].axis_down = false;
            binds[i].touch_down = false;
            binds[i].effective_down = false;
        }
        touch.clear_all_fingers();
    }

    bool is_turbo_held() const {
        return binds[ACT_TURBO].effective_down;
    }

    bool is_keycode_bound(SDL_Keycode k) const {
        if (k == SDLK_UNKNOWN) return false;
        for (int i = 0; i < ACT_COUNT; ++i) {
            if (binds[i].keys[0] == k || binds[i].keys[1] == k) return true;
        }
        return false;
    }

    static std::string trim(const std::string& s) {
        size_t a = 0;
        while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
        size_t b = s.size();
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
        return s.substr(a, b - a);
    }

    static SDL_Keycode parse_key_str(const std::string& v) {
        if (v.empty() || v == "None" || v == "none") return SDLK_UNKNOWN;
        return SDL_GetKeyFromName(v.c_str());
    }

    static std::string format_key_cfg(SDL_Keycode k) {
        if (k == SDLK_UNKNOWN) return "None";
        const char* nm = SDL_GetKeyName(k);
        return (nm && nm[0]) ? std::string(nm) : "None";
    }

    static int parse_pad_str(const std::string& v) {
        if (v.empty() || v == "None" || v == "none") return SDL_CONTROLLER_BUTTON_INVALID;
        if (v == "lefttrigger"  || v == "LT" || v == "lt" || v == "L2" || v == "l2") return PAD_BTN_LT;
        if (v == "righttrigger" || v == "RT" || v == "rt" || v == "R2" || v == "r2") return PAD_BTN_RT;
        return static_cast<int>(SDL_GameControllerGetButtonFromString(v.c_str()));
    }

    static std::string format_pad_cfg(int btn) {
        if (btn < 0) return "None";
        if (btn == PAD_BTN_LT) return "lefttrigger";
        if (btn == PAD_BTN_RT) return "righttrigger";
        const char* nm = SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(btn));
        return (nm && nm[0]) ? std::string(nm) : "None";
    }

    static std::string short_key_name(SDL_Keycode k) {
        if (k == SDLK_UNKNOWN) return "---";
        switch (k) {
            case SDLK_RETURN: case SDLK_KP_ENTER: return "Enter";
            case SDLK_SPACE:     return "Space";
            case SDLK_BACKSPACE: return "Bksp";
            case SDLK_TAB:       return "Tab";
            case SDLK_LSHIFT:    return "LShf";
            case SDLK_RSHIFT:    return "RShf";
            case SDLK_LCTRL:     return "LCtl";
            case SDLK_RCTRL:     return "RCtl";
            case SDLK_LALT:      return "LAlt";
            case SDLK_RALT:      return "RAlt";
            case SDLK_BACKQUOTE: return "`";
            case SDLK_PAGEUP:    return "PgUp";
            case SDLK_PAGEDOWN:  return "PgDn";
            case SDLK_HOME:      return "Home";
            case SDLK_END:       return "End";
            case SDLK_UP:        return "Up";
            case SDLK_DOWN:      return "Down";
            case SDLK_LEFT:      return "Left";
            case SDLK_RIGHT:     return "Right";
            default: break;
        }
        const char* nm = SDL_GetKeyName(k);
        if (!nm || !nm[0]) return "?";
        std::string s(nm);
        if (s.rfind("Keypad ", 0) == 0) {
            s = "KP" + s.substr(7);
        }
        if (s.size() > 6) s.resize(6);
        return s;
    }

    static std::string short_pad_name(int btn) {
        switch (btn) {
            case SDL_CONTROLLER_BUTTON_A:             return "PadA";
            case SDL_CONTROLLER_BUTTON_B:             return "PadB";
            case SDL_CONTROLLER_BUTTON_X:             return "PadX";
            case SDL_CONTROLLER_BUTTON_Y:             return "PadY";
            case SDL_CONTROLLER_BUTTON_BACK:          return "Back";
            case SDL_CONTROLLER_BUTTON_START:         return "Start";
            case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:  return "LB";
            case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "RB";
            case SDL_CONTROLLER_BUTTON_LEFTSTICK:     return "L3";
            case SDL_CONTROLLER_BUTTON_RIGHTSTICK:    return "R3";
            case SDL_CONTROLLER_BUTTON_DPAD_UP:       return "DpUp";
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:     return "DpDn";
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT:     return "DpLt";
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:    return "DpRt";
            case PAD_BTN_LT:                          return "LT";
            case PAD_BTN_RT:                          return "RT";
            default: return "---";
        }
    }

    std::string primary_soft_key_label(int act_idx) const {
        if (binds[act_idx].keys[0] != SDLK_UNKNOWN) return short_key_name(binds[act_idx].keys[0]);
        if (binds[act_idx].keys[1] != SDLK_UNKNOWN) return short_key_name(binds[act_idx].keys[1]);
        if (binds[act_idx].pad_btn >= 0) return short_pad_name(binds[act_idx].pad_btn);
        return "-";
    }

    static std::string format_lang_cfg(loc::LangMode m) {
        if (m == loc::LangMode::Zh) return "zh";
        if (m == loc::LangMode::Orig) return "orig";
        return "auto";
    }

    static loc::LangMode parse_lang_cfg(const std::string& val) {
        std::string low;
        low.reserve(val.size());
        for (char c : val) {
            if (c >= 'A' && c <= 'Z') low.push_back(static_cast<char>(c - 'A' + 'a'));
            else low.push_back(c);
        }
        if (low == "zh" || low == "cn" || low == "chinese") return loc::LangMode::Zh;
        if (low == "orig" || low == "original" || low == "jp" || low == "en") return loc::LangMode::Orig;
        return loc::LangMode::Auto;
    }

    void discover_and_load_translation() {
        if (is_en_rom) {
            g_loc.unload();
            return;
        }
        std::error_code ec;
        std::vector<std::string> candidates;
        if (!cli_translation_path.empty()) {
            candidates.push_back(resolve_runtime_path(cli_translation_path, exe_base_dir));
        } else {
            const char* fname = is_lon_game ? "lon_zh.json" : "pon_zh.json";
            if (!asset_dir.empty()) {
                candidates.push_back((std::filesystem::path(asset_dir) / "translations" / fname).string());
                candidates.push_back((std::filesystem::path(asset_dir) / "assets" / "translations" / fname).string());
            }
            if (!exe_base_dir.empty()) {
                candidates.push_back((std::filesystem::path(exe_base_dir) / "assets" / "translations" / fname).string());
            }
            candidates.push_back((std::filesystem::path("assets") / "translations" / fname).string());
        }
        for (const auto& p : candidates) {
            if (std::filesystem::is_regular_file(p, ec)) {
                g_loc.load_json_file(p);
                g_loc.set_lang_mode(lang_mode);
                return;
            }
        }
        if (!candidates.empty()) {
            g_loc.set_configured_path(candidates.back());
        }
        g_loc.set_lang_mode(lang_mode);
    }

    void apply_cli_overrides() {
        if (has_cli_net_override) {
            online_mode = cli_online_mode;
            if (!cli_server_url.empty()) server_url = cli_server_url;
        }
        if (has_cli_fps_override) {
            high_fps_mode = cli_high_fps_mode;
            if (!high_fps_mode) gba_feel_mode = false;
        }
        if (has_cli_gba_feel) {
            gba_feel_mode = cli_gba_feel;
            if (gba_feel_mode) high_fps_mode = true;
        }
        if (has_cli_show_fps) {
            show_fps_overlay = cli_show_fps;
        }
        if (has_cli_font_mode) {
            hd_font_mode = cli_hd_font_mode;
        }
        if (g_ft.initialized) {
            if (g_ft.cli_hd_font_path.empty() && !hd_font_name.empty()) {
                g_ft.select_font_by_name(true, hd_font_name);
            }
            if (g_ft.cli_pixel_font_path.empty() && !pixel_font_name.empty()) {
                g_ft.select_font_by_name(false, pixel_font_name);
            }
        }
        if (g_audio.sf2_initialized) {
            if (has_cfg_audio_synth) {
                g_audio.select_synth_from_config(audio_use_sf2, soundfont_name);
            }
            g_audio.apply_cli_synth_override();
        }
        if (has_cli_pvp_bo3) {
            pvp_bo3_mode = cli_pvp_bo3;
        }
        if (!is_en_rom && has_cli_lang_override) {
            lang_mode = cli_lang_mode;
        }
        g_loc.set_lang_mode(is_en_rom ? loc::LangMode::Orig : lang_mode);
        if (!cli_player_uid.empty()) player_uid = cli_player_uid;
        if (!cli_player_name.empty()) player_name = cli_player_name;
        g_pvp.set_preferred_format(pvp_bo3_mode ? pvp::PVP_FORMAT_TRIPLE : pvp::PVP_FORMAT_SINGLE);

        if (has_cli_assist_buster) assist_cfg.buster_mult = cli_assist_cfg.buster_mult;
        if (has_cli_assist_damage) assist_cfg.damage_taken_pct = cli_assist_cfg.damage_taken_pct;
        if (has_cli_assist_encounter) assist_cfg.encounter_rate_pct = cli_assist_cfg.encounter_rate_pct;
        if (has_cli_assist_wild_boss) assist_cfg.wild_boss_only = cli_assist_cfg.wild_boss_only;
        if (has_cli_assist_show_ex_boss) assist_cfg.show_ex_boss = cli_assist_cfg.show_ex_boss;
        if (has_cli_assist_ex_boss_tier) assist_cfg.ex_boss_tier = cli_assist_cfg.ex_boss_tier;
        if (has_cli_assist_zenny) assist_cfg.zenny_rate_pct = cli_assist_cfg.zenny_rate_pct;
        if (has_cli_assist_run_speed) assist_cfg.run_speed_pct = cli_assist_cfg.run_speed_pct;
        if (has_cli_assist_auto_full_hp) assist_cfg.auto_full_hp = cli_assist_cfg.auto_full_hp;
        if (has_cli_assist_always_escape) assist_cfg.always_escape = cli_assist_cfg.always_escape;
        if (has_cli_assist_custom_gauge) assist_cfg.custom_gauge_pct = cli_assist_cfg.custom_gauge_pct;
        if (has_cli_assist_drop_rank) assist_cfg.drop_rank_mode = cli_assist_cfg.drop_rank_mode;
        assist_cfg.sanitize();
    }

    void load_config() {
        std::ifstream f(config_path);
        if (!f) {
            apply_cli_overrides();
            return;
        }
        bool seen_key[ACT_COUNT][2] = {};
        bool seen_pad[ACT_COUNT] = {};
        std::string line;
        while (std::getline(f, line)) {
            std::string s = trim(line);
            if (s.empty() || s[0] == '#') continue;
            auto eq = s.find('=');
            if (eq == std::string::npos) continue;
            std::string key = trim(s.substr(0, eq));
            std::string val = trim(s.substr(eq + 1));

            if (key == "master_volume") {
                std::lock_guard<std::mutex> lk(g_audio.mtx);
                g_audio.master_volume = std::clamp(std::atoi(val.c_str()), 0, 100);
            } else if (key == "muted") {
                std::lock_guard<std::mutex> lk(g_audio.mtx);
                g_audio.muted = (std::atoi(val.c_str()) != 0);
            } else if (key == "show_softkey_bar") {
                show_softkey_bar = (std::atoi(val.c_str()) != 0);
            } else if (key == "high_fps_mode") {
                int v = std::atoi(val.c_str());
                high_fps_mode = (v != 0);
                gba_feel_mode = (v >= 2);
            } else if (key == "gba_feel_mode") {
                gba_feel_mode = (std::atoi(val.c_str()) != 0);
                if (gba_feel_mode) high_fps_mode = true;
            } else if (key == "show_fps_overlay") {
                show_fps_overlay = (std::atoi(val.c_str()) != 0);
            } else if (key == "hd_font_mode") {
                hd_font_mode = (std::atoi(val.c_str()) != 0);
            } else if (key == "hd_font" && !val.empty()) {
                hd_font_name = val;
            } else if (key == "pixel_font" && !val.empty()) {
                pixel_font_name = val;
            } else if (key == "audio_synth" && !val.empty()) {
                std::string lv = to_lower_ascii(val);
                audio_use_sf2 = !(lv == "fm" || lv == "ymu" || lv == "0");
                has_cfg_audio_synth = true;
            } else if (key == "soundfont" && !val.empty()) {
                soundfont_name = val;
                has_cfg_audio_synth = true;
            } else if (key == "online_mode") {
                online_mode = (std::atoi(val.c_str()) != 0);
            } else if (key == "server_url" && !val.empty()) {
                server_url = val;
            } else if (key == "player_uid" && !val.empty()) {
                player_uid = val;
            } else if (key == "player_name" && !val.empty()) {
                player_name = val;
            } else if (key == "pvp_bo3_mode") {
                pvp_bo3_mode = (std::atoi(val.c_str()) != 0);
            } else if (key == "language_mode") {
                lang_mode = parse_lang_cfg(val);
            } else if (key == "assist_master") {
                assist_cfg.master_enabled = (std::atoi(val.c_str()) != 0);
            } else if (key == "assist_hotkey_mode") {
                assist_cfg.hotkey_mode = std::atoi(val.c_str());
            } else if (key == "assist_buster_mult") {
                assist_cfg.buster_mult = std::atoi(val.c_str());
            } else if (key == "assist_last_buster_mult") {
                assist_cfg.last_nonzero_buster_mult = std::atoi(val.c_str());
            } else if (key == "assist_damage_pct") {
                assist_cfg.damage_taken_pct = std::atoi(val.c_str());
            } else if (key == "assist_encounter_pct") {
                assist_cfg.encounter_rate_pct = std::atoi(val.c_str());
            } else if (key == "assist_wild_boss_only") {
                assist_cfg.wild_boss_only = (std::atoi(val.c_str()) != 0);
            } else if (key == "assist_show_ex_boss") {
                assist_cfg.show_ex_boss = std::atoi(val.c_str());
            } else if (key == "assist_ex_boss_tier") {
                assist_cfg.ex_boss_tier = std::atoi(val.c_str());
            } else if (key == "assist_zenny_pct") {
                assist_cfg.zenny_rate_pct = std::atoi(val.c_str());
            } else if (key == "assist_run_speed_pct") {
                assist_cfg.run_speed_pct = std::atoi(val.c_str());
            } else if (key == "assist_auto_full_hp") {
                assist_cfg.auto_full_hp = (std::atoi(val.c_str()) != 0);
            } else if (key == "assist_always_escape") {
                assist_cfg.always_escape = (std::atoi(val.c_str()) != 0);
            } else if (key == "assist_custom_gauge_pct") {
                assist_cfg.custom_gauge_pct = std::atoi(val.c_str());
            } else if (key == "assist_drop_rank_mode") {
                assist_cfg.drop_rank_mode = std::atoi(val.c_str());
            } else if (key == "assist_show_hud") {
                assist_cfg.show_assist_hud = (std::atoi(val.c_str()) != 0);
            } else if (key == "auto_save_enabled") {
                auto_save_enabled = (std::atoi(val.c_str()) != 0);
            } else if (touch.parse_config_line(key, val)) {
                // Touch layout / opacity parsed
            } else {
                for (int i = 0; i < ACT_COUNT; ++i) {
                    std::string pfx = std::string(binds[i].cfg_id) + "_";
                    if (key == pfx + "key1") { binds[i].keys[0] = parse_key_str(val); seen_key[i][0] = true; }
                    else if (key == pfx + "key2") { binds[i].keys[1] = parse_key_str(val); seen_key[i][1] = true; }
                    else if (key == pfx + "pad")  { binds[i].pad_btn = parse_pad_str(val); seen_pad[i] = true; }
                }
            }
        }
        // Ensure older configs without newly-added actions don't collide with explicit user bindings
        for (int i = 0; i < ACT_COUNT; ++i) {
            for (int s = 0; s < 2; ++s) {
                if (seen_key[i][s] && binds[i].keys[s] != SDLK_UNKNOWN) {
                    for (int j = 0; j < ACT_COUNT; ++j) {
                        for (int t = 0; t < 2; ++t) {
                            if ((j != i || t != s) && !seen_key[j][t] && binds[j].keys[t] == binds[i].keys[s]) {
                                binds[j].keys[t] = SDLK_UNKNOWN;
                            }
                        }
                    }
                }
            }
            if (seen_pad[i] && binds[i].pad_btn >= 0) {
                for (int j = 0; j < ACT_COUNT; ++j) {
                    if (j != i && !seen_pad[j] && binds[j].pad_btn == binds[i].pad_btn) {
                        binds[j].pad_btn = SDL_CONTROLLER_BUTTON_INVALID;
                    }
                }
            }
        }
        apply_cli_overrides();
    }

    void save_config() const {
        int master_vol = 100;
        bool is_muted = false;
        {
            std::lock_guard<std::mutex> lk(g_audio.mtx);
            master_vol = g_audio.master_volume;
            is_muted = g_audio.muted;
        }

        std::ostringstream out;
        out << "# rmexe-mobile-recomp keybindings, frame rate, network & emulator settings\n";
        out << "master_volume=" << master_vol << "\n";
        out << "muted=" << (is_muted ? 1 : 0) << "\n";
        int cfg_fps_val = !high_fps_mode ? 0 : (gba_feel_mode ? 2 : 1);
        out << "high_fps_mode=" << cfg_fps_val << "\n";
        out << "show_fps_overlay=" << (show_fps_overlay ? 1 : 0) << "\n";
        out << "hd_font_mode=" << (hd_font_mode ? 1 : 0) << "\n";
        if (!hd_font_name.empty()) out << "hd_font=" << hd_font_name << "\n";
        if (!pixel_font_name.empty()) out << "pixel_font=" << pixel_font_name << "\n";
        out << "audio_synth=" << (audio_use_sf2 ? "sf2" : "fm") << "\n";
        if (!soundfont_name.empty()) out << "soundfont=" << soundfont_name << "\n";
        out << "show_softkey_bar=" << (show_softkey_bar ? 1 : 0) << "\n";
        out << "online_mode=" << (online_mode ? 1 : 0) << "\n";
        out << "server_url=" << server_url << "\n";
        out << "player_uid=" << player_uid << "\n";
        out << "player_name=" << player_name << "\n";
        out << "pvp_bo3_mode=" << (pvp_bo3_mode ? 1 : 0) << "\n";
        out << "language_mode=" << format_lang_cfg(lang_mode) << "\n";
        out << "assist_master=" << (assist_cfg.master_enabled ? 1 : 0) << "\n";
        out << "assist_hotkey_mode=" << assist_cfg.hotkey_mode << "\n";
        out << "assist_buster_mult=" << assist_cfg.buster_mult << "\n";
        out << "assist_last_buster_mult=" << assist_cfg.last_nonzero_buster_mult << "\n";
        out << "assist_damage_pct=" << assist_cfg.damage_taken_pct << "\n";
        out << "assist_encounter_pct=" << assist_cfg.encounter_rate_pct << "\n";
        out << "assist_wild_boss_only=" << (assist_cfg.wild_boss_only ? 1 : 0) << "\n";
        out << "assist_show_ex_boss=" << assist_cfg.show_ex_boss << "\n";
        out << "assist_ex_boss_tier=" << assist_cfg.ex_boss_tier << "\n";
        out << "assist_zenny_pct=" << assist_cfg.zenny_rate_pct << "\n";
        out << "assist_run_speed_pct=" << assist_cfg.run_speed_pct << "\n";
        out << "assist_auto_full_hp=" << (assist_cfg.auto_full_hp ? 1 : 0) << "\n";
        out << "assist_always_escape=" << (assist_cfg.always_escape ? 1 : 0) << "\n";
        out << "assist_custom_gauge_pct=" << assist_cfg.custom_gauge_pct << "\n";
        out << "assist_drop_rank_mode=" << assist_cfg.drop_rank_mode << "\n";
        out << "assist_show_hud=" << (assist_cfg.show_assist_hud ? 1 : 0) << "\n";
        out << "auto_save_enabled=" << (auto_save_enabled ? 1 : 0) << "\n";
        touch.serialize_config(out);
        out << "\n";
        for (int i = 0; i < ACT_COUNT; ++i) {
            out << binds[i].cfg_id << "_key1=" << format_key_cfg(binds[i].keys[0]) << "\n";
            out << binds[i].cfg_id << "_key2=" << format_key_cfg(binds[i].keys[1]) << "\n";
            out << binds[i].cfg_id << "_pad="  << format_pad_cfg(binds[i].pad_btn) << "\n";
        }

        const std::string data = out.str();
        const std::string tmp_path = config_path + ".tmp";
        {
            std::ofstream f(tmp_path, std::ios::binary | std::ios::trunc);
            if (!f) return;
            f.write(data.data(), static_cast<std::streamsize>(data.size()));
            if (!f.good()) {
                std::remove(tmp_path.c_str());
                return;
            }
        }
        std::error_code ec;
        std::filesystem::rename(tmp_path, config_path, ec);
        if (ec) {
            std::ofstream f(config_path, std::ios::binary | std::ios::trunc);
            if (f) f.write(data.data(), static_cast<std::streamsize>(data.size()));
            std::remove(tmp_path.c_str());
        }
    }

    void open_controllers() {
        close_controllers();
        int n = SDL_NumJoysticks();
        for (int i = 0; i < n; ++i) {
            if (SDL_IsGameController(i)) {
                SDL_GameController* gc = SDL_GameControllerOpen(i);
                if (gc) controllers.push_back(gc);
            }
        }
    }

    void close_controllers() {
        for (SDL_GameController* gc : controllers) {
            if (gc) SDL_GameControllerClose(gc);
        }
        controllers.clear();
    }

    void show_toast(const std::string& msg, int frames = 90) {
        toast_text = msg;
        toast_frames = frames;
    }

    static void fill_rect_alpha(uint32_t* buf, int bw, int bh, int rx, int ry, int rw, int rh, uint32_t argb) {
        uint32_t a = (argb >> 24) & 0xFF;
        if (a == 0) return;
        uint32_t sr = (argb >> 16) & 0xFF;
        uint32_t sg = (argb >> 8) & 0xFF;
        uint32_t sb = argb & 0xFF;
        int x0 = std::max(0, rx), x1 = std::min(bw, rx + rw);
        int y0 = std::max(0, ry), y1 = std::min(bh, ry + rh);
        for (int y = y0; y < y1; ++y) {
            for (int x = x0; x < x1; ++x) {
                if (a >= 255) {
                    buf[y * bw + x] = 0xFF000000u | (sr << 16) | (sg << 8) | sb;
                } else {
                    uint32_t dst = buf[y * bw + x];
                    uint32_t dr = (dst >> 16) & 0xFF;
                    uint32_t dg = (dst >> 8) & 0xFF;
                    uint32_t db = dst & 0xFF;
                    uint32_t nr = (sr * a + dr * (255 - a)) / 255;
                    uint32_t ng = (sg * a + dg * (255 - a)) / 255;
                    uint32_t nb = (sb * a + db * (255 - a)) / 255;
                    buf[y * bw + x] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
                }
            }
        }
    }

    static void draw_rect_border(uint32_t* buf, int bw, int bh, int rx, int ry, int rw, int rh, uint32_t argb) {
        fill_rect_alpha(buf, bw, bh, rx, ry, rw, 1, argb);
        fill_rect_alpha(buf, bw, bh, rx, ry + rh - 1, rw, 1, argb);
        fill_rect_alpha(buf, bw, bh, rx, ry, 1, rh, argb);
        fill_rect_alpha(buf, bw, bh, rx + rw - 1, ry, 1, rh, argb);
    }

    int measure_ui_text(const std::string& utf8) const {
        auto cps = utf8_to_codepoints(utf8);
        int w = 0;
        for (uint32_t cp : cps) {
            if (hd_font_mode) {
                w += default_doja_char_width(cp);
            } else if (const auto* gl = g_ft.get_glyph(cp)) {
                w += gl->adv_x;
            } else {
                w += default_doja_char_width(cp);
            }
        }
        return w;
    }

    static void render_glyphs_to_buf(uint32_t* buf, int bw, int bh,
                                     const std::string& utf8, int pen_x, int baseline_y,
                                     uint32_t color, bool is_pm, int hd_scale,
                                     uint8_t* dirty_rows_240 = nullptr, bool* any_dirty_out = nullptr) {
        if (!buf || bw <= 0 || bh <= 0) return;
        auto cps = utf8_to_codepoints(utf8);
        uint32_t a_col = (color >> 24) & 0xFFu;
        if (a_col == 0) a_col = 255u;
        uint8_t sr = static_cast<uint8_t>((color >> 16) & 0xFFu);
        uint8_t sg = static_cast<uint8_t>((color >> 8) & 0xFFu);
        uint8_t sb = static_cast<uint8_t>(color & 0xFFu);
        int box_scale = std::max(1, hd_scale);

        for (uint32_t cp : cps) {
            const StbFontEngine::CachedGlyph* gl = (hd_scale >= 2)
                ? g_ft.get_hd_glyph(cp, hd_scale)
                : g_ft.get_glyph(cp);
            if (gl) {
                if (!gl->bmp.empty() && gl->rows > 0 && gl->width > 0) {
                    for (int ry = 0; ry < gl->rows; ++ry) {
                        int dy = baseline_y + gl->yoff + ry;
                        if (dy < 0 || dy >= bh) continue;
                        bool row_wrote = false;
                        for (int rx = 0; rx < gl->width; ++rx) {
                            int dx = pen_x + gl->xoff + rx;
                            if (dx < 0 || dx >= bw) continue;
                            uint8_t raw_a = gl->bmp[static_cast<size_t>(ry) * static_cast<size_t>(gl->width) + static_cast<size_t>(rx)];
                            if (gl->is_bitmap) {
                                if (raw_a < 128) continue;
                                raw_a = 255;
                            }
                            uint32_t ga = (static_cast<uint32_t>(raw_a) * a_col) / 255u;
                            if (is_pm) {
                                if (ga == 0) continue;
                                blend_pm_over(buf[dy * bw + dx], sr, sg, sb, ga);
                                row_wrote = true;
                            } else {
                                bool draw = gl->is_bitmap || (hd_scale >= 2 ? (ga > 0u) : (ga > 24u));
                                if (!draw) continue;
                                row_wrote = true;
                                if (ga >= 255u) {
                                    buf[dy * bw + dx] = 0xFF000000u | (static_cast<uint32_t>(sr) << 16) |
                                                        (static_cast<uint32_t>(sg) << 8) | static_cast<uint32_t>(sb);
                                } else {
                                    uint32_t dst = buf[dy * bw + dx];
                                    uint32_t dr = (dst >> 16) & 0xFFu;
                                    uint32_t dg = (dst >> 8) & 0xFFu;
                                    uint32_t db = dst & 0xFFu;
                                    uint32_t nr = (static_cast<uint32_t>(sr) * ga + dr * (255u - ga)) / 255u;
                                    uint32_t ng = (static_cast<uint32_t>(sg) * ga + dg * (255u - ga)) / 255u;
                                    uint32_t nb = (static_cast<uint32_t>(sb) * ga + db * (255u - ga)) / 255u;
                                    buf[dy * bw + dx] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
                                }
                            }
                        }
                        if (row_wrote && dirty_rows_240 && hd_scale >= 2) {
                            int ly = dy / hd_scale;
                            if (ly >= 0 && ly < 240) {
                                dirty_rows_240[ly] = 1;
                                if (any_dirty_out) *any_dirty_out = true;
                            }
                        }
                    }
                }
                pen_x += gl->adv_x;
            } else {
                int adv = default_doja_char_width(cp);
                if (cp > 0x20u) {
                    for (int gy = 0; gy < 10; ++gy) {
                        int dy0 = baseline_y + (-9 + gy) * box_scale;
                        for (int gx = 0; gx < adv - 1; ++gx) {
                            if (((cp >> ((gx + gy) % 7)) & 1u) == 0u) continue;
                            int dx0 = pen_x + gx * box_scale;
                            for (int sy = 0; sy < box_scale; ++sy) {
                                int dy = dy0 + sy;
                                if (dy < 0 || dy >= bh) continue;
                                for (int sx = 0; sx < box_scale; ++sx) {
                                    int dx = dx0 + sx;
                                    if (dx < 0 || dx >= bw) continue;
                                    if (is_pm) {
                                        blend_pm_over(buf[dy * bw + dx], sr, sg, sb, a_col);
                                    } else {
                                        buf[dy * bw + dx] = 0xFF000000u | (static_cast<uint32_t>(sr) << 16) |
                                                            (static_cast<uint32_t>(sg) << 8) | static_cast<uint32_t>(sb);
                                    }
                                    if (dirty_rows_240 && hd_scale >= 2) {
                                        int ly = dy / hd_scale;
                                        if (ly >= 0 && ly < 240) {
                                            dirty_rows_240[ly] = 1;
                                            if (any_dirty_out) *any_dirty_out = true;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                pen_x += adv * box_scale;
            }
        }
    }

    static void draw_ui_text(uint32_t* buf, int bw, int bh, const std::string& utf8, int x, int baseline_y, uint32_t color, bool shadow = true) {
        if (shadow) {
            uint32_t sa = ((color >> 24) & 0xFFu);
            if (sa == 0) sa = 255u;
            render_glyphs_to_buf(buf, bw, bh, utf8, x + 1, baseline_y + 1, (sa << 24) | 0x060810u, false, 0);
        }
        render_glyphs_to_buf(buf, bw, bh, utf8, x, baseline_y, color, false, 0);
    }

    static void draw_ui_text_hd(uint32_t* buf, int bw, int bh, int s, const std::string& utf8, int x_hd, int baseline_y_hd, uint32_t color, bool shadow = true) {
        if (shadow) {
            uint32_t sa = ((color >> 24) & 0xFFu);
            if (sa == 0) sa = 255u;
            uint32_t sh_a = (sa * 190u) / 255u;
            int sh_off = std::max(1, (s * 2 + 1) / 3);
            render_glyphs_to_buf(buf, bw, bh, utf8, x_hd + sh_off, baseline_y_hd + sh_off, (sh_a << 24) | 0x060810u, false, s);
        }
        render_glyphs_to_buf(buf, bw, bh, utf8, x_hd, baseline_y_hd, color, false, s);
    }

    static void draw_ui_text_pm(uint32_t* pix_buf, uint32_t* hd_buf, int logic_w, int logic_h, int s,
                                const std::string& utf8, int x, int baseline_y, uint32_t color, bool shadow = true,
                                uint8_t* dirty_rows_240 = nullptr, bool* any_dirty_out = nullptr) {
        uint32_t sa = ((color >> 24) & 0xFFu);
        if (sa == 0) sa = 255u;
        if (pix_buf) {
            if (shadow) {
                render_glyphs_to_buf(pix_buf, logic_w, logic_h, utf8, x + 1, baseline_y + 1, (sa << 24) | 0x060810u, true, 0);
            }
            render_glyphs_to_buf(pix_buf, logic_w, logic_h, utf8, x, baseline_y, color, true, 0);
        }
        if (hd_buf) {
            int hw = logic_w * s;
            int hh = logic_h * s;
            if (shadow) {
                uint32_t sh_a = (sa * 190u) / 255u;
                int sh_off = std::max(1, (s * 2 + 1) / 3);
                render_glyphs_to_buf(hd_buf, hw, hh, utf8, x * s + sh_off, baseline_y * s + sh_off, (sh_a << 24) | 0x060810u, true, s, dirty_rows_240, any_dirty_out);
            }
            render_glyphs_to_buf(hd_buf, hw, hh, utf8, x * s, baseline_y * s, color, true, s, dirty_rows_240, any_dirty_out);
        }
    }

    int active_ui_scale() const { return hd_font_mode ? std::clamp(hd_scale, 2, 4) : 1; }
    uint32_t* active_ui_buf() { return hd_font_mode ? display_buf_hd.data() : display_buf; }
    int active_ui_w() const { return 240 * active_ui_scale(); }
    int active_ui_h() const { return 260 * active_ui_scale(); }

    void ui_fill_rect(int rx, int ry, int rw, int rh, uint32_t argb) {
        int s = active_ui_scale();
        fill_rect_alpha(active_ui_buf(), active_ui_w(), active_ui_h(), rx * s, ry * s, rw * s, rh * s, argb);
    }

    void ui_draw_border(int rx, int ry, int rw, int rh, uint32_t argb) {
        int s = active_ui_scale();
        uint32_t* buf = active_ui_buf();
        int bw = active_ui_w(), bh = active_ui_h();
        int x = rx * s, y = ry * s, w = rw * s, h = rh * s;
        int t = (s >= 3) ? 2 : 1;
        if (w <= 0 || h <= 0) return;
        fill_rect_alpha(buf, bw, bh, x, y, w, t, argb);
        fill_rect_alpha(buf, bw, bh, x, y + h - t, w, t, argb);
        if (h > 2 * t) {
            fill_rect_alpha(buf, bw, bh, x, y + t, t, h - 2 * t, argb);
            fill_rect_alpha(buf, bw, bh, x + w - t, y + t, t, h - 2 * t, argb);
        }
    }

    void ui_draw_text(const std::string& utf8, int x, int baseline_y, uint32_t color, bool shadow = true) {
        if (hd_font_mode) {
            int s = active_ui_scale();
            draw_ui_text_hd(active_ui_buf(), active_ui_w(), active_ui_h(), s, utf8, x * s, baseline_y * s, color, shadow);
        } else {
            draw_ui_text(active_ui_buf(), active_ui_w(), active_ui_h(), utf8, x, baseline_y, color, shadow);
        }
    }

    void render_softkey_bar(int32_t keypad_state) {
        // Metallic flip-phone bottom bar y = 240..259
        ui_fill_rect(0, 240, 240, 1, 0xFF445684u);
        for (int y = 241; y < 260; ++y) {
            uint32_t r = 26 - (y - 241) * 10 / 19;
            uint32_t g = 32 - (y - 241) * 12 / 19;
            uint32_t b = 50 - (y - 241) * 18 / 19;
            ui_fill_rect(0, y, 240, 1, 0xFF000000u | (r << 16) | (g << 8) | b);
        }

        // Left Softkey (SOFT_KEY_1 -> DoJa 0x15)
        bool s1_held = (keypad_state & (1 << 0x15)) != 0;
        std::string k1 = primary_soft_key_label(ACT_SOFT1);
        std::string left_txt = soft_label_left.empty() ? ("[" + k1 + "] ---") : ("[" + k1 + "] " + soft_label_left);
        ui_fill_rect(2, 242, 80, 16, s1_held ? 0xFF2B5EA8u : 0xFF202942u);
        ui_draw_border(2, 242, 80, 16, s1_held ? 0xFF74B2FFu : 0xFF394970u);
        ui_draw_text(left_txt, 5, 254, soft_label_left.empty() ? 0xFF7080A0u : 0xFFF0F6FFu);

        // Right Softkey (SOFT_KEY_2 -> DoJa 0x16)
        bool s2_held = (keypad_state & (1 << 0x16)) != 0;
        std::string k2 = primary_soft_key_label(ACT_SOFT2);
        std::string right_txt = soft_label_right.empty() ? ("--- [" + k2 + "]") : (soft_label_right + " [" + k2 + "]");
        ui_fill_rect(158, 242, 80, 16, s2_held ? 0xFF2B5EA8u : 0xFF202942u);
        ui_draw_border(158, 242, 80, 16, s2_held ? 0xFF74B2FFu : 0xFF394970u);
        int rw = measure_ui_text(right_txt);
        ui_draw_text(right_txt, std::max(161, 235 - rw), 254, soft_label_right.empty() ? 0xFF7080A0u : 0xFFF0F6FFu);

        // Center Status / F1 Hint
        if (is_turbo_held() && !g_pvp.active()) {
            std::string c_txt = tr(">> 倍速", ">> 倍速", ">> TURBO");
            int cw = measure_ui_text(c_txt);
            ui_draw_text(c_txt, 120 - cw / 2, 254, 0xFFFFD448u);
        } else if (g_pvp.active()) {
            std::string c_txt = "#" + std::to_string(g_pvp.room_id());
            if (g_pvp.match_started() && g_pvp.rtt_ms() > 0) {
                c_txt += " " + std::to_string(g_pvp.rtt_ms()) + "ms";
            }
            int cw = measure_ui_text(c_txt);
            ui_draw_text(c_txt, 120 - cw / 2, 254, g_pvp.match_started() ? 0xFF68FF9Au : 0xFF74C4FFu);
        } else if (online_mode) {
            std::string c_txt = touch.enabled()
                ? tr("在线:MENU", "通信:MENU", "ON:MENU")
                : tr("在线:F1", "通信:F1", "ON:F1");
            int cw = measure_ui_text(c_txt);
            ui_draw_text(c_txt, 120 - cw / 2, 254, 0xFF74D8FFu);
        } else {
            std::string c_txt = touch.enabled()
                ? tr("MENU:设置", "MENU:設定", "MENU:OPT")
                : tr("F1:设置", "F1:設定", "F1:MENU");
            int cw = measure_ui_text(c_txt);
            ui_draw_text(c_txt, 120 - cw / 2, 254, 0xFF8A9CC2u);
        }
    }

    void compose_display_buffer(const uint32_t* game_fb,
                                const uint32_t* game_pix_text,
                                const uint32_t* game_hd_text,
                                int cur_hd_scale,
                                int32_t keypad_state,
                                bool tick_toast = true,
                                bool hide_assist_hud = false,
                                const uint8_t* game_hd_dirty_rows = nullptr,
                                bool game_hd_any_dirty = true) {
        hd_scale = std::clamp(cur_hd_scale, 2, 4);
        if (hd_font_mode) {
            int s = hd_scale;
            int hw = 240 * s;
            int hh = 260 * s;
            size_t need = static_cast<size_t>(hw) * static_cast<size_t>(hh);
            if (display_buf_hd.size() != need) {
                display_buf_hd.assign(need, 0xFF000000u);
            }
            // Most battle rows contain only the game bitmap. Expand them once
            // and repeat the scanline instead of blending every HD subpixel.
            static constexpr uint32_t empty_band[240 * 4 * 4]{};
            for (int y = 0; y < 240; ++y) {
                const uint32_t* fb_row = game_fb + static_cast<size_t>(y) * 240;
                const size_t offset = static_cast<size_t>(y) * s * hw;
                const bool row_clean = !game_hd_text || !game_hd_any_dirty ||
                    (game_hd_dirty_rows ? (game_hd_dirty_rows[y] == 0)
                                        : (std::memcmp(game_hd_text + offset, empty_band,
                                                       hw * s * sizeof(uint32_t)) == 0));
                if (row_clean) {
                    uint32_t* row = display_buf_hd.data() + offset;
                    for (int x = 0; x < 240; ++x) {
                        std::fill_n(row + x * s, s, fb_row[x] | 0xFF000000u);
                    }
                    for (int sy = 1; sy < s; ++sy) {
                        std::copy_n(row, hw, row + sy * hw);
                    }
                    continue;
                }
                for (int sy = 0; sy < s; ++sy) {
                    uint32_t* dst_row = display_buf_hd.data() + offset + sy * hw;
                    const uint32_t* hdt_row = game_hd_text + offset + sy * hw;
                    for (int x = 0; x < 240; ++x) {
                        uint32_t bg = fb_row[x];
                        int hx0 = x * s;
                        for (int sx = 0; sx < s; ++sx) {
                            uint32_t pm = hdt_row[hx0 + sx];
                            dst_row[hx0 + sx] = (pm != 0u) ? composite_pm_over_opaque(bg, pm) : (bg | 0xFF000000u);
                        }
                    }
                }
            }
        } else {
            for (int i = 0; i < 240 * 240; ++i) {
                uint32_t pm = game_pix_text ? game_pix_text[i] : 0u;
                display_buf[i] = (pm != 0u) ? composite_pm_over_opaque(game_fb[i], pm) : (game_fb[i] | 0xFF000000u);
            }
        }
        if (show_softkey_bar) {
            render_softkey_bar(keypad_state);
        }
        bool top_banner_active = false;
        if (!hide_assist_hud && !overlay_open) {
            auto truncate_hud_text = [&](std::string txt, int max_px) {
                while (measure_ui_text(txt) > max_px && txt.size() > 4) {
                    pop_utf8_char(txt);
                }
                if (measure_ui_text(txt) > max_px) return std::string("...");
                return txt;
            };
            if (!assist_hud.ranking_warning_banner.empty()) {
                top_banner_active = true;
                std::string rtxt = truncate_hud_text(assist_hud.ranking_warning_banner, 224);
                int rtw = measure_ui_text(rtxt);
                int rw = std::min(234, rtw + 10);
                int rx = (240 - rw) / 2;
                ui_fill_rect(rx, 2, rw, 15, 0xDC480A14u);
                ui_draw_border(rx, 2, rw, 15, 0xFFFF5A5Au);
                ui_draw_text(rtxt, rx + (rw - rtw) / 2, 13, 0xFFFFEA88u);
            }
            if (!assist_hud.ex_boss_banner.empty()) {
                int ey = assist_hud.ranking_warning_banner.empty() ? 2 : 19;
                std::string etxt = truncate_hud_text(assist_hud.ex_boss_banner, 224);
                int ew = std::min(234, measure_ui_text(etxt) + 8);
                ui_fill_rect(3, ey, ew, 14, 0xB80A1224u);
                ui_draw_border(3, ey, ew, 14, assist_hud.ex_boss_color);
                ui_draw_text(etxt, 7, ey + 11, assist_hud.ex_boss_color);
            }
            int assist_hud_right_x = 0;
            if (assist_cfg.show_assist_hud) {
                std::string summary = assist_cfg.build_hud_summary(assist_hold_down, assist_hud.en_native_bas_max, effective_ui_lang());
                if (!summary.empty()) {
                    if (measure_ui_text(summary) > 224) {
                        while (measure_ui_text(summary + "..") > 224 && summary.size() > 3) {
                            pop_utf8_char(summary);
                        }
                        summary += "..";
                    }
                    int sw = std::min(234, measure_ui_text(summary) + 8);
                    assist_hud_right_x = 3 + sw;
                    ui_fill_rect(3, 224, sw, 14, 0xB00C162Au);
                    ui_draw_border(3, 224, sw, 14, 0xFF4F88D8u);
                    ui_draw_text(summary, 7, 235, 0xFF88FFAAu);
                }
            }
            uint64_t now_ms = pvp::steady_millis();
            if (now_ms < autosave_badge_until_ms) {
                uint64_t rem = autosave_badge_until_ms - now_ms;
                uint32_t alpha = (rem < 350ULL) ? static_cast<uint32_t>((rem * 235ULL) / 350ULL) : 235u;
                if (alpha > 0u) {
                    std::string lbl = tr("● 自动存档", "● 自動セーブ", "* AUTO SAVE");
                    int bw = measure_ui_text(lbl) + 10;
                    int bx = 237 - bw;
                    int by = (assist_hud_right_x + 4 > bx) ? 208 : 224;
                    ui_fill_rect(bx, by, bw, 14, ((alpha * 210u / 255u) << 24) | 0x0A1C2Cu);
                    ui_draw_border(bx, by, bw, 14, (alpha << 24) | 0x56D8FFu);
                    ui_draw_text(lbl, bx + 5, by + 11, (alpha << 24) | 0xC8F8FFu);
                }
            }
        }
        if (overlay_open) {
            render_overlay_onto_display_buf();
        }
        bool toast_active = (toast_frames > 0 && !toast_text.empty());
        if (toast_active) {
            uint32_t alpha = (toast_frames < 20) ? static_cast<uint32_t>(toast_frames * 255 / 20) : 235u;
            std::string disp_toast = toast_text;
            if (measure_ui_text(disp_toast) > 224) {
                while (measure_ui_text(disp_toast + "..") > 224 && disp_toast.size() > 3) {
                    pop_utf8_char(disp_toast);
                }
                disp_toast += "..";
            }
            int tw = measure_ui_text(disp_toast);
            int bw = std::min(232, tw + 14);
            int bx = (240 - bw) / 2;
            ui_fill_rect(bx, 4, bw, 17, ((alpha * 220 / 255) << 24) | 0x10182Cu);
            ui_draw_border(bx, 4, bw, 17, (alpha << 24) | 0x5898E8u);
            ui_draw_text(disp_toast, bx + (bw - tw) / 2, 16, (alpha << 24) | 0xFFFFFFu);
            if (tick_toast) --toast_frames;
        }
        if (show_fps_overlay && !overlay_open) {
            const std::string& ftxt = fps_tracker.display_text();
            int tw = measure_ui_text(ftxt);
            int bw = std::min(232, tw + 8);
            int bx = 238 - bw;
            int by = (toast_active || top_banner_active) ? 23 : 2;
            ui_fill_rect(bx, by, bw, 13, 0xC4080E1Cu);
            ui_draw_border(bx, by, bw, 13, (fps_tracker.cached_color & 0x00FFFFFFu) | 0xB8000000u);
            ui_draw_text(ftxt, bx + 4, by + 10, fps_tracker.cached_color);
        }
    }

    uint64_t compute_repeat_scene_sig(int32_t keypad_state, bool hide_assist_hud) const {
        if (overlay_open) return 0;
        if (toast_frames > 0 && !toast_text.empty()) return 0;
        if (autosave_badge_until_ms != 0 && pvp::steady_millis() < autosave_badge_until_ms) return 0;
        uint64_t sig = 0x9E3779B97F4A7C15ULL;
        auto mix = [&](uint64_t v) {
            sig ^= v + 0x9E3779B97F4A7C15ULL + (sig << 6) + (sig >> 2);
        };
        mix(static_cast<uint64_t>(hd_font_mode ? 1 : 0));
        mix(static_cast<uint64_t>(std::clamp(hd_scale, 2, 4)));
        mix(static_cast<uint64_t>(show_softkey_bar ? 1 : 0));
        mix(static_cast<uint64_t>(show_fps_overlay ? 1 : 0));
        mix(static_cast<uint64_t>(show_fps_overlay ? fps_tracker.text_gen : 0u));
        mix(static_cast<uint64_t>(keypad_state & ((1 << 0x15) | (1 << 0x16))));
        mix(static_cast<uint64_t>(is_turbo_held() ? 1 : 0));
        mix(static_cast<uint64_t>(online_mode ? 1 : 0));
        mix(static_cast<uint64_t>(g_pvp.active() ? 1 : 0));
        mix(static_cast<uint64_t>(g_pvp.match_started() ? g_pvp.rtt_ms() : -1));
        mix(static_cast<uint64_t>(hide_assist_hud ? 1 : 0));
        mix(static_cast<uint64_t>(assist_hold_down ? 1 : 0));
        return sig == 0 ? 1ULL : sig;
    }

    bool has_uploaded_texture(SDL_Texture* tex_hd) const {
        return (hd_font_mode && tex_hd != nullptr && !uploaded_hd.empty()) || uploaded_pix_valid;
    }

    bool can_reuse_uploaded_texture(uint64_t sig, SDL_Texture* tex_hd) const {
        if (sig == 0 || sig != uploaded_scene_sig) return false;
        return has_uploaded_texture(tex_hd);
    }

    void present_sdl_frame(SDL_Renderer* ren, SDL_Texture* tex_pix, SDL_Texture* tex_hd,
                           bool repeat_subframe = false, bool reuse_uploaded_texture = false,
                           uint64_t scene_sig = 0) {
        if (!ren) return;
        if (!overlay_open) {
            fps_tracker.on_present(FpsOverlayTracker::Clock::now(), high_fps_mode);
        }
        int logical_h = show_softkey_bar ? 260 : 240;
        const bool use_hd = (hd_font_mode && tex_hd && (!display_buf_hd.empty() || !uploaded_hd.empty()));
        SDL_Texture* active_tex = use_hd ? tex_hd : tex_pix;
        if (!active_tex) return;

        int src_w = 240;
        int src_h = logical_h;
        if (use_hd) {
            int s = std::clamp(hd_scale, 2, 4);
            src_w = 240 * s;
            src_h = logical_h * s;
            if (!reuse_uploaded_texture) {
                // Stationary battle poses often repeat for all four presents. Check
                // the composed pixels so key highlights, overlays and fades still
                // update. Always upload on the first present of a new game tick.
                if (!repeat_subframe || display_buf_hd != uploaded_hd) {
                    if (SDL_UpdateTexture(tex_hd, nullptr, display_buf_hd.data(),
                                          src_w * static_cast<int>(sizeof(uint32_t))) == 0) {
                        uploaded_hd.swap(display_buf_hd);
                        uploaded_pix_valid = false;
                        uploaded_scene_sig = scene_sig;
                    } else {
                        uploaded_hd.clear();
                        uploaded_scene_sig = 0;
                    }
                } else {
                    uploaded_pix_valid = false;
                    uploaded_scene_sig = scene_sig;
                }
            }
        } else {
            if (!reuse_uploaded_texture) {
                if (SDL_UpdateTexture(tex_pix, nullptr, display_buf, 240 * static_cast<int>(sizeof(uint32_t))) == 0) {
                    uploaded_hd.clear();
                    uploaded_pix_valid = true;
                    uploaded_scene_sig = scene_sig;
                } else {
                    uploaded_pix_valid = false;
                    uploaded_scene_sig = 0;
                }
            }
        }
        SDL_Rect src_rect{0, 0, src_w, src_h};

        if (touch.enabled()) {
            int cur_lw = 0, cur_lh = 0;
            SDL_RenderGetLogicalSize(ren, &cur_lw, &cur_lh);
            if (cur_lw != 0 || cur_lh != 0) {
                SDL_RenderSetLogicalSize(ren, 0, 0);
            }
            int out_w = 0, out_h = 0;
            SDL_GetRendererOutputSize(ren, &out_w, &out_h);
            touch.update_layout(out_w, out_h, logical_h);
            SDL_Rect dst_rect = touch.game_rect();
            SDL_SetRenderDrawColor(ren, 8, 12, 24, 255);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, active_tex, &src_rect, &dst_rect);
            touch.render(ren, overlay_open);
            SDL_RenderPresent(ren);
            last_present_tp = std::chrono::steady_clock::now();
            ++total_presents;
            return;
        }

        int cur_lw = 0, cur_lh = 0;
        SDL_RenderGetLogicalSize(ren, &cur_lw, &cur_lh);
        if (cur_lw != src_w || cur_lh != src_h) {
            SDL_RenderSetLogicalSize(ren, src_w, src_h);
        }
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, active_tex, &src_rect, nullptr);
        SDL_RenderPresent(ren);
        last_present_tp = std::chrono::steady_clock::now();
        ++total_presents;
    }

    void apply_softbar_geometry(SDL_Window* win, SDL_Renderer* ren, int scale) {
        if (!ren) return;
        int logical_h = show_softkey_bar ? 260 : 240;
        if (touch.enabled()) {
            int out_w = 0, out_h = 0;
            SDL_GetRendererOutputSize(ren, &out_w, &out_h);
            touch.update_layout(out_w, out_h, logical_h);
            return;
        }
        int s = hd_font_mode ? std::clamp(hd_scale, 2, 4) : 1;
        SDL_RenderSetLogicalSize(ren, 240 * s, logical_h * s);
        if (win && !is_fullscreen && scale > 0) {
            SDL_SetWindowSize(win, 240 * scale, logical_h * scale);
        }
    }

    void toggle_fullscreen(SDL_Window* win) {
        if (!win) return;
        is_fullscreen = !is_fullscreen;
        SDL_SetWindowFullscreen(win, is_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        show_toast(is_fullscreen
            ? tr("全屏模式: 开启", "フルスクリーン: ON", "Fullscreen: ON")
            : tr("全屏模式: 关闭", "フルスクリーン: OFF", "Fullscreen: OFF"));
    }

    void save_screenshot_bmp(const uint32_t* game_fb, const uint32_t* game_pix_text, const uint32_t* game_hd_text, int cur_hd_scale) {
        int s = std::clamp(cur_hd_scale, 2, 4);
        int sw = hd_font_mode ? (240 * s) : 240;
        int sh = sw;
        std::vector<uint32_t> comp(static_cast<size_t>(sw) * static_cast<size_t>(sh));
        if (hd_font_mode) {
            for (int y = 0; y < 240; ++y) {
                for (int sy = 0; sy < s; ++sy) {
                    int hy = y * s + sy;
                    for (int x = 0; x < 240; ++x) {
                        uint32_t bg = game_fb[y * 240 + x];
                        for (int sx = 0; sx < s; ++sx) {
                            int hx = x * s + sx;
                            uint32_t pm = game_hd_text ? game_hd_text[hy * sw + hx] : 0u;
                            comp[static_cast<size_t>(hy) * sw + hx] = (pm != 0u) ? composite_pm_over_opaque(bg, pm) : (bg | 0xFF000000u);
                        }
                    }
                }
            }
        } else {
            for (int i = 0; i < 240 * 240; ++i) {
                uint32_t pm = game_pix_text ? game_pix_text[i] : 0u;
                comp[i] = (pm != 0u) ? composite_pm_over_opaque(game_fb[i], pm) : (game_fb[i] | 0xFF000000u);
            }
        }
        SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(
            comp.data(),
            sw, sh, 32, sw * static_cast<int>(sizeof(uint32_t)),
            SDL_PIXELFORMAT_ARGB8888
        );
        if (!surf) return;
        std::time_t t = std::time(nullptr);
        char fname[64];
        std::snprintf(fname, sizeof(fname), "screenshot_%lld.bmp", static_cast<long long>(t));
        std::string out_path = data_dir.empty()
            ? std::string(fname)
            : (std::filesystem::path(data_dir) / fname).string();
        if (SDL_SaveBMP(surf, out_path.c_str()) == 0) {
            show_toast(std::string(tr("已保存截图: ", "スクリーンショット保存: ", "Saved screenshot: ")) + fname);
        }
        SDL_FreeSurface(surf);
    }

    void assign_key_unique(int act_idx, int slot_idx, SDL_Keycode k) {
        if (k != SDLK_UNKNOWN) {
            for (int i = 0; i < ACT_COUNT; ++i) {
                for (int s = 0; s < 2; ++s) {
                    if (binds[i].keys[s] == k) binds[i].keys[s] = SDLK_UNKNOWN;
                }
            }
        }
        binds[act_idx].keys[slot_idx] = k;
    }

    void assign_pad_unique(int act_idx, int btn) {
        if (btn >= 0) {
            for (int i = 0; i < ACT_COUNT; ++i) {
                if (binds[i].pad_btn == btn) binds[i].pad_btn = SDL_CONTROLLER_BUTTON_INVALID;
            }
        }
        binds[act_idx].pad_btn = btn;
    }

    // Layout order (Online & PvP right at top for instant access!):
    // 0: 联机对战 (Create / Quick Join / Room List / Exit Match)
    // 1: 对战赛制 (一回战 Single / 三回战 BO3·三局两胜)
    // 2: 服务器地址 (Enter to type/paste IP:Port, Left/Right preset toggle)
    // 3: 玩家昵称 (Enter to type/paste nickname)
    // 4: 通信模式 (Online Server / Local Offline)
    // 5: 主音量
    // 6: 音乐音源 (GM SoundFont 波表 / 怀旧 Yamaha MA-5 FM)
    // 7: 帧率模式 (60 FPS / 15 FPS)
    // 8: FPS 显示 (屏幕实时帧率/帧耗时)
    // 9: 字体模式 (高清平滑 HD / 原版像素 12px)
    // 10: 当前字体
    // 11: 底部软键栏
    // 12: 语言/汉化 (简体中文 / 日文原版 JP；粉丝英化版 ROM 仅支持英文)
    // 13: 减负与作弊设置 (Submenu)
    // 14: 存档管理 (Submenu)
    // 15..26: Keybindings (ACT_COUNT = 12)
    // 27: 恢复默认按键配置
    // 28: 返回游戏 (Resume)
    // 29: 保存进度并退出
    static constexpr int ASSIST_ROW_IDX = 13;
    static constexpr int SAVE_ROW_IDX = 14;
    static constexpr int BIND_START_ROW = 15;
    static constexpr int BIND_END_ROW = BIND_START_ROW + ACT_COUNT; // 27
    static constexpr int TOTAL_ROWS = BIND_END_ROW + 3;             // 30
    static constexpr int ASSIST_TOTAL_ROWS = 17;
    static constexpr int SAVE_TOTAL_ROWS = 4;
    static constexpr int VISIBLE_ROWS = 9;

    bool overlay_open = false;
    bool collection_mode = false;
    bool return_to_launcher_req = false;
    int overlay_page = 0; // 0 = Main/Keybindings, 1 = Assist/QoL Cheats, 2 = Save Management
    int overlay_sel_row = 0;
    int overlay_sel_col = 0; // 0 = Key1, 1 = Key2, 2 = Pad
    int overlay_scroll_top = 0;
    int overlay_main_sel_row = 0;
    int overlay_main_scroll_top = 0;
    bool overlay_waiting_bind = false;
    int overlay_text_edit_mode = 0; // 0=none, 1=server_url, 2=player_name, 10..16=assist numeric
    std::string overlay_text_edit_buf;
    bool overlay_ignore_next_textinput = false;
    std::vector<pvp::PvpRoomInfo> overlay_open_rooms;

    int current_total_rows() const {
        if (overlay_page == 1) return ASSIST_TOTAL_ROWS;
        if (overlay_page == 2) return SAVE_TOTAL_ROWS;
        return TOTAL_ROWS + (collection_mode ? 1 : 0);
    }

    void prepare_for_launcher_return() {
        return_to_launcher_req = false;
        overlay_open = false;
        overlay_waiting_bind = false;
        overlay_text_edit_mode = 0;
        overlay_text_edit_buf.clear();
        soft_label_left.clear();
        soft_label_right.clear();
        assist_hud = AssistHudStatus{};
        toast_text.clear();
        toast_frames = 0;
        autosave_badge_until_ms = 0;
        paused_duration_ms = 0;
        turbo_bonus_ms = 0;
        uploaded_hd.clear();
        uploaded_pix_valid = false;
        uploaded_scene_sig = 0;
        last_present_tp = std::chrono::steady_clock::now();
        total_presents = 0;
        fps_tracker.reset();
        pvp_menu_choice = 0;
        overlay_open_rooms.clear();
        clear_held_states();
        g_pvp.close_udp();
        stop_probe_worker();
        g_loc.unload();
    }

    struct ProbeRequest {
        uint64_t seq = 0;
        bool probe_status = false;
        bool fetch_rooms = false;
        std::string server_url;
        std::string game;
    };
    struct ProbeResult {
        uint64_t seq = 0;
        bool has_status = false;
        bool status_ok = false;
        bool rooms_ok = false;
        std::string server_url;
        int open_rooms = 0;
        int active_matches = 0;
        std::vector<pvp::PvpRoomInfo> rooms;
        bool ready = false;
    };
    std::mutex probe_mtx;
    std::condition_variable probe_cv;
    std::thread probe_thread;
    bool probe_stop = false;
    bool probe_has_req = false;
    bool probe_inflight = false;
    uint64_t probe_seq = 0;
    uint64_t last_probe_ms = 0;
    ProbeRequest probe_req{};
    ProbeResult probe_res{};

    ~UiInputManager() {
        stop_probe_worker();
    }

    void ensure_probe_worker_locked() {
        if (probe_thread.joinable()) return;
        probe_stop = false;
        probe_thread = std::thread([this]() {
            for (;;) {
                ProbeRequest req{};
                {
                    std::unique_lock<std::mutex> lk(probe_mtx);
                    probe_cv.wait(lk, [this]() { return probe_stop || probe_has_req; });
                    if (probe_stop) return;
                    req = probe_req;
                    probe_has_req = false;
                    probe_inflight = true;
                }

                ProbeResult res{};
                res.seq = req.seq;
                res.server_url = req.server_url;
                bool ok_so_far = true;
                if (req.probe_status) {
                    res.has_status = true;
                    res.status_ok = pvp::PvpClientSession::check_server_status(req.server_url, res.open_rooms, res.active_matches, 1500);
                    ok_so_far = res.status_ok;
                }
                if (ok_so_far && req.fetch_rooms) {
                    res.rooms_ok = pvp::PvpClientSession::list_open_rooms(req.server_url, req.game, res.rooms, 1500);
                }

                {
                    std::lock_guard<std::mutex> lk(probe_mtx);
                    probe_inflight = false;
                    if (!probe_stop && req.seq == probe_seq) {
                        res.ready = true;
                        probe_res = std::move(res);
                    }
                }
            }
        });
    }

    void stop_probe_worker() {
        std::thread to_join;
        {
            std::lock_guard<std::mutex> lk(probe_mtx);
            probe_stop = true;
            ++probe_seq;
            probe_has_req = false;
            probe_res = ProbeResult{};
            probe_cv.notify_all();
            if (probe_thread.joinable()) {
                to_join = std::move(probe_thread);
            }
        }
        if (to_join.joinable()) {
            to_join.join();
        }
    }

    bool is_probe_inflight() {
        std::lock_guard<std::mutex> lk(probe_mtx);
        return probe_inflight || probe_has_req;
    }

    void start_async_probe(bool probe_status, bool fetch_rooms) {
        if (server_url.empty()) return;
        std::lock_guard<std::mutex> lk(probe_mtx);
        if (probe_stop) return;
        ensure_probe_worker_locked();
        last_probe_ms = pvp::steady_millis();
        ProbeRequest req{};
        req.seq = ++probe_seq;
        req.probe_status = probe_status;
        req.fetch_rooms = fetch_rooms;
        req.server_url = server_url;
        req.game = is_lon_game ? "lon" : "pon";
        probe_req = std::move(req);
        probe_has_req = true;
        probe_res.ready = false;
        probe_cv.notify_one();
    }

    void cancel_pending_probe() {
        std::lock_guard<std::mutex> lk(probe_mtx);
        ++probe_seq;
        probe_res = ProbeResult{};
    }

    void poll_async_probe() {
        ProbeResult res{};
        {
            std::lock_guard<std::mutex> lk(probe_mtx);
            if (!probe_res.ready) return;
            if (probe_res.seq != probe_seq) {
                probe_res.ready = false;
                return;
            }
            res = std::move(probe_res);
            probe_res = ProbeResult{};
        }
        uint32_t prev_sel_room_id = 0;
        if (pvp_menu_choice >= 2 && static_cast<size_t>(pvp_menu_choice - 2) < overlay_open_rooms.size()) {
            prev_sel_room_id = overlay_open_rooms[static_cast<size_t>(pvp_menu_choice - 2)].room_id;
        }
        if (res.has_status) {
            if (res.status_ok) {
                std::string stat_s = std::string(tr("房间:", "部屋:", "Rooms:")) + std::to_string(res.open_rooms) +
                                     tr(" 对战中:", " 対戦:", " Live:") + std::to_string(res.active_matches);
                show_toast(std::string(tr("已连接 ", "接続完了 ", "Connected ")) + res.server_url + " (" + stat_s + ")", 120);
            } else {
                overlay_open_rooms.clear();
                if (pvp_menu_choice >= 2) pvp_menu_choice = 1;
                show_toast(std::string(tr("未连上 ", "接続失敗 ", "Failed ")) + res.server_url +
                           tr(" (请检查地址或端口)", " (アドレス/ポート確認)", " (check host/port)"), 120);
                return;
            }
        }
        if (!online_mode || g_pvp.active()) {
            overlay_open_rooms.clear();
            if (pvp_menu_choice >= 2) pvp_menu_choice = 0;
            return;
        }
        if (res.rooms_ok) {
            overlay_open_rooms = std::move(res.rooms);
            if (prev_sel_room_id != 0) {
                int new_choice = 1; // Keep cursor near join options if the previously highlighted room vanished
                for (size_t i = 0; i < overlay_open_rooms.size(); ++i) {
                    if (overlay_open_rooms[i].room_id == prev_sel_room_id) {
                        new_choice = 2 + static_cast<int>(i);
                        break;
                    }
                }
                pvp_menu_choice = new_choice;
            } else {
                int max_choices = 2 + static_cast<int>(overlay_open_rooms.size());
                if (pvp_menu_choice >= max_choices) pvp_menu_choice = 1;
            }
        }
    }

    static void pop_utf8_char(std::string& s) {
        while (!s.empty() && (static_cast<uint8_t>(s.back()) & 0xC0u) == 0x80u) {
            s.pop_back();
        }
        if (!s.empty()) s.pop_back();
    }

    static void sanitize_append(std::string& dst, const char* src, bool strip_spaces, size_t max_bytes) {
        if (!src) return;
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(src); *p; ++p) {
            if (*p < 0x20 || *p == 0x7F) continue;
            if (strip_spaces && *p == ' ') continue;
            if (dst.size() >= max_bytes) break;
            dst.push_back(static_cast<char>(*p));
        }
    }

    void refresh_open_rooms() {
        if (!online_mode || server_url.empty() || g_pvp.active()) {
            cancel_pending_probe();
            overlay_open_rooms.clear();
            if (pvp_menu_choice >= 2) pvp_menu_choice = 0;
            return;
        }
        start_async_probe(false, true);
    }

    void maybe_periodic_room_refresh() {
        if (!overlay_open || !online_mode || server_url.empty() || g_pvp.active() || is_probe_inflight()) return;
        uint64_t now = pvp::steady_millis();
        if (now >= last_probe_ms && (now - last_probe_ms) >= 2500ULL) {
            refresh_open_rooms();
        }
    }

    void connect_and_probe_server() {
        online_mode = true;
        overlay_open_rooms.clear();
        if (pvp_menu_choice >= 2) pvp_menu_choice = 0;
        save_config();
        show_toast(std::string(tr("正在连接 ", "接続中 ", "Connecting ")) + server_url + "...", 90);
        start_async_probe(true, true);
    }

    void cycle_server_preset(int dir) {
        if (g_pvp.active()) {
            show_toast(tr("请先退出当前对战房间再修改地址", "対戦部屋を出てから変更してください", "Leave PvP room before changing server"), 90);
            return;
        }
        const std::vector<std::string> presets = {
            "127.0.0.1:8765",
            "localhost:8765"
        };
        int cur = -1;
        for (size_t i = 0; i < presets.size(); ++i) {
            if (server_url == presets[i]) { cur = static_cast<int>(i); break; }
        }
        int nxt = (cur < 0) ? 0 : ((cur + dir + static_cast<int>(presets.size())) % static_cast<int>(presets.size()));
        server_url = presets[static_cast<size_t>(nxt)];
        connect_and_probe_server();
    }

    void cycle_audio_synth(int dir) {
        int total = g_audio.total_synth_choices();
        if (total <= 1) {
            show_toast(tr("未检测到 .sf2 音色库 (可放 .sf2 到 soundfonts/)",
                          ".sf2音源なし (soundfonts/に配置可能)",
                          "No .sf2 found (put .sf2 in soundfonts/)"), 130);
            return;
        }
        g_audio.cycle_synth(dir);
        audio_use_sf2 = g_audio.is_sf2_mode();
        if (audio_use_sf2) {
            soundfont_name = g_audio.current_sf2_filename();
        }
        has_cfg_audio_synth = true;
        save_config();
        std::string dname = g_audio.current_synth_display_name();
        int pos = g_audio.current_synth_choice_pos() + 1;
        std::string prefix = audio_use_sf2
            ? tr("波表音源: ", "SF2音源: ", "SF2 Synth: ")
            : tr("怀旧音源: ", "FM音源: ", "FM Synth: ");
        show_toast(prefix + dname + " (" + std::to_string(pos) + "/" + std::to_string(total) + ")", 95);
    }

    void toggle_fps_mode(int dir = 1) {
        // Cycle: Interp60 (1) -> Original15 (0) -> GbaFeel60 (2) -> Interp60 (1)
        int cur = !high_fps_mode ? 0 : (gba_feel_mode ? 2 : 1);
        int next = cur;
        if (dir >= 0) {
            next = (cur == 1) ? 0 : (cur == 0 ? 2 : 1);
        } else {
            next = (cur == 1) ? 2 : (cur == 2 ? 0 : 1);
        }
        high_fps_mode = (next != 0);
        gba_feel_mode = (next == 2);
        save_config();
        if (next == 2) {
            show_toast(tr("帧率模式: 60 Hz (GBA手感)", "FPS: 60 Hz (GBA操作)", "FPS: 60 Hz (GBA Feel)"), 90);
        } else if (next == 1) {
            show_toast(tr("帧率模式: 60 FPS (画面插值)", "FPS: 60 FPS (補間あり)", "FPS: 60 FPS (Smooth)"), 90);
        } else {
            show_toast(tr("帧率模式: 15 FPS (原版帧率)", "FPS: 15 FPS (オリジナル)", "FPS: 15 FPS (Original)"), 90);
        }
    }

    void toggle_fps_overlay() {
        show_fps_overlay = !show_fps_overlay;
        uploaded_scene_sig = 0;
        save_config();
        show_toast(show_fps_overlay
            ? tr("屏幕FPS显示: 开启", "FPS表示: ON", "FPS Overlay: ON")
            : tr("屏幕FPS显示: 关闭", "FPS表示: OFF", "FPS Overlay: OFF"), 90);
    }

    void toggle_font_mode() {
        hd_font_mode = !hd_font_mode;
        save_config();
        show_toast(hd_font_mode
            ? tr("字体模式: 高清平滑 (HD)", "フォント: HD滑らか", "Font Mode: HD Smooth")
            : tr("字体模式: 原版像素 (12px)", "フォント: 12pxドット", "Font Mode: Pixel (12px)"), 90);
    }

    void cycle_active_font(int dir) {
        size_t cnt = g_ft.selectable_font_count(hd_font_mode);
        if (cnt <= 1) {
            show_toast(tr("当前模式仅检测到 1 款字体 (可放 .ttf/.otf 到 fonts/)",
                          "フォントは1種のみ (fonts/に追加可能)",
                          "Only 1 font found (put .ttf/.otf in fonts/)"), 120);
            return;
        }
        std::string fname = g_ft.cycle_font(hd_font_mode, dir);
        if (!fname.empty()) {
            if (hd_font_mode) hd_font_name = fname;
            else pixel_font_name = fname;
            save_config();
        }
        std::string dname = g_ft.current_font_display_name(hd_font_mode, effective_ui_lang());
        size_t pos = g_ft.current_selectable_pos(hd_font_mode) + 1;
        std::string prefix = hd_font_mode
            ? tr("高清字体: ", "HDフォント: ", "HD Font: ")
            : tr("像素字体: ", "ドットフォント: ", "Pixel Font: ");
        show_toast(prefix + dname + " (" + std::to_string(pos) + "/" + std::to_string(cnt) + ")", 90);
    }

    void toggle_language_mode() {
        if (is_en_rom) {
            show_toast("Fan EN ROM (English only; use JP ROM for ZH/JP)", 130);
            return;
        }
        bool currently_zh = (lang_mode == loc::LangMode::Zh) ||
                            (lang_mode == loc::LangMode::Auto && g_loc.is_enabled());
        if (currently_zh) {
            lang_mode = loc::LangMode::Orig;
            g_loc.set_lang_mode(lang_mode);
            save_config();
            show_toast("言語: 日本語 (静的テキストは再起動後反映)", 120);
        } else {
            lang_mode = loc::LangMode::Zh;
            discover_and_load_translation();
            g_loc.set_lang_mode(lang_mode);
            save_config();
            if (g_loc.has_any_translations()) {
                show_toast("语言: 简体中文 (已加载 " + std::to_string(g_loc.total_translated_count()) + " 条, 静态菜单重启生效)", 140);
            } else {
                std::string fname = is_lon_game ? "lon_zh.json" : "pon_zh.json";
                show_toast("汉化补丁: 未找到有效译文 (assets/translations/" + fname + ")", 140);
            }
        }
    }

    void toggle_pvp_format() {
        if (g_pvp.active()) {
            show_toast(tr("对战房间进行中，无法更改赛制", "対戦中は形式を変更できません", "Cannot change format during match"), 90);
            return;
        }
        pvp_bo3_mode = !pvp_bo3_mode;
        g_pvp.set_preferred_format(pvp_bo3_mode ? pvp::PVP_FORMAT_TRIPLE : pvp::PVP_FORMAT_SINGLE);
        save_config();
        show_toast(pvp_bo3_mode
            ? tr("对战赛制: 三回战 (BO3·三局两胜)", "対戦形式: トリプルバトル (BO3)", "PvP Format: Triple Battle (BO3)")
            : tr("对战赛制: 一回战 (Single)", "対戦形式: シングルバトル", "PvP Format: Single Battle"), 90);
    }

    void toggle_net_mode() {
        if (g_pvp.active()) {
            show_toast(tr("请先在第一行退出当前对战房间", "先に対戦部屋を退出してください", "Leave the active PvP room first"), 90);
            return;
        }
        online_mode = !online_mode;
        save_config();
        if (online_mode) {
            connect_and_probe_server();
        } else {
            cancel_pending_probe();
            g_pvp.close_udp();
            overlay_open_rooms.clear();
            pvp_menu_choice = 0;
            show_toast(tr("通信模式: 本地离线模拟", "通信モード: オフライン模擬", "Network: Offline Simulation"), 90);
        }
    }

    static void sanitize_numeric_append(std::string& dst, const char* src, bool allow_minus, size_t max_bytes) {
        if (!src) return;
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(src); *p; ++p) {
            if (dst.size() >= max_bytes) break;
            if (*p >= '0' && *p <= '9') {
                dst.push_back(static_cast<char>(*p));
            } else if (allow_minus && *p == '-' && dst.empty()) {
                dst.push_back('-');
            }
        }
    }

    static int32_t cycle_int_preset(int32_t cur, const int32_t* presets, int count, int dir) {
        int idx = -1;
        for (int i = 0; i < count; ++i) {
            if (presets[i] == cur) { idx = i; break; }
        }
        if (idx < 0) {
            if (dir >= 0) {
                for (int i = 0; i < count; ++i) {
                    if (presets[i] > cur) return presets[i];
                }
                return presets[0];
            } else {
                for (int i = count - 1; i >= 0; --i) {
                    if (presets[i] < cur) return presets[i];
                }
                return presets[count - 1];
            }
        }
        return presets[(idx + dir + count) % count];
    }

    void toggle_assist_master() {
        if (assist_cfg.hotkey_mode == 1) {
            assist_cfg.hotkey_mode = 0;
            assist_cfg.master_enabled = true;
        } else {
            assist_cfg.master_enabled = !assist_cfg.master_enabled;
        }
        assist_cfg.sanitize();
        save_config();
        show_toast(assist_cfg.master_enabled
            ? tr("减负辅助总开关: 开启", "アシスト機能: ON", "Assist Master: ON")
            : tr("减负辅助总开关: 关闭", "アシスト機能: OFF", "Assist Master: OFF"), 90);
    }

    void toggle_assist_buster_quick() {
        if (assist_cfg.buster_mult > 1) {
            assist_cfg.last_nonzero_buster_mult = assist_cfg.buster_mult;
            assist_cfg.buster_mult = 1;
            assist_cfg.sanitize();
            save_config();
            show_toast(tr("洛克炮强化: ×1 (原版)", "バスター強化: ×1 (標準)", "Buster Mult: x1 (Default)"), 90);
        } else {
            assist_cfg.buster_mult = std::clamp<int32_t>(assist_cfg.last_nonzero_buster_mult, 2, 9999);
            assist_cfg.master_enabled = true;
            assist_cfg.sanitize();
            save_config();
            show_toast(std::string(tr("洛克炮强化: ×", "バスター強化: ×", "Buster Mult: x")) + std::to_string(assist_cfg.buster_mult), 90);
        }
    }

    void cycle_assist_encounter_quick() {
        std::string msg;
        if (assist_cfg.wild_boss_only) {
            assist_cfg.wild_boss_only = false;
            assist_cfg.encounter_rate_pct = 500;
            assist_cfg.master_enabled = true;
            msg = tr("遇敌模式: 500% 高遇敌", "エンカウント: 500% 高確率", "Encounter: 500% High");
        } else if (assist_cfg.encounter_rate_pct >= 200) {
            assist_cfg.encounter_rate_pct = 100;
            msg = tr("遇敌模式: 100% 原版", "エンカウント: 100% 標準", "Encounter: 100% Default");
        } else if (assist_cfg.encounter_rate_pct == 0) {
            assist_cfg.wild_boss_only = true;
            assist_cfg.encounter_rate_pct = 100;
            assist_cfg.master_enabled = true;
            msg = tr("遇敌模式: 仅遇野生Boss (潜行)", "エンカウント: ボス限定", "Encounter: Wild Boss Only");
        } else {
            assist_cfg.wild_boss_only = false;
            assist_cfg.encounter_rate_pct = 0;
            assist_cfg.master_enabled = true;
            msg = tr("遇敌模式: 0% 不遇敌", "エンカウント: 0% 遭遇なし", "Encounter: 0% None");
        }
        assist_cfg.sanitize();
        save_config();
        show_toast(msg, 90);
    }

    void open_overlay(bool allow_room_probe) {
        // Ensure OS IME preedit composition is stopped so F1/Esc/Arrow/Enter are never swallowed
        SDL_StopTextInput();
        clear_held_states();
        overlay_page = 0;
        overlay_sel_row = 0;
        overlay_sel_col = 0;
        overlay_scroll_top = 0;
        overlay_main_sel_row = 0;
        overlay_main_scroll_top = 0;
        overlay_waiting_bind = false;
        overlay_text_edit_mode = 0;
        overlay_text_edit_buf.clear();
        overlay_ignore_next_textinput = false;
        overlay_open = true;
        if (allow_room_probe && !g_pvp.active()) {
            refresh_open_rooms();
        }
    }

    void close_overlay() {
        overlay_open = false;
        overlay_waiting_bind = false;
        overlay_text_edit_mode = 0;
        SDL_StopTextInput();
        clear_held_states();
    }

    void exec_pvp_action() {
        if (g_pvp.active()) {
            uint32_t old_rm = g_pvp.room_id();
            if (g_pvp.match_started()) {
                g_pvp.send_match_end(0);
            }
            g_pvp.close_udp();
            show_toast(std::string(tr("已退出对战房间 #", "対戦部屋を退出 #", "Left PvP room #")) + std::to_string(old_rm), 90);
            close_overlay();
            return;
        }
        online_mode = true;
        save_config();
        std::string gm = is_lon_game ? "lon" : "pon";
        std::string pvp_uid = effective_pvp_uid();
        if (pvp_menu_choice == 0) {
            g_pvp.set_preferred_format(pvp_bo3_mode ? pvp::PVP_FORMAT_TRIPLE : pvp::PVP_FORMAT_SINGLE);
            if (g_pvp.create_room(server_url, pvp_uid, player_name, gm)) {
                std::string fmt_tag = g_pvp.is_triple_battle() ? tr(" [三回战]", " [BO3]", " [BO3]") : "";
                show_toast(std::string(tr("已创建房间 #", "部屋作成 #", "Created Room #")) + std::to_string(g_pvp.room_id()) + fmt_tag +
                           tr(" 等待挑战者...", " 相手待機中...", " waiting..."), 180);
                close_overlay();
            } else {
                show_toast(std::string(tr("创建失败: 无法连接 ", "作成失敗: 接続不可 ", "Create failed: ")) + server_url, 120);
            }
        } else {
            uint32_t target_room = 0;
            if (pvp_menu_choice >= 2 && static_cast<size_t>(pvp_menu_choice - 2) < overlay_open_rooms.size()) {
                target_room = overlay_open_rooms[static_cast<size_t>(pvp_menu_choice - 2)].room_id;
            }
            if (g_pvp.join_room(server_url, target_room, pvp_uid, player_name, gm)) {
                show_toast(std::string(tr("已加入 #", "参加 #", "Joined #")) + std::to_string(g_pvp.room_id()) + " VS " + g_pvp.opponent_name(), 150);
                close_overlay();
            } else {
                const std::string& jerr = g_pvp.last_join_error();
                refresh_open_rooms();
                if (jerr == "same_uid") {
                    show_toast(tr("无法加入自己创建的房间", "自分の部屋には参加不可", "Cannot join your own room"), 120);
                } else if (jerr == "network_error") {
                    show_toast(std::string(tr("加入失败: 无法连接 ", "参加失敗: 接続不可 ", "Join failed: ")) + server_url, 120);
                } else {
                    show_toast(std::string(tr("暂无可加入的对战房间 (", "参加可能な部屋なし (", "No open rooms (")) + server_url + ")", 120);
                }
            }
        }
    }

    void handle_overlay_event(const SDL_Event& ev, SDL_Window* win, SDL_Renderer* ren, int scale, bool& quit_game) {
        if (ev.type == SDL_QUIT ||
            ev.type == SDL_APP_TERMINATING ||
            (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) {
            quit_game = true;
            close_overlay();
            return;
        }
        if (ev.type == SDL_APP_WILLENTERBACKGROUND) {
            save_config();
            if (g_runtime) g_runtime->save_sav_overlay_public();
            if (g_audio.dev_id != 0) SDL_PauseAudioDevice(g_audio.dev_id, 1);
            return;
        }
        if (ev.type == SDL_APP_DIDENTERFOREGROUND) {
            if (g_audio.dev_id != 0 && g_pvp.active()) SDL_PauseAudioDevice(g_audio.dev_id, 0);
            return;
        }
        if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED) {
            open_controllers();
            return;
        }
        if (touch.enabled() && ren) {
            int out_w = 0, out_h = 0;
            SDL_GetRendererOutputSize(ren, &out_w, &out_h);
            touch.update_layout(out_w, out_h, show_softkey_bar ? 260 : 240);
            TouchActionDelta td;
            if (touch.handle_event(ev, out_w, out_h, true, td)) {
                if (td.layout_saved) {
                    save_config();
                    show_toast(tr("触控布局已保存", "タッチ配置を保存", "Touch layout saved"), 90);
                }
                for (SDL_Keycode k : td.overlay_keys) {
                    SDL_Event synth{};
                    synth.type = SDL_KEYDOWN;
                    synth.key.keysym.sym = k;
                    handle_overlay_event(synth, win, ren, scale, quit_game);
                    if (!overlay_open) break;
                }
                return;
            }
        }
        if (overlay_text_edit_mode != 0) {
            const bool is_numeric = (overlay_text_edit_mode >= 10);
            const size_t max_len = (overlay_text_edit_mode == 1) ? 44 : (is_numeric ? 6 : 18);
            const bool no_space = (overlay_text_edit_mode == 1 || is_numeric);
            auto append_edit_chars = [&](const char* txt) {
                if (is_numeric) {
                    sanitize_numeric_append(overlay_text_edit_buf, txt, overlay_text_edit_mode == 13, max_len);
                } else {
                    sanitize_append(overlay_text_edit_buf, txt, no_space, max_len);
                }
            };
            if (ev.type == SDL_TEXTINPUT) {
                if (overlay_ignore_next_textinput) {
                    overlay_ignore_next_textinput = false;
                } else {
                    append_edit_chars(ev.text.text);
                }
            } else if (ev.type == SDL_KEYDOWN) {
                overlay_ignore_next_textinput = false;
                SDL_Keycode k = ev.key.keysym.sym;
                uint16_t mod = ev.key.keysym.mod;
                if (k == SDLK_ESCAPE || k == SDLK_F1 || k == SDLK_AC_BACK) {
                    overlay_text_edit_mode = 0;
                    SDL_StopTextInput();
                } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
                    std::string trimmed = trim(overlay_text_edit_buf);
                    if (!trimmed.empty()) {
                        if (overlay_text_edit_mode == 1) {
                            if (trimmed.find(':') == std::string::npos) {
                                trimmed += ":8765";
                            }
                            overlay_text_edit_mode = 0;
                            SDL_StopTextInput();
                            if (!g_pvp.active()) {
                                server_url = trimmed;
                                connect_and_probe_server();
                            } else {
                                show_toast(tr("请先退出当前对战房间再修改地址", "対戦部屋を出てから変更してください", "Leave PvP room before changing server"), 90);
                            }
                        } else if (overlay_text_edit_mode == 2) {
                            player_name = trimmed;
                            save_config();
                            overlay_text_edit_mode = 0;
                            SDL_StopTextInput();
                            show_toast(std::string(tr("玩家昵称已更新: ", "名前を更新: ", "Nickname: ")) + player_name, 90);
                        } else if (is_numeric && trimmed != "-") {
                            int32_t val = static_cast<int32_t>(std::atoi(trimmed.c_str()));
                            std::string msg;
                            switch (overlay_text_edit_mode) {
                                case 10:
                                    assist_cfg.buster_mult = val;
                                    assist_cfg.sanitize();
                                    msg = std::string(tr("洛克炮倍率: ×", "バスター倍率: ×", "Buster Mult: x")) + std::to_string(assist_cfg.buster_mult);
                                    break;
                                case 11:
                                    assist_cfg.damage_taken_pct = val;
                                    assist_cfg.sanitize();
                                    msg = std::string(tr("受伤倍率: ", "被ダメ倍率: ", "Damage Taken: ")) + std::to_string(assist_cfg.damage_taken_pct) + "%";
                                    break;
                                case 12:
                                    assist_cfg.encounter_rate_pct = val;
                                    assist_cfg.sanitize();
                                    msg = std::string(tr("遇敌率: ", "エンカウント率: ", "Encounter Rate: ")) + std::to_string(assist_cfg.encounter_rate_pct) + "%";
                                    break;
                                case 13:
                                    assist_cfg.ex_boss_tier = val;
                                    assist_cfg.sanitize();
                                    msg = (assist_cfg.ex_boss_tier < 0)
                                        ? std::string(tr("EX Boss形态: 自动", "EXボス段階: 自動", "EX Boss Tier: Auto"))
                                        : (std::string(tr("EX Boss形态: V", "EXボス段階: V", "EX Boss Tier: V")) + std::to_string(assist_cfg.ex_boss_tier + 1));
                                    break;
                                case 14:
                                    assist_cfg.zenny_rate_pct = val;
                                    assist_cfg.sanitize();
                                    msg = std::string(tr("金钱倍率: ", "ゼニー倍率: ", "Zenny Rate: ")) + std::to_string(assist_cfg.zenny_rate_pct) + "%";
                                    break;
                                case 15:
                                    assist_cfg.run_speed_pct = val;
                                    assist_cfg.sanitize();
                                    msg = std::string(tr("跑步速度: ", "移動速度: ", "Run Speed: ")) + std::to_string(assist_cfg.run_speed_pct) + "%";
                                    break;
                                case 16:
                                    assist_cfg.custom_gauge_pct = val;
                                    assist_cfg.sanitize();
                                    msg = std::string(tr("自定义槽速度: ", "カスタム速度: ", "Custom Gauge: ")) + std::to_string(assist_cfg.custom_gauge_pct) + "%";
                                    break;
                                default: break;
                            }
                            save_config();
                            overlay_text_edit_mode = 0;
                            SDL_StopTextInput();
                            if (!msg.empty()) show_toast(msg, 90);
                        } else {
                            overlay_text_edit_mode = 0;
                            SDL_StopTextInput();
                        }
                    } else {
                        overlay_text_edit_mode = 0;
                        SDL_StopTextInput();
                    }
                } else if (k == SDLK_BACKSPACE) {
                    if (mod & KMOD_CTRL) overlay_text_edit_buf.clear();
                    else pop_utf8_char(overlay_text_edit_buf);
                } else if (k == SDLK_DELETE) {
                    overlay_text_edit_buf.clear();
                } else if ((mod & KMOD_CTRL) && k == SDLK_v) {
                    if (SDL_HasClipboardText()) {
                        char* clip = SDL_GetClipboardText();
                        if (clip) {
                            append_edit_chars(clip);
                            SDL_free(clip);
                        }
                    }
                }
            }
        } else if (overlay_waiting_bind) {
            if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                SDL_Keycode k = ev.key.keysym.sym;
                int bind_idx = overlay_sel_row - BIND_START_ROW;
                if (k == SDLK_ESCAPE || k == SDLK_F1 || bind_idx < 0 || bind_idx >= ACT_COUNT) {
                    overlay_waiting_bind = false;
                } else if (k == SDLK_BACKSPACE || k == SDLK_DELETE) {
                    if (overlay_sel_col < 2) assign_key_unique(bind_idx, overlay_sel_col, SDLK_UNKNOWN);
                    else assign_pad_unique(bind_idx, SDL_CONTROLLER_BUTTON_INVALID);
                    save_config();
                    overlay_waiting_bind = false;
                } else {
                    int target_slot = (overlay_sel_col < 2) ? overlay_sel_col : 0;
                    assign_key_unique(bind_idx, target_slot, k);
                    save_config();
                    overlay_waiting_bind = false;
                }
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                int bind_idx = overlay_sel_row - BIND_START_ROW;
                if (bind_idx >= 0 && bind_idx < ACT_COUNT) {
                    assign_pad_unique(bind_idx, ev.cbutton.button);
                    overlay_sel_col = 2;
                    save_config();
                }
                overlay_waiting_bind = false;
            } else if (ev.type == SDL_CONTROLLERAXISMOTION &&
                       (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ||
                        ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) &&
                       ev.caxis.value > 20000) {
                int bind_idx = overlay_sel_row - BIND_START_ROW;
                if (bind_idx >= 0 && bind_idx < ACT_COUNT) {
                    int trig_btn = (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) ? PAD_BTN_LT : PAD_BTN_RT;
                    assign_pad_unique(bind_idx, trig_btn);
                    overlay_sel_col = 2;
                    save_config();
                }
                overlay_waiting_bind = false;
            }
        } else {
            auto enter_subpage = [&](int page) {
                overlay_main_sel_row = overlay_sel_row;
                overlay_main_scroll_top = overlay_scroll_top;
                overlay_page = page;
                overlay_sel_row = 0;
                overlay_scroll_top = 0;
            };
            auto exit_subpage = [&]() {
                overlay_page = 0;
                overlay_sel_row = overlay_main_sel_row;
                overlay_scroll_top = overlay_main_scroll_top;
            };
            auto start_num_edit = [&](int mode, int32_t init_val) {
                overlay_text_edit_mode = mode;
                overlay_text_edit_buf = std::to_string(init_val);
                overlay_ignore_next_textinput = true;
                SDL_StartTextInput();
            };

            auto adjust_assist_lr = [&](int dir) {
                static constexpr int32_t kBusterPresets[] = {1, 2, 3, 5, 10, 50, 100};
                static constexpr int32_t kDmgPresets[] = {100, 80, 60, 40, 20, 0};
                static constexpr int32_t kEncPresets[] = {0, 50, 100, 200, 500, 10000};
                static constexpr int32_t kTierPresets[] = {-1, 0, 1, 2, 3};
                static constexpr int32_t kZennyPresets[] = {100, 200, 300, 400, 500, 1000};
                static constexpr int32_t kSpeedPresets[] = {100, 125, 150, 200, 250, 300};
                static constexpr int32_t kCusPresets[] = {100, 200, 300, 500, 1000};
                switch (overlay_sel_row) {
                    case 0:
                        assist_cfg.master_enabled = !assist_cfg.master_enabled;
                        break;
                    case 1:
                        assist_cfg.hotkey_mode = (assist_cfg.hotkey_mode + dir + 2) % 2;
                        break;
                    case 2:
                        assist_cfg.buster_mult = cycle_int_preset(assist_cfg.buster_mult, kBusterPresets, 7, dir);
                        break;
                    case 3:
                        assist_cfg.damage_taken_pct = cycle_int_preset(assist_cfg.damage_taken_pct, kDmgPresets, 6, dir);
                        break;
                    case 4:
                        assist_cfg.encounter_rate_pct = cycle_int_preset(assist_cfg.encounter_rate_pct, kEncPresets, 6, dir);
                        break;
                    case 5:
                        assist_cfg.wild_boss_only = !assist_cfg.wild_boss_only;
                        break;
                    case 6:
                        assist_cfg.show_ex_boss = (assist_cfg.show_ex_boss + dir + 3) % 3;
                        break;
                    case 7:
                        assist_cfg.ex_boss_tier = cycle_int_preset(assist_cfg.ex_boss_tier, kTierPresets, 5, dir);
                        break;
                    case 8:
                        assist_cfg.zenny_rate_pct = cycle_int_preset(assist_cfg.zenny_rate_pct, kZennyPresets, 6, dir);
                        break;
                    case 9:
                        assist_cfg.run_speed_pct = cycle_int_preset(assist_cfg.run_speed_pct, kSpeedPresets, 6, dir);
                        break;
                    case 10:
                        assist_cfg.auto_full_hp = !assist_cfg.auto_full_hp;
                        break;
                    case 11:
                        assist_cfg.always_escape = !assist_cfg.always_escape;
                        break;
                    case 12:
                        assist_cfg.custom_gauge_pct = cycle_int_preset(assist_cfg.custom_gauge_pct, kCusPresets, 5, dir);
                        break;
                    case 13:
                        assist_cfg.drop_rank_mode = (assist_cfg.drop_rank_mode + dir + 3) % 3;
                        break;
                    case 14:
                        assist_cfg.show_assist_hud = !assist_cfg.show_assist_hud;
                        break;
                    default:
                        return;
                }
                assist_cfg.sanitize();
                save_config();
            };

            auto activate_assist_row = [&]() {
                switch (overlay_sel_row) {
                    case 0: case 1: case 5: case 6: case 10: case 11: case 13: case 14:
                        adjust_assist_lr(1);
                        break;
                    case 2: start_num_edit(10, assist_cfg.buster_mult); break;
                    case 3: start_num_edit(11, assist_cfg.damage_taken_pct); break;
                    case 4: start_num_edit(12, assist_cfg.encounter_rate_pct); break;
                    case 7: start_num_edit(13, assist_cfg.ex_boss_tier); break;
                    case 8: start_num_edit(14, assist_cfg.zenny_rate_pct); break;
                    case 9: start_num_edit(15, assist_cfg.run_speed_pct); break;
                    case 12: start_num_edit(16, assist_cfg.custom_gauge_pct); break;
                    case 15:
                        assist_cfg.reset_to_vanilla();
                        save_config();
                        show_toast(tr("已将全部减负辅助恢复原版默认", "アシスト設定を全て初期化しました", "Reset all Assist settings to default"), 90);
                        break;
                    case 16:
                        exit_subpage();
                        break;
                    default: break;
                }
            };

            auto toggle_auto_save = [&]() {
                auto_save_enabled = !auto_save_enabled;
                save_config();
                show_toast(auto_save_enabled
                    ? tr("自动存档: 开启 (切图自动存)", "自動セーブ: ON (エリア切替時)", "Auto-Save: ON (on map change)")
                    : tr("自动存档: 关闭", "自動セーブ: OFF", "Auto-Save: OFF"), 90);
            };

            auto activate_save_row = [&]() {
                switch (overlay_sel_row) {
                    case 0:
                        toggle_auto_save();
                        break;
                    case 1:
                        if (g_pvp.active()) {
                            show_toast(tr("联机对战期间无法读取存档", "対戦中はロードできません", "Cannot load save during PvP"), 90);
                        } else if (g_runtime && g_runtime->has_auto_save()) {
                            g_runtime->request_save_load(2);
                            close_overlay();
                        } else {
                            show_toast(tr("暂无可读取的自动存档", "自動セーブがありません", "No Auto-Save available"), 90);
                        }
                        break;
                    case 2:
                        if (g_pvp.active()) {
                            show_toast(tr("联机对战期间无法读取存档", "対戦中はロードできません", "Cannot load save during PvP"), 90);
                        } else if (g_runtime && g_runtime->has_manual_save()) {
                            g_runtime->request_save_load(1);
                            close_overlay();
                        } else {
                            show_toast(tr("暂无可读取的手动存档", "手動セーブがありません", "No Manual Save available"), 90);
                        }
                        break;
                    case 3:
                        exit_subpage();
                        break;
                    default: break;
                }
            };

            auto adjust_row_lr = [&](int dir) {
                if (overlay_page == 1) {
                    adjust_assist_lr(dir);
                    return;
                }
                if (overlay_page == 2) {
                    if (overlay_sel_row == 0) toggle_auto_save();
                    return;
                }
                if (overlay_sel_row == 0 && !g_pvp.active()) {
                    if (online_mode && !is_probe_inflight()) {
                        uint64_t now = pvp::steady_millis();
                        if (now < last_probe_ms || (now - last_probe_ms) >= 1500ULL) {
                            refresh_open_rooms();
                        }
                    }
                    int max_choices = 2 + static_cast<int>(overlay_open_rooms.size());
                    pvp_menu_choice = (pvp_menu_choice + dir + max_choices) % max_choices;
                } else if (overlay_sel_row == 1) {
                    toggle_pvp_format();
                } else if (overlay_sel_row == 2) {
                    cycle_server_preset(dir);
                } else if (overlay_sel_row == 4) {
                    toggle_net_mode();
                } else if (overlay_sel_row == 5) {
                    {
                        std::lock_guard<std::mutex> lk(g_audio.mtx);
                        g_audio.muted = false;
                        g_audio.master_volume = std::clamp(g_audio.master_volume + dir * 5, 0, 100);
                    }
                    save_config();
                } else if (overlay_sel_row == 6) {
                    cycle_audio_synth(dir);
                } else if (overlay_sel_row == 7) {
                    toggle_fps_mode(dir);
                } else if (overlay_sel_row == 8) {
                    toggle_fps_overlay();
                } else if (overlay_sel_row == 9) {
                    toggle_font_mode();
                } else if (overlay_sel_row == 10) {
                    cycle_active_font(dir);
                } else if (overlay_sel_row == 11) {
                    show_softkey_bar = !show_softkey_bar;
                    apply_softbar_geometry(win, ren, scale);
                    save_config();
                } else if (overlay_sel_row == 12) {
                    toggle_language_mode();
                } else if (overlay_sel_row == ASSIST_ROW_IDX) {
                    enter_subpage(1);
                } else if (overlay_sel_row == SAVE_ROW_IDX) {
                    toggle_auto_save();
                } else if (overlay_sel_row >= BIND_START_ROW && overlay_sel_row < BIND_END_ROW) {
                    overlay_sel_col = (overlay_sel_col + dir + 3) % 3;
                }
            };
            auto activate_row = [&]() {
                if (overlay_page == 1) {
                    activate_assist_row();
                    return;
                }
                if (overlay_page == 2) {
                    activate_save_row();
                    return;
                }
                if (overlay_sel_row == 0) {
                    exec_pvp_action();
                } else if (overlay_sel_row == 1) {
                    toggle_pvp_format();
                } else if (overlay_sel_row == 2) {
                    if (g_pvp.active()) {
                        show_toast(tr("请先退出当前对战房间再修改地址", "対戦部屋を出てから変更してください", "Leave PvP room before changing server"), 90);
                    } else {
                        overlay_text_edit_mode = 1;
                        overlay_text_edit_buf = server_url;
                        overlay_ignore_next_textinput = true;
                        SDL_StartTextInput();
                    }
                } else if (overlay_sel_row == 3) {
                    overlay_text_edit_mode = 2;
                    overlay_text_edit_buf = player_name;
                    overlay_ignore_next_textinput = true;
                    SDL_StartTextInput();
                } else if (overlay_sel_row == 4) {
                    toggle_net_mode();
                } else if (overlay_sel_row == 5) {
                    {
                        std::lock_guard<std::mutex> lk(g_audio.mtx);
                        g_audio.muted = !g_audio.muted;
                    }
                    save_config();
                } else if (overlay_sel_row == 6) {
                    cycle_audio_synth(1);
                } else if (overlay_sel_row == 7) {
                    toggle_fps_mode(1);
                } else if (overlay_sel_row == 8) {
                    toggle_fps_overlay();
                } else if (overlay_sel_row == 9) {
                    toggle_font_mode();
                } else if (overlay_sel_row == 10) {
                    cycle_active_font(1);
                } else if (overlay_sel_row == 11) {
                    show_softkey_bar = !show_softkey_bar;
                    apply_softbar_geometry(win, ren, scale);
                    save_config();
                } else if (overlay_sel_row == 12) {
                    toggle_language_mode();
                } else if (overlay_sel_row == ASSIST_ROW_IDX) {
                    enter_subpage(1);
                } else if (overlay_sel_row == SAVE_ROW_IDX) {
                    enter_subpage(2);
                } else if (overlay_sel_row >= BIND_START_ROW && overlay_sel_row < BIND_END_ROW) {
                    overlay_waiting_bind = true;
                } else if (overlay_sel_row == BIND_END_ROW) {
                    reset_defaults();
                    save_config();
                    show_toast(tr("已恢复默认按键配置", "キー設定を初期化しました", "Controls reset to defaults"));
                } else if (overlay_sel_row == BIND_END_ROW + 1) {
                    close_overlay();
                } else if (collection_mode && overlay_sel_row == BIND_END_ROW + 2) {
                    return_to_launcher_req = true;
                    close_overlay();
                } else if (overlay_sel_row == BIND_END_ROW + (collection_mode ? 3 : 2)) {
                    quit_game = true;
                    close_overlay();
                }
            };

            auto matches_act = [&](int act_idx, SDL_Keycode k) {
                return (binds[act_idx].keys[0] != SDLK_UNKNOWN && binds[act_idx].keys[0] == k) ||
                       (binds[act_idx].keys[1] != SDLK_UNKNOWN && binds[act_idx].keys[1] == k);
            };

            const int cur_total = current_total_rows();
            if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                SDL_Keycode k = ev.key.keysym.sym;
                bool in_bind_rows = (overlay_page == 0 && overlay_sel_row >= BIND_START_ROW && overlay_sel_row < BIND_END_ROW);
                if (k == SDLK_F1) {
                    close_overlay();
                } else if (k == SDLK_ESCAPE || (!in_bind_rows && matches_act(ACT_CANCEL, k))) {
                    if (overlay_page != 0) exit_subpage();
                    else close_overlay();
                } else if (k == SDLK_BACKSPACE && overlay_page != 0) {
                    exit_subpage();
                } else if (k == SDLK_F3) {
                    toggle_fps_mode();
                } else if (k == SDLK_F4) {
                    toggle_language_mode();
                } else if (k == SDLK_F5) {
                    toggle_font_mode();
                } else if (k == SDLK_F6) {
                    toggle_assist_master();
                } else if (k == SDLK_F7) {
                    toggle_assist_buster_quick();
                } else if (k == SDLK_F8) {
                    cycle_assist_encounter_quick();
                } else if (k == SDLK_F10) {
                    toggle_fps_overlay();
                } else if (k == SDLK_UP || matches_act(ACT_UP, k)) {
                    overlay_sel_row = (overlay_sel_row - 1 + cur_total) % cur_total;
                } else if (k == SDLK_DOWN || matches_act(ACT_DOWN, k)) {
                    overlay_sel_row = (overlay_sel_row + 1) % cur_total;
                } else if (k == SDLK_LEFT || matches_act(ACT_LEFT, k)) {
                    adjust_row_lr(-1);
                } else if (k == SDLK_RIGHT || matches_act(ACT_RIGHT, k)) {
                    adjust_row_lr(1);
                } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE ||
                           (!in_bind_rows && matches_act(ACT_SELECT, k))) {
                    activate_row();
                } else if ((k == SDLK_DELETE || k == SDLK_BACKSPACE) && in_bind_rows) {
                    int bind_idx = overlay_sel_row - BIND_START_ROW;
                    if (overlay_sel_col < 2) assign_key_unique(bind_idx, overlay_sel_col, SDLK_UNKNOWN);
                    else assign_pad_unique(bind_idx, SDL_CONTROLLER_BUTTON_INVALID);
                    save_config();
                } else if (k == SDLK_F11) {
                    toggle_fullscreen(win);
                }
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                switch (ev.cbutton.button) {
                    case SDL_CONTROLLER_BUTTON_DPAD_UP:
                        overlay_sel_row = (overlay_sel_row - 1 + cur_total) % cur_total; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                        overlay_sel_row = (overlay_sel_row + 1) % cur_total; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                        adjust_row_lr(-1); break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                        adjust_row_lr(1); break;
                    case SDL_CONTROLLER_BUTTON_A:
                        activate_row(); break;
                    case SDL_CONTROLLER_BUTTON_B:
                        if (overlay_page != 0) exit_subpage();
                        else close_overlay();
                        break;
                    case SDL_CONTROLLER_BUTTON_START:
                        close_overlay(); break;
                    default: break;
                }
            }
        }

        if (overlay_sel_row < overlay_scroll_top) overlay_scroll_top = overlay_sel_row;
        if (overlay_sel_row >= overlay_scroll_top + VISIBLE_ROWS) overlay_scroll_top = overlay_sel_row - VISIBLE_ROWS + 1;
    }

    void render_overlay_onto_display_buf() {
        const UiLang lang = effective_ui_lang();
        bool live_pvp = g_pvp.active();
        ui_fill_rect(0, 0, 240, 240, live_pvp ? 0xB8080C18u : 0xDC080C18u);

        // Title bar
        ui_fill_rect(4, 4, 232, 18, live_pvp ? 0xFF14362Au : 0xFF1A284Au);
        ui_draw_border(4, 4, 232, 18, live_pvp ? 0xFF4CC88Au : 0xFF4F78C8u);
        std::string title;
        if (overlay_page == 1) {
            title = live_pvp
                ? tr("减负设置 (联机PvP期间自动禁用)", "アシスト設定 (PvP中は自動無効)", "Assist (Disabled in PvP)")
                : tr("减负与作弊设置 (Enter手输 / ←→切)", "アシスト設定 (Enter入力 / ←→)", "Assist Settings (Enter / <- ->)");
        } else if (overlay_page == 2) {
            title = tr("存档管理 — 自动存档与手动存档", "セーブ管理 — 自動・手動セーブ", "Save Manager - Auto & Manual");
        } else {
            title = live_pvp
                ? (g_pvp.match_started()
                    ? tr("联机菜单 — 对战后台运行中 (F1关闭)", "通信メニュー — 対戦中 (F1閉じる)", "Online Menu - Match Live (F1)")
                    : tr("联机菜单 — 房间等待中 (F1关闭)", "通信メニュー — 待機中 (F1閉じる)", "Online Menu - Waiting (F1)"))
                : tr("联机对战与模拟器设置 (F1 / Esc)", "通信対戦・エミュレータ設定 (F1)", "NetBattle & Settings (F1 / Esc)");
        }
        ui_draw_text(title, 120 - measure_ui_text(title) / 2, 17, 0xFFFFFFFFu);

        // Dynamic section header
        if (overlay_page == 0 && overlay_sel_row >= BIND_START_ROW && overlay_sel_row < BIND_END_ROW) {
            ui_draw_text(tr("动作", "操作", "Action"), 8,   34, 0xFF8EB0E8u);
            ui_draw_text(tr("键位1", "キー1", "Key 1"), 80,  34, 0xFF8EB0E8u);
            ui_draw_text(tr("键位2", "キー2", "Key 2"), 136, 34, 0xFF8EB0E8u);
            ui_draw_text(tr("手柄", "パッド", "Pad"),   192, 34, 0xFF8EB0E8u);
        } else if (overlay_page == 1) {
            ui_draw_text(tr("减负项目", "アシスト項目", "Assist"), 8, 34, 0xFF8EB0E8u);
            ui_draw_text(tr("当前倍率/状态 (Enter手输)", "現在値/状態 (Enter入力)", "Value (Enter to edit)"), 84, 34, 0xFF8EB0E8u);
        } else if (overlay_page == 2) {
            ui_draw_text(tr("存档项目", "セーブ項目", "Save Slot"), 8, 34, 0xFF8EB0E8u);
            ui_draw_text(tr("状态 / 位置", "状態 / 場所", "Status / Location"), 84, 34, 0xFF8EB0E8u);
        } else {
            ui_draw_text(tr("功能选项", "設定項目", "Option"), 8, 34, 0xFF8EB0E8u);
            ui_draw_text(tr("当前设置 (Enter / ←→)", "現在設定 (Enter / ←→)", "Setting (Enter / <- ->)"), 84, 34, 0xFF8EB0E8u);
        }
        ui_fill_rect(6, 37, 228, 1, 0xFF324672u);

        auto truncate_fit = [&](std::string txt, int max_px) {
            if (measure_ui_text(txt) <= max_px) return txt;
            while (measure_ui_text(txt + "..") > max_px && txt.size() > 3) {
                pop_utf8_char(txt);
            }
            return txt + "..";
        };
        auto fmt_chapter = [&](int32_t sina_no) -> std::string {
            if (lang == UiLang::En) return "Ch." + std::to_string(sina_no);
            return std::string("第") + std::to_string(sina_no) + (lang == UiLang::Jp ? "話" : "章");
        };
        const SaveSlotSummary page2_auto = (overlay_page == 2 && g_runtime) ? g_runtime->get_auto_save_summary() : SaveSlotSummary{};
        const SaveSlotSummary page2_manual = (overlay_page == 2 && g_runtime) ? g_runtime->get_manual_save_summary() : SaveSlotSummary{};

        const int cur_total = current_total_rows();
        // Rows viewport (y = 40 .. 193, 9 rows * 17px)
        for (int vi = 0; vi < VISIBLE_ROWS; ++vi) {
            int r = overlay_scroll_top + vi;
            if (r >= cur_total) break;
            int ry = 40 + vi * 17;
            bool is_sel = (r == overlay_sel_row);
            if (is_sel) {
                ui_fill_rect(5, ry, 226, 16, 0xFF223A6Au);
                ui_draw_border(5, ry, 226, 16, 0xFF5A8AE0u);
            }

            if (overlay_page == 2) {
                std::string label;
                std::string val_str;
                uint32_t vcol = 0xFFD0DCF0u;
                bool centered = false;
                switch (r) {
                    case 0:
                        label = tr("自动存档", "自動セーブ", "Auto-Save");
                        val_str = auto_save_enabled
                            ? tr("< 开启 (切图自动存) >", "< ON (エリア切替時) >", "< ON (On Map Change) >")
                            : tr("< 关闭 >", "< OFF >", "< OFF >");
                        vcol = auto_save_enabled ? 0xFF88FFAAu : 0xFFFF8888u;
                        break;
                    case 1:
                        label = tr("读取自动存档", "自動ロード", "Load Auto");
                        if (page2_auto.exists) {
                            val_str = truncate_fit(fmt_chapter(page2_auto.sina_no) + " " + page2_auto.location_name, 138);
                            vcol = 0xFF74D8FFu;
                        } else {
                            val_str = tr("(暂无自动存档)", "(自動セーブなし)", "(No Auto-Save)");
                            vcol = 0xFF7888A8u;
                        }
                        break;
                    case 2:
                        label = tr("读取手动存档", "手動ロード", "Load Manual");
                        if (page2_manual.exists) {
                            val_str = truncate_fit(fmt_chapter(page2_manual.sina_no) + " " + page2_manual.location_name, 138);
                            vcol = 0xFFFFD874u;
                        } else {
                            val_str = tr("(暂无手动存档)", "(手動セーブなし)", "(No Manual Save)");
                            vcol = 0xFF7888A8u;
                        }
                        break;
                    case 3:
                        val_str = tr("[ 返回主设置菜单 ]", "[ メイン設定に戻る ]", "[ Back to Settings ]");
                        vcol = is_sel ? 0xFF88FFAAu : 0xFFC8D8F8u;
                        centered = true;
                        break;
                }
                if (centered) {
                    ui_draw_text(val_str, 120 - measure_ui_text(val_str) / 2, ry + 12, vcol);
                } else {
                    ui_draw_text(label, 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                    int vx = std::max(84, std::min(92, 228 - measure_ui_text(val_str)));
                    ui_draw_text(val_str, vx, ry + 12, vcol);
                }
                continue;
            }

            if (overlay_page == 1) {
                std::string label;
                std::string val_str;
                uint32_t vcol = 0xFFD0DCF0u;
                bool centered = false;
                switch (r) {
                    case 0:
                        label = tr("辅助总开关", "アシスト有効", "Master");
                        if (assist_cfg.hotkey_mode == 1) {
                            val_str = assist_hold_down
                                ? tr("< 按住F6生效中 >", "< F6長押し有効中 >", "< Active (Hold F6) >")
                                : tr("< 待命(按住F6) >", "< 待機(F6長押し) >", "< Standby (Hold F6) >");
                            vcol = assist_hold_down ? 0xFF88FFAAu : 0xFFFFD874u;
                        } else {
                            val_str = assist_cfg.master_enabled
                                ? tr("< 开启 >", "< ON >", "< ON >")
                                : tr("< 关闭 >", "< OFF >", "< OFF >");
                            vcol = assist_cfg.master_enabled ? 0xFF88FFAAu : 0xFFFF8888u;
                        }
                        break;
                    case 1:
                        label = tr("F6热键模式", "F6キー動作", "F6 Hotkey");
                        val_str = (assist_cfg.hotkey_mode == 1)
                            ? tr("< 按住生效(Hold) >", "< 長押し(Hold) >", "< Hold to Enable >")
                            : tr("< 点按切换(Trigger) >", "< 切替(Toggle) >", "< Toggle On/Off >");
                        vcol = (assist_cfg.hotkey_mode == 1) ? 0xFF74D8FFu : 0xFF88FFAAu;
                        break;
                    case 2:
                        label = tr("洛克炮倍率", "バスター倍率", "Buster Mult");
                        if (assist_cfg.buster_mult == 1) {
                            val_str = tr("< ×1 (原版) >", "< ×1 (標準) >", "< x1 (Default) >");
                            vcol = 0xFF98A8C0u;
                        } else if (assist_cfg.buster_mult == 100) {
                            val_str = tr("< ×100 (百倍炮) >", "< ×100 (MAX) >", "< x100 (MAX) >");
                            vcol = 0xFFFFD874u;
                        } else {
                            val_str = std::string(lang == UiLang::En ? "< x" : "< ×") + std::to_string(assist_cfg.buster_mult) + " >";
                            vcol = 0xFFFFD874u;
                        }
                        break;
                    case 3:
                        label = tr("受伤倍率", "被ダメ倍率", "Dmg Taken");
                        if (assist_cfg.damage_taken_pct == 100) {
                            val_str = tr("< 100% (原版) >", "< 100% (標準) >", "< 100% (Default) >");
                            vcol = 0xFF98A8C0u;
                        } else if (assist_cfg.damage_taken_pct == 0) {
                            val_str = tr("< 0% (无伤) >", "< 0% (無敵) >", "< 0% (No Damage) >");
                            vcol = 0xFF88FFAAu;
                        } else {
                            val_str = "< " + std::to_string(assist_cfg.damage_taken_pct) + "% >";
                            vcol = (assist_cfg.damage_taken_pct < 100) ? 0xFF88FFAAu : 0xFFFF9874u;
                        }
                        break;
                    case 4:
                        label = tr("遇敌率倍率", "エンカ率", "Encounters");
                        if (assist_cfg.encounter_rate_pct == 100) {
                            val_str = tr("< 100% (原版) >", "< 100% (標準) >", "< 100% (Default) >");
                            vcol = 0xFF98A8C0u;
                        } else if (assist_cfg.encounter_rate_pct == 0) {
                            val_str = tr("< 0% (不遇敌) >", "< 0% (遭遇なし) >", "< 0% (None) >");
                            vcol = 0xFF74D8FFu;
                        } else if (assist_cfg.encounter_rate_pct >= 10000) {
                            val_str = tr("< 10000% (步步遇) >", "< 10000% (毎回) >", "< 10000% (Max) >");
                            vcol = 0xFFFFD874u;
                        } else {
                            val_str = "< " + std::to_string(assist_cfg.encounter_rate_pct) + "% >";
                            vcol = 0xFFFFD874u;
                        }
                        break;
                    case 5:
                        label = tr("仅遇野生Boss", "ボス限定", "Boss Only");
                        val_str = assist_cfg.wild_boss_only
                            ? tr("< 开启 (潜行锁定) >", "< ON (ボス限定) >", "< ON (Stealth) >")
                            : tr("< 关闭 >", "< OFF >", "< OFF >");
                        vcol = assist_cfg.wild_boss_only ? 0xFF88FFAAu : 0xFF98A8C0u;
                        break;
                    case 6:
                        label = tr("隐藏EX Boss", "EXボス表示", "EX Boss");
                        if (assist_cfg.show_ex_boss == 0) {
                            val_str = tr("< 关闭 >", "< OFF >", "< OFF >");
                            vcol = 0xFF98A8C0u;
                        } else if (assist_cfg.show_ex_boss == 1) {
                            val_str = tr("< 雷达提示 >", "< レーダー表示 >", "< Radar HUD >");
                            vcol = 0xFF74D8FFu;
                        } else {
                            val_str = tr("< 雷达+无视剧情解锁 >", "< レーダー+強制解放 >", "< Radar + Unlock >");
                            vcol = 0xFFFFD874u;
                        }
                        break;
                    case 7:
                        label = tr("EX Boss形态", "EXボス段階", "EX Tier");
                        if (assist_cfg.ex_boss_tier < 0) {
                            val_str = tr("< 自动 (按存档) >", "< 自動 (進行度) >", "< Auto (Save) >");
                            vcol = 0xFF98A8C0u;
                        } else {
                            static const char* kTierZh[4] = {"V1 (初遇)", "V2 (强化)", "V3 (EX)", "SP (最强)"};
                            static const char* kTierJp[4] = {"V1 (初回)", "V2 (強化)", "V3 (EX)", "SP (最強)"};
                            static const char* kTierEn[4] = {"V1 (Base)", "V2 (Beta)", "V3 (EX)", "SP (Max)"};
                            int tidx = std::clamp(assist_cfg.ex_boss_tier, 0, 3);
                            val_str = std::string("< ") + tr(kTierZh[tidx], kTierJp[tidx], kTierEn[tidx]) + " >";
                            vcol = 0xFFFFD874u;
                        }
                        break;
                    case 8:
                        label = tr("金钱倍率", "ゼニー倍率", "Zenny Rate");
                        val_str = (assist_cfg.zenny_rate_pct == 100)
                            ? tr("< 100% (原版) >", "< 100% (標準) >", "< 100% (Default) >")
                            : ("< " + std::to_string(assist_cfg.zenny_rate_pct) + "% >");
                        vcol = (assist_cfg.zenny_rate_pct == 100) ? 0xFF98A8C0u : 0xFFFFD874u;
                        break;
                    case 9:
                        label = tr("跑步速度", "移動速度", "Run Speed");
                        val_str = (assist_cfg.run_speed_pct == 100)
                            ? tr("< 100% (原版) >", "< 100% (標準) >", "< 100% (Default) >")
                            : ("< " + std::to_string(assist_cfg.run_speed_pct) + "% >");
                        vcol = (assist_cfg.run_speed_pct == 100) ? 0xFF98A8C0u : 0xFF88FFAAu;
                        break;
                    case 10:
                        label = tr("战后自动满血", "戦闘後全回復", "Full HP");
                        val_str = assist_cfg.auto_full_hp ? tr("< 开启 >", "< ON >", "< ON >") : tr("< 关闭 >", "< OFF >", "< OFF >");
                        vcol = assist_cfg.auto_full_hp ? 0xFF88FFAAu : 0xFF98A8C0u;
                        break;
                    case 11:
                        label = tr("必定逃跑成功", "必ず逃走", "Always Run");
                        val_str = assist_cfg.always_escape ? tr("< 开启 >", "< ON >", "< ON >") : tr("< 关闭 >", "< OFF >", "< OFF >");
                        vcol = assist_cfg.always_escape ? 0xFF88FFAAu : 0xFF98A8C0u;
                        break;
                    case 12:
                        label = tr("自定义槽加速", "カスタム速度", "Cust Gauge");
                        val_str = (assist_cfg.custom_gauge_pct == 100)
                            ? tr("< 100% (原版) >", "< 100% (標準) >", "< 100% (Default) >")
                            : ("< " + std::to_string(assist_cfg.custom_gauge_pct) + "% >");
                        vcol = (assist_cfg.custom_gauge_pct == 100) ? 0xFF98A8C0u : 0xFF74D8FFu;
                        break;
                    case 13:
                        label = tr("芯片掉率/评价", "ドロップ評価", "Chip Drops");
                        if (assist_cfg.drop_rank_mode == 0) {
                            val_str = tr("< 原版 >", "< 標準 >", "< Default >");
                            vcol = 0xFF98A8C0u;
                        } else if (assist_cfg.drop_rank_mode == 1) {
                            val_str = tr("< 必掉芯片 >", "< 必ずチップ >", "< Always Chip >");
                            vcol = 0xFF88FFAAu;
                        } else {
                            val_str = tr("< 强制S级+必掉 >", "< Sランク+チップ >", "< S-Rank + Chip >");
                            vcol = 0xFFFFD874u;
                        }
                        break;
                    case 14:
                        label = tr("辅助角标提示", "アシストHUD", "Assist HUD");
                        val_str = assist_cfg.show_assist_hud ? tr("< 开启 >", "< ON >", "< ON >") : tr("< 关闭 >", "< OFF >", "< OFF >");
                        vcol = assist_cfg.show_assist_hud ? 0xFF88FFAAu : 0xFF98A8C0u;
                        break;
                    case 15:
                        val_str = tr("[ 全部恢复原版默认 ]", "[ 全て初期設定に戻す ]", "[ Reset All to Default ]");
                        vcol = is_sel ? 0xFFFFD866u : 0xFFC8D8F8u;
                        centered = true;
                        break;
                    case 16:
                        val_str = tr("[ 返回主设置菜单 ]", "[ メイン設定に戻る ]", "[ Back to Settings ]");
                        vcol = is_sel ? 0xFF88FFAAu : 0xFFC8D8F8u;
                        centered = true;
                        break;
                }
                if (centered) {
                    ui_draw_text(val_str, 120 - measure_ui_text(val_str) / 2, ry + 12, vcol);
                } else {
                    ui_draw_text(label, 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                    int vx = std::max(84, std::min(92, 228 - measure_ui_text(val_str)));
                    ui_draw_text(val_str, vx, ry + 12, vcol);
                }
                continue;
            }

            if (r == 0) {
                ui_draw_text(tr("联机对战", "通信対戦", "NetBattle"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFFFE484u);
                std::string pstr;
                uint32_t pcol = 0xFFFFD874u;
                if (g_pvp.active()) {
                    pstr = g_pvp.match_started()
                        ? (std::string(tr("[ 退出对战 #", "[ 対戦退出 #", "[ Leave Match #")) + std::to_string(g_pvp.room_id()) + " ]")
                        : (std::string(tr("[ 取消等待 #", "[ 待機取消 #", "[ Cancel Room #")) + std::to_string(g_pvp.room_id()) + " ]");
                    pcol = 0xFF88FFAAu;
                } else if (pvp_menu_choice == 0) {
                    pstr = tr("< 创建对战房间 >", "< 対戦部屋を作成 >", "< Create PvP Room >");
                } else if (pvp_menu_choice == 1) {
                    pstr = tr("< 快速加入配对 >", "< クイック対戦 >", "< Quick Match >");
                } else if (static_cast<size_t>(pvp_menu_choice - 2) < overlay_open_rooms.size()) {
                    const auto& rm = overlay_open_rooms[static_cast<size_t>(pvp_menu_choice - 2)];
                    std::string tag = (rm.match_format == pvp::PVP_FORMAT_TRIPLE)
                        ? tr("[3战]", "[BO3]", "[BO3]")
                        : tr("[1战]", "[1戦]", "[1G]");
                    pstr = "< " + tag + "#" + std::to_string(rm.room_id) + " " + rm.host + " >";
                    pcol = 0xFF74D8FFu;
                } else {
                    pstr = tr("< 快速加入配对 >", "< クイック対戦 >", "< Quick Match >");
                }
                int px = std::max(76, std::min(84, 228 - measure_ui_text(pstr)));
                ui_draw_text(pstr, px, ry + 12, pcol);
            } else if (r == 1) {
                ui_draw_text(tr("对战赛制", "対戦形式", "PvP Format"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string fstr;
                uint32_t fcol = 0xFF88FFAAu;
                if (g_pvp.active()) {
                    bool is_bo3 = g_pvp.is_triple_battle();
                    fstr = is_bo3
                        ? tr("三回战 (BO3·三局两胜)", "トリプル (BO3)", "Triple Battle (BO3)")
                        : tr("一回战 (Single)", "シングルバトル", "Single Battle");
                    fcol = is_bo3 ? 0xFFFFD874u : 0xFF88FFAAu;
                } else {
                    fstr = pvp_bo3_mode
                        ? tr("< 三回战 (BO3·三局两胜) >", "< トリプル (BO3) >", "< Triple (BO3) >")
                        : tr("< 一回战 (Single) >", "< シングルバトル >", "< Single Battle >");
                    fcol = pvp_bo3_mode ? 0xFFFFD874u : 0xFF88FFAAu;
                }
                int fx = std::max(64, std::min(84, 228 - measure_ui_text(fstr)));
                ui_draw_text(fstr, fx, ry + 12, fcol);
            } else if (r == 2) {
                ui_draw_text(tr("服务器地址", "サーバー", "Server"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string disp_srv = server_url;
                if (disp_srv.size() > 21) disp_srv = disp_srv.substr(0, 20) + "..";
                std::string ustr = "[" + disp_srv + "]";
                ui_draw_text(ustr, 76, ry + 12, is_sel ? 0xFF88EEFFu : 0xFF74D8FFu);
            } else if (r == 3) {
                ui_draw_text(tr("玩家昵称", "名前", "Nickname"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string nstr = "[" + player_name + "]";
                ui_draw_text(nstr, 84, ry + 12, is_sel ? 0xFFFFEC88u : 0xFF88FFAAu);
            } else if (r == 4) {
                ui_draw_text(tr("通信模式", "通信モード", "Network"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string nstr = online_mode
                    ? tr("< 在线服务器 >", "< オンライン >", "< Online Server >")
                    : tr("< 本地离线模拟 >", "< オフライン模擬 >", "< Offline Sim >");
                ui_draw_text(nstr, 86, ry + 12, online_mode ? 0xFF74D8FFu : 0xFF98A8C0u);
            } else if (r == 5) {
                int vol = 100;
                bool muted = false;
                {
                    std::lock_guard<std::mutex> lk(g_audio.mtx);
                    vol = g_audio.master_volume;
                    muted = g_audio.muted;
                }
                ui_draw_text(tr("主音量", "音量", "Volume"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string vstr = muted
                    ? (std::string(tr("< 静音 (", "< ミュート (", "< Muted (")) + std::to_string(vol) + "%) >")
                    : ("< " + std::to_string(vol) + "% >");
                int vx = std::max(84, std::min(102, 228 - measure_ui_text(vstr)));
                ui_draw_text(vstr, vx, ry + 12, muted ? 0xFFFF8888u : 0xFF88FFAAu);
            } else if (r == 6) {
                ui_draw_text(tr("音乐音源", "音源方式", "Audio Synth"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                int total = g_audio.total_synth_choices();
                bool sf2_on = g_audio.is_sf2_mode();
                std::string dname = g_audio.current_synth_display_name();
                std::string astr;
                if (total > 1) {
                    int pos = g_audio.current_synth_choice_pos() + 1;
                    astr = "< " + dname + " (" + std::to_string(pos) + "/" + std::to_string(total) + ") >";
                } else {
                    astr = dname;
                }
                int ax = std::max(78, std::min(84, 228 - measure_ui_text(astr)));
                ui_draw_text(astr, ax, ry + 12, sf2_on ? 0xFF88FFAAu : 0xFFFFD874u);
            } else if (r == 7) {
                ui_draw_text(tr("帧率模式", "FPS設定", "Frame Rate"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string fstr;
                uint32_t fcol = 0xFFFFD874u;
                if (!high_fps_mode) {
                    fstr = tr("< 15 FPS 原版帧率 >", "< 15 FPS (標準) >", "< 15 FPS (Orig) >");
                    fcol = 0xFFFFD874u;
                } else if (gba_feel_mode) {
                    fstr = tr("< 60 Hz GBA手感 >", "< 60 Hz (GBA操作) >", "< 60 Hz (GBA Feel) >");
                    fcol = 0xFF74EEFFu;
                } else {
                    fstr = tr("< 60 FPS 画面插值 >", "< 60 FPS (補間) >", "< 60 FPS (Smooth) >");
                    fcol = 0xFF88FFAAu;
                }
                ui_draw_text(fstr, 84, ry + 12, fcol);
            } else if (r == 8) {
                ui_draw_text(tr("FPS显示", "FPS表示", "FPS Overlay"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string ostr = show_fps_overlay
                    ? tr("< 开启 (右上角) >", "< ON (右上表示) >", "< ON (Top-Right) >")
                    : tr("< 关闭 >", "< OFF >", "< OFF >");
                ui_draw_text(ostr, 84, ry + 12, show_fps_overlay ? 0xFF88FFAAu : 0xFF98A8C0u);
            } else if (r == 9) {
                ui_draw_text(tr("字体模式", "フォント方式", "Font Mode"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string fmstr = hd_font_mode
                    ? tr("< 高清平滑 (HD) >", "< HD滑らか >", "< HD Smooth >")
                    : tr("< 原版像素 (12px) >", "< ドット (12px) >", "< Pixel (12px) >");
                ui_draw_text(fmstr, 84, ry + 12, hd_font_mode ? 0xFF74D8FFu : 0xFFFFD874u);
            } else if (r == 10) {
                ui_draw_text(tr("当前字体", "使用フォント", "Active Font"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                size_t cnt = g_ft.selectable_font_count(hd_font_mode);
                std::string dname = g_ft.current_font_display_name(hd_font_mode, lang);
                std::string fstr;
                if (cnt > 1) {
                    size_t pos = g_ft.current_selectable_pos(hd_font_mode) + 1;
                    fstr = "< " + dname + " (" + std::to_string(pos) + "/" + std::to_string(cnt) + ") >";
                } else {
                    fstr = dname;
                }
                int fx = std::max(78, std::min(84, 228 - measure_ui_text(fstr)));
                ui_draw_text(fstr, fx, ry + 12, hd_font_mode ? 0xFF88EEFFu : 0xFFFFE088u);
            } else if (r == 11) {
                ui_draw_text(tr("底部软键栏", "ソフトキー欄", "Softkey Bar"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string sstr = show_softkey_bar
                    ? tr("< 开启 >", "< ON >", "< ON >")
                    : tr("< 关闭 >", "< OFF >", "< OFF >");
                ui_draw_text(sstr, 110, ry + 12, show_softkey_bar ? 0xFF88FFAAu : 0xFF98A8C0u);
            } else if (r == 12) {
                if (is_en_rom) {
                    ui_draw_text("Language", 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                    ui_draw_text("English (Fan EN ROM)", 84, ry + 12, 0xFF74D8FFu);
                } else {
                    ui_draw_text(tr("语言/汉化", "言語設定", "Language"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                    std::string lstr;
                    uint32_t lcol = 0xFF98A8C0u;
                    if (lang_mode == loc::LangMode::Orig) {
                        lstr = tr("< 日文原版 (JP) >", "< 日本語 (JP) >", "< Japanese (JP) >");
                        lcol = 0xFF98A8C0u;
                    } else if (g_loc.has_loaded_pack() && g_loc.has_any_translations()) {
                        lstr = tr("< 简体中文 (", "< 中国語 (", "< Chinese (") + std::to_string(g_loc.total_translated_count()) + tr("条) >", "件) >", ") >");
                        lcol = 0xFF88FFAAu;
                    } else {
                        lstr = tr("< 简体中文 (未放字表) >", "< 日本語 (翻訳なし) >", "< No ZH Pack >");
                        lcol = 0xFFFFD874u;
                    }
                    ui_draw_text(lstr, 84, ry + 12, lcol);
                }
            } else if (r == ASSIST_ROW_IDX) {
                ui_draw_text(tr("减负辅助", "アシスト", "Assist"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFFFE484u);
                int cnt = assist_cfg.active_cheat_count();
                std::string astr = (cnt > 0)
                    ? (std::string(tr("[ 进入设置 (已开", "[ 設定を開く (", "[ Open Assist (")) + std::to_string(cnt) + tr("项) > ]", "件ON) > ]", " ON) > ]"))
                    : tr("[ 进入减负与作弊设置 > ]", "[ アシスト設定を開く > ]", "[ Assist & Cheats > ]");
                uint32_t acol = (cnt > 0) ? 0xFFFFD874u : 0xFF74D8FFu;
                ui_draw_text(astr, 84, ry + 12, acol);
            } else if (r == SAVE_ROW_IDX) {
                ui_draw_text(tr("存档管理", "セーブ管理", "Save Data"), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFFFE484u);
                std::string sstr = auto_save_enabled
                    ? tr("[ 自动存档:开 / 读档 > ]", "[ 自動:ON / ロード > ]", "[ Auto:ON / Load > ]")
                    : tr("[ 自动存档:关 / 读档 > ]", "[ 自動:OFF / ロード > ]", "[ Auto:OFF / Load > ]");
                uint32_t scol = auto_save_enabled ? 0xFF74D8FFu : 0xFF98A8C0u;
                ui_draw_text(sstr, 84, ry + 12, scol);
            } else if (r >= BIND_START_ROW && r < BIND_END_ROW) {
                int bi = r - BIND_START_ROW;
                ui_draw_text(binds[bi].label(lang), 8, ry + 12, is_sel ? 0xFFFFFFFFu : 0xFFD0DCF0u);
                std::string cols[3] = {
                    short_key_name(binds[bi].keys[0]),
                    short_key_name(binds[bi].keys[1]),
                    short_pad_name(binds[bi].pad_btn)
                };
                int cx[3] = {74, 130, 186};
                int cw[3] = {52, 52, 42};
                for (int c = 0; c < 3; ++c) {
                    bool cell_sel = is_sel && (overlay_sel_col == c);
                    if (cell_sel) {
                        ui_fill_rect(cx[c], ry + 1, cw[c], 14, 0xFF345898u);
                        ui_draw_border(cx[c], ry + 1, cw[c], 14, 0xFFFFD24Cu);
                    }
                    int tw = measure_ui_text(cols[c]);
                    uint32_t tcol = (cols[c] == "---") ? 0xFF687898u : (cell_sel ? 0xFFFFEC88u : 0xFFE8F0FFu);
                    ui_draw_text(cols[c], cx[c] + (cw[c] - tw) / 2, ry + 12, tcol);
                }
            } else if (r == BIND_END_ROW) {
                std::string lbl = tr("[ 恢复默认按键配置 ]", "[ キー設定を初期化 ]", "[ Reset Controls to Default ]");
                ui_draw_text(lbl, 120 - measure_ui_text(lbl) / 2, ry + 12, is_sel ? 0xFFFFD866u : 0xFFC8D8F8u);
            } else if (r == BIND_END_ROW + 1) {
                std::string lbl = tr("[ 返回游戏 (Resume) ]", "[ ゲームに戻る (Resume) ]", "[ Resume Game ]");
                ui_draw_text(lbl, 120 - measure_ui_text(lbl) / 2, ry + 12, is_sel ? 0xFF88FFAAu : 0xFFC8D8F8u);
            } else if (collection_mode && r == BIND_END_ROW + 2) {
                std::string lbl = tr("[ 返回合集启动器 ]", "[ ランチャーに戻る ]", "[ Return to Launcher ]");
                ui_draw_text(lbl, 120 - measure_ui_text(lbl) / 2, ry + 12, is_sel ? 0xFF74D8FFu : 0xFFC8D8F8u);
            } else if (r == BIND_END_ROW + (collection_mode ? 3 : 2)) {
                std::string lbl = tr("[ 保存进度并退出 ]", "[ セーブして終了 ]", "[ Save & Quit ]");
                ui_draw_text(lbl, 120 - measure_ui_text(lbl) / 2, ry + 12, is_sel ? 0xFFFF8888u : 0xFFE8B8B8u);
            }
        }

        // Detail Info Box on Save Management page
        if (overlay_page == 2) {
            ui_fill_rect(6, 114, 224, 76, 0xCC0D1628u);
            ui_draw_border(6, 114, 224, 76, 0xFF3E5E98u);
            if (overlay_sel_row == 1 || overlay_sel_row == 2) {
                const bool sel_auto = (overlay_sel_row == 1);
                const SaveSlotSummary& sel_sum = sel_auto ? page2_auto : page2_manual;
                const SaveSlotSummary& other_sum = sel_auto ? page2_manual : page2_auto;
                std::string hdr = sel_auto
                    ? tr("自动存档 (切图自动记录)", "自動セーブ (エリア切替時)", "Auto-Save (on map change)")
                    : tr("手动存档 (菜单手动保存)", "手動セーブ (PETメニュー)", "Manual Save (PET menu)");
                ui_draw_text(hdr, 12, 129, sel_auto ? 0xFF74D8FFu : 0xFFFFD874u);
                bool show_latest = sel_sum.exists && other_sum.exists && sel_sum.timestamp > 0 &&
                                   (sel_sum.timestamp > other_sum.timestamp ||
                                    (sel_sum.timestamp == other_sum.timestamp && sel_auto));
                if (show_latest) {
                    std::string tag = tr("[最新]", "[最新]", "[NEW]");
                    ui_draw_text(tag, 224 - measure_ui_text(tag), 129, 0xFF88FFAAu);
                }
                if (sel_sum.exists) {
                    std::string loc_line = truncate_fit(
                        std::string(tr("进度: ", "進行: ", "Area: ")) + fmt_chapter(sel_sum.sina_no) + "  " + sel_sum.location_name, 212);
                    std::string stat_line = "HP: " + std::to_string(sel_sum.now_hp) + "/" + std::to_string(sel_sum.max_hp) +
                                            "   Zenny: " + std::to_string(sel_sum.zenny) + "Z";
                    std::string time_line = std::string(tr("保存时间: ", "保存日時: ", "Saved: ")) + format_save_timestamp(sel_sum.timestamp);
                    ui_draw_text(loc_line, 12, 147, 0xFFE8F0FFu);
                    ui_draw_text(stat_line, 12, 165, 0xFFB8D4F8u);
                    ui_draw_text(time_line, 12, 183, 0xFF90A8C8u);
                } else {
                    ui_draw_text(tr("状态: 尚未创建存档", "状態: セーブデータなし", "Status: Empty slot"), 12, 152, 0xFF98A8C0u);
                    ui_draw_text(sel_auto
                        ? tr("开启自动存档并在场景切换时自动记录", "自動セーブONでマップ切替時に保存", "Enable Auto-Save to save on map change")
                        : tr("请在游戏中打开PET菜单手动存档", "ゲーム内のPETメニューで手動セーブ", "Save manually from the in-game PET menu"),
                                 12, 170, 0xFF788CA8u);
                }
            } else {
                ui_draw_text(tr("双槽独立存档说明:", "2スロット独立セーブ:", "Dual-Slot Save Info:"), 12, 134, 0xFF74D8FFu);
                ui_draw_text(tr("场景/地图切换时自动存入独立自动槽位", "マップ切替時に自動スロットへ保存", "Auto-saves separately on map change."), 12, 152, 0xFFD0DCF0u);
                ui_draw_text(tr("不会覆盖手动存档，普通战后不自动保存", "手動セーブは上書きされません", "Never overwrites your manual save."), 12, 170, 0xFFA4BCE4u);
            }
        }

        // Scrollbar track on right edge
        if (cur_total > VISIBLE_ROWS) {
            ui_fill_rect(233, 40, 3, VISIBLE_ROWS * 17, 0xFF182238u);
            int sb_h = std::max(14, (VISIBLE_ROWS * 17 * VISIBLE_ROWS) / cur_total);
            int sb_y = 40 + ((VISIBLE_ROWS * 17 - sb_h) * overlay_scroll_top) / std::max(1, cur_total - VISIBLE_ROWS);
            ui_fill_rect(233, sb_y, 3, sb_h, 0xFF6894E0u);
        }

        // Footer instructions
        auto draw_footer_centered = [&](const char* txt, int y, uint32_t col) {
            std::string s(txt);
            ui_draw_text(s, std::max(2, 120 - measure_ui_text(s) / 2), y, col);
        };
        ui_fill_rect(6, 196, 228, 1, 0xFF324672u);
        if (overlay_page == 2) {
            if (live_pvp) {
                draw_footer_centered(tr("联机PvP期间禁用读档 | Esc/取消:返回", "PvP中はロード不可 | Esc:戻る", "Disabled in PvP | Esc: Back"), 211, 0xFFFFB060u);
            } else if (overlay_sel_row == 0) {
                draw_footer_centered(tr("Enter/←→:开关自动存档  Esc:返回主菜单", "Enter/←→:自動セーブ切替  Esc:戻る", "Enter/<- ->: Toggle  Esc: Back"), 211, 0xFF88FFAAu);
            } else if (overlay_sel_row == 1 || overlay_sel_row == 2) {
                draw_footer_centered(tr("Enter:立即读取所选存档  Esc:返回主菜单", "Enter:選択セーブをロード  Esc:戻る", "Enter: Load Selected  Esc: Back"), 211, 0xFF74D8FFu);
            } else {
                draw_footer_centered(tr("Enter:返回主设置菜单  Esc/取消:返回", "Enter:メイン設定へ  Esc:戻る", "Enter: Back to Settings"), 211, 0xFFA4BCE4u);
            }
            draw_footer_centered(tr("自动档与手动档独立存储，互不覆盖", "自動・手動セーブは独立保存", "Auto & Manual saves are stored separately"), 227, 0xFF849AC0u);
        } else if (overlay_page == 1) {
            if (overlay_sel_row == 2 || overlay_sel_row == 3) {
                draw_footer_centered(tr("Enter:手输数值  ←→:预设  (影响排行记录)", "Enter:数値入力 ←→:切替 (ランク無効)", "Enter: Edit  <- ->: Preset (No Rank)"), 211, 0xFFFFB060u);
            } else if (overlay_sel_row == 4 || overlay_sel_row == 7 || overlay_sel_row == 8 ||
                       overlay_sel_row == 9 || overlay_sel_row == 12) {
                draw_footer_centered(tr("Enter:手动输入数值  ←→:预设档位切换", "Enter:数値入力  ←→:プリセット切替", "Enter: Custom Value  <- ->: Preset"), 211, 0xFF88EEFFu);
            } else {
                draw_footer_centered(tr("Enter/←→:切换开关  Esc/取消:返回主菜单", "Enter/←→:切替  Esc:メインへ戻る", "Enter/<- ->: Toggle  Esc: Back"), 211, 0xFFA4BCE4u);
            }
            draw_footer_centered(tr("联机PvP自动禁用 | F6总开关 F7炮 F8遇敌", "PvP中無効 | F6有効 F7砲 F8エンカ", "Off in PvP | F6:All F7:Bstr F8:Enc"), 227, 0xFF849AC0u);
        } else {
            if (overlay_sel_row == 1) {
                if (live_pvp) {
                    draw_footer_centered(tr("当前房间赛制已锁定 (退出房间后可修改)", "対戦中は形式変更不可 (退出後可)", "Locked during match (leave room first)"), 211, 0xFF88FFAAu);
                } else {
                    draw_footer_centered(tr("←→/Enter:切换 一回战 / 三回战(BO3)", "←→/Enter:シングル / トリプル切替", "<- ->/Enter: Single / Triple (BO3)"), 211, 0xFFFFD874u);
                }
            } else if (overlay_sel_row == 2) {
                draw_footer_centered(tr("Enter:手动输入/粘贴地址  ←→:预设切换", "Enter:アドレス入力/貼付  ←→:切替", "Enter: Edit/Paste URL  <- ->: Preset"), 211, 0xFF88EEFFu);
            } else if (overlay_sel_row == 3) {
                draw_footer_centered(tr("Enter:输入/粘贴昵称 (自动保存)", "Enter:名前入力/貼付 (自動保存)", "Enter: Edit/Paste Nickname"), 211, 0xFFFFEC88u);
            } else if (overlay_sel_row == 6) {
                draw_footer_centered(tr("←→/Enter:切换波表SF2/怀旧FM (即时生效)", "←→/Enter:SF2/FM音源切替 (即時反映)", "<- ->/Enter: Switch SF2 / FM Synth"), 211, 0xFF88FFAAu);
            } else if (overlay_sel_row == 8) {
                draw_footer_centered(tr("←→/Enter:开关实时FPS/逻辑帧/耗时显示 (F10)", "←→/Enter:リアルタイムFPS/遅延表示 (F10)", "<- ->/Enter: Show live FPS & spike ms (F10)"), 211, 0xFF88FFAAu);
            } else if (overlay_sel_row == 10) {
                draw_footer_centered(tr("←→/Enter:切换当前模式字体 (即时生效)", "←→/Enter:フォント切替 (即時反映)", "<- ->/Enter: Switch Active Font"), 211, 0xFF74D8FFu);
            } else if (overlay_sel_row == ASSIST_ROW_IDX) {
                draw_footer_centered(tr("Enter:进入百倍炮/减伤/Boss潜行等设置", "Enter:バスター/被ダメ/ボス設定へ", "Enter: Buster / Dmg / Boss Assist"), 211, 0xFFFFD874u);
            } else if (overlay_sel_row == SAVE_ROW_IDX) {
                draw_footer_centered(tr("←→:开关自动存档  Enter:进入读档管理", "←→:自動セーブ切替  Enter:管理へ", "<- ->: Auto-Save  Enter: Save Manager"), 211, 0xFF74D8FFu);
            } else if (overlay_sel_row == 0) {
                if (live_pvp) {
                    draw_footer_centered(tr("Enter:立即退出房间   F1/Esc:继续对战", "Enter:部屋を退出   F1/Esc:対戦続行", "Enter: Leave Room   F1/Esc: Resume"), 211, 0xFF88FFAAu);
                } else {
                    draw_footer_centered(tr("←→:建房/快速配对/选房  Enter:出发!", "←→:作成/クイック/選択  Enter:決定!", "<- ->: Create/Quick/Room  Enter: Go!"), 211, 0xFFFFE484u);
                }
            } else {
                draw_footer_centered(tr("↑↓:选择  ←→:切换  Enter:确认/改键", "↑↓:選択  ←→:切替  Enter:決定/変更", "Up/Dn:Move  <- ->:Set  Enter:OK/Bind"), 211, 0xFFA4BCE4u);
            }
            draw_footer_centered(tr("F3帧 F4汉 F5字 F6辅 F7炮 F8遇 F11全屏", "F3枠 F4言 F5字 F6補 F7砲 F8敵 F11全画", "F3:FPS F4:Lang F5:Font F6:Ast F11:Full"), 227, 0xFF849AC0u);
        }

        // Text / numeric input modal popup
        if (overlay_text_edit_mode != 0) {
            ui_fill_rect(8, 62, 224, 106, 0xF60C162Cu);
            ui_draw_border(8, 62, 224, 106, 0xFF68B8FFu);
            std::string hdr;
            switch (overlay_text_edit_mode) {
                case 1:  hdr = tr("输入服务器地址 (IP:端口)", "サーバーアドレス (IP:ポート)", "Server Address (host:port)"); break;
                case 2:  hdr = tr("输入联机玩家昵称", "プレイヤー名を入力", "Enter Player Nickname"); break;
                case 10: hdr = tr("输入洛克炮倍率 (1 ~ 9999)", "バスター倍率 (1 ~ 9999)", "Buster Multiplier (1 - 9999)"); break;
                case 11: hdr = tr("输入受伤倍率% (0无伤 ~ 500)", "被ダメ倍率% (0無敵 ~ 500)", "Damage Taken % (0 - 500)"); break;
                case 12: hdr = tr("输入遇敌率% (0~10000)", "エンカウント率% (0 ~ 10000)", "Encounter Rate % (0 - 10000)"); break;
                case 13: hdr = tr("输入EX Boss形态 (-1自动 / 0~3)", "EXボス段階 (-1自動 / 0~3)", "EX Boss Tier (-1 Auto / 0-3)"); break;
                case 14: hdr = tr("输入金钱倍率% (0 ~ 10000)", "ゼニー倍率% (0 ~ 10000)", "Zenny Multiplier % (0 - 10000)"); break;
                case 15: hdr = tr("输入跑步速度% (50 ~ 500)", "移動速度% (50 ~ 500)", "Run Speed % (50 - 500)"); break;
                case 16: hdr = tr("输入自定义槽速度% (50 ~ 10000)", "カスタム速度% (50 ~ 10000)", "Custom Gauge % (50 - 10000)"); break;
                default: hdr = tr("输入数值", "数値を入力", "Enter Value"); break;
            }
            ui_draw_text(hdr, 120 - measure_ui_text(hdr) / 2, 82, 0xFFFFE070u);

            ui_fill_rect(16, 94, 208, 24, 0xFF060B18u);
            ui_draw_border(16, 94, 208, 24, 0xFF88D8FFu);
            std::string cursor_txt = overlay_text_edit_buf + "_";
            while (measure_ui_text(cursor_txt) > 198 && cursor_txt.size() > 2) {
                cursor_txt.erase(0, 1);
            }
            ui_draw_text(cursor_txt, 22, 111, 0xFFFFFFFFu);

            std::string h1 = (overlay_text_edit_mode >= 10)
                ? tr("请直接输入数字 (支持 Ctrl+V 粘贴)", "数字を入力 (Ctrl+Vで貼付可)", "Type digits (Ctrl+V to paste)")
                : tr("支持直接打字或 Ctrl+V 粘贴剪贴板", "直接入力またはCtrl+Vで貼付可", "Type text or Ctrl+V to paste");
            std::string h2 = tr("Enter:保存  Bksp:退格  Esc:取消", "Enter:保存  Bksp:削除  Esc:取消", "Enter:Save  Bksp:Del  Esc:Cancel");
            ui_draw_text(h1, 120 - measure_ui_text(h1) / 2, 136, 0xFF88CCFFu);
            ui_draw_text(h2, 120 - measure_ui_text(h2) / 2, 155, 0xFFA0B8E0u);
        }

        // Waiting for key modal popup
        if (overlay_waiting_bind && overlay_page == 0 &&
            overlay_sel_row >= BIND_START_ROW && overlay_sel_row < BIND_END_ROW) {
            int bi = overlay_sel_row - BIND_START_ROW;
            ui_fill_rect(12, 72, 216, 86, 0xF4101830u);
            ui_draw_border(12, 72, 216, 86, 0xFFFFD24Cu);
            std::string p1 = std::string(tr("正在设置: ", "キー設定: ", "Binding: ")) + binds[bi].label(lang);
            std::string p2 = tr("请按下键盘按键或手柄按钮...", "キーまたはパッドボタンを押す...", "Press any key or gamepad button...");
            std::string p3 = tr("Esc:取消   Backspace:清空槽位", "Esc:取消   Backspace:解除", "Esc: Cancel   Backspace: Clear");
            ui_draw_text(p1, 120 - measure_ui_text(p1) / 2, 95,  0xFFFFE070u);
            ui_draw_text(p2, 120 - measure_ui_text(p2) / 2, 118, 0xFFFFFFFFu);
            ui_draw_text(p3, 120 - measure_ui_text(p3) / 2, 142, 0xFFA0B8E0u);
        }
    }

    // Blocking pause modal used ONLY in single-player (!g_pvp.active()).
    // Returns true if user chose "Save & Quit".
    bool run_pause_config_modal(SDL_Window* win, SDL_Renderer* ren, SDL_Texture* tex_pix, SDL_Texture* tex_hd,
                                const uint32_t* game_fb, const uint32_t* game_pix_text, const uint32_t* game_hd_text,
                                int cur_hd_scale, int scale) {
        if (!win || !ren || (!tex_pix && !tex_hd)) return false;
        auto pause_t0 = std::chrono::steady_clock::now();
        if (g_audio.dev_id != 0) SDL_PauseAudioDevice(g_audio.dev_id, 1);

        open_overlay(true);
        bool quit_game = false;

        while (overlay_open) {
            if (g_quit_signal.load(std::memory_order_relaxed)) {
                quit_game = true;
                close_overlay();
                break;
            }
            poll_async_probe();
            maybe_periodic_room_refresh();
            if (g_pvp.poll_udp()) {
                show_toast(std::string(tr("对战配对成功! VS ", "マッチング成立! VS ", "Match found! VS ")) + g_pvp.opponent_name(), 150);
                close_overlay();
                break;
            }
            if (g_pvp.active() && !g_pvp.match_started() && g_pvp.peer_disconnected()) {
                g_pvp.close_udp();
                show_toast(tr("房间已超时或对手已离开", "部屋タイムアウト/相手退出", "Room timed out or peer left"), 150);
            }
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                handle_overlay_event(ev, win, ren, scale, quit_game);
                if (!overlay_open) break;
            }
            if (!overlay_open) break;

            compose_display_buffer(game_fb, game_pix_text, game_hd_text, cur_hd_scale, 0, true);
            present_sdl_frame(ren, tex_pix, tex_hd);
            SDL_Delay(16);
        }

        close_overlay();
        uploaded_scene_sig = 0;
        fps_tracker.pause_break();
        if (g_audio.dev_id != 0) SDL_PauseAudioDevice(g_audio.dev_id, 0);
        auto pause_t1 = std::chrono::steady_clock::now();
        paused_duration_ms += std::chrono::duration_cast<std::chrono::milliseconds>(pause_t1 - pause_t0).count();
        return quit_game;
    }
};

static UiInputManager g_ui;

// ============================================================================
// 60 FPS Display-List Sub-Frame Motion Interpolator (with 60/15 FPS Switch)
// ============================================================================
struct SurfaceTarget {
    uint32_t* gfx = nullptr;
    uint32_t* pix_text = nullptr;
    uint32_t* hd_text = nullptr;
    int w = 0;
    int h = 0;
    int hd_scale = 3;
    uint8_t* hd_dirty_rows = nullptr; // Optional 240-byte per-row dirty flags (screen-sized surfaces)
    bool* hd_any_dirty = nullptr;
};

static void clear_hd_dirty_rows(uint32_t* hd_buf, int w, int hd_scale, uint8_t* dirty_rows, bool* any_dirty) {
    if (!hd_buf || !dirty_rows || !any_dirty || !*any_dirty) return;
    const size_t band = static_cast<size_t>(w * hd_scale) * static_cast<size_t>(hd_scale);
    for (int y = 0; y < 240; ++y) {
        if (dirty_rows[y]) {
            std::memset(hd_buf + static_cast<size_t>(y) * band, 0, band * sizeof(uint32_t));
            dirty_rows[y] = 0;
        }
    }
    *any_dirty = false;
}

static void sync_hd_dirty_rows(uint32_t* dst_hd, uint8_t* dst_rows, bool& dst_any,
                               const uint32_t* src_hd, const uint8_t* src_rows, bool src_any,
                               int hd_scale) {
    if (!dst_hd) return;
    const size_t band = static_cast<size_t>(240 * hd_scale) * static_cast<size_t>(hd_scale);
    if (!src_hd || !src_any) {
        clear_hd_dirty_rows(dst_hd, 240, hd_scale, dst_rows, &dst_any);
        return;
    }
    bool any_now = false;
    for (int y = 0; y < 240; ++y) {
        const size_t off = static_cast<size_t>(y) * band;
        if (src_rows && src_rows[y]) {
            std::memcpy(dst_hd + off, src_hd + off, band * sizeof(uint32_t));
            dst_rows[y] = 1;
            any_now = true;
        } else if (dst_rows[y]) {
            std::memset(dst_hd + off, 0, band * sizeof(uint32_t));
            dst_rows[y] = 0;
        }
    }
    dst_any = any_now;
}

static void attenuate_text_rect(uint32_t* pix_buf, uint32_t* hd_buf, int w, int h, int hd_scale,
                                int rx, int ry, int rw, int rh, uint32_t cover_alpha,
                                const uint8_t* hd_dirty_rows = nullptr, bool hd_any_dirty = true) {
    if (rw <= 0 || rh <= 0 || cover_alpha == 0u) return;
    int y0 = std::max(0, ry), y1 = std::min(h, ry + rh);
    int x0 = std::max(0, rx), x1 = std::min(w, rx + rw);
    for (int y = y0; y < y1; ++y) {
        bool do_hd = hd_buf && hd_any_dirty && (!hd_dirty_rows || (y < 240 && hd_dirty_rows[y] != 0));
        for (int x = x0; x < x1; ++x) {
            if (pix_buf) attenuate_pm(pix_buf[y * w + x], cover_alpha);
            if (do_hd) attenuate_hd_block(hd_buf, w, h, hd_scale, x, y, cover_alpha);
        }
    }
}

static void attenuate_text_border(uint32_t* pix_buf, uint32_t* hd_buf, int w, int h, int hd_scale,
                                  int rx, int ry, int rw, int rh, uint32_t cover_alpha,
                                  const uint8_t* hd_dirty_rows = nullptr, bool hd_any_dirty = true) {
    if (rw <= 0 || rh <= 0 || cover_alpha == 0u) return;
    attenuate_text_rect(pix_buf, hd_buf, w, h, hd_scale, rx, ry, rw, 1, cover_alpha, hd_dirty_rows, hd_any_dirty);
    if (rh > 1) attenuate_text_rect(pix_buf, hd_buf, w, h, hd_scale, rx, ry + rh - 1, rw, 1, cover_alpha, hd_dirty_rows, hd_any_dirty);
    if (rh > 2) {
        attenuate_text_rect(pix_buf, hd_buf, w, h, hd_scale, rx, ry + 1, 1, rh - 2, cover_alpha, hd_dirty_rows, hd_any_dirty);
        if (rw > 1) attenuate_text_rect(pix_buf, hd_buf, w, h, hd_scale, rx + rw - 1, ry + 1, 1, rh - 2, cover_alpha, hd_dirty_rows, hd_any_dirty);
    }
}

static void blit_rect_surface(const SurfaceTarget& dst, bool fill,
                              int rx, int ry, int rw, int rh, uint32_t col) {
    if (!dst.gfx || rw <= 0 || rh <= 0) return;
    const bool hd_active = dst.hd_text && (!dst.hd_any_dirty || *dst.hd_any_dirty);
    auto clear_px = [&](int x, int y) {
        if (x < 0 || x >= dst.w || y < 0 || y >= dst.h) return;
        dst.gfx[y * dst.w + x] = col;
        if (dst.pix_text) dst.pix_text[y * dst.w + x] = 0u;
        if (hd_active && (!dst.hd_dirty_rows || (y < 240 && dst.hd_dirty_rows[y]))) {
            clear_hd_block(dst.hd_text, dst.w, dst.h, dst.hd_scale, x, y);
        }
    };
    if (fill) {
        int y0 = std::max(0, ry), y1 = std::min(dst.h, ry + rh);
        int x0 = std::max(0, rx), x1 = std::min(dst.w, rx + rw);
        if (x0 == 0 && x1 == dst.w && y0 == 0 && y1 == dst.h) {
            std::fill_n(dst.gfx, static_cast<size_t>(dst.w) * static_cast<size_t>(dst.h), col);
            if (dst.pix_text) std::fill_n(dst.pix_text, static_cast<size_t>(dst.w) * static_cast<size_t>(dst.h), 0u);
            if (dst.hd_text) {
                if (dst.hd_dirty_rows && dst.hd_any_dirty) {
                    clear_hd_dirty_rows(dst.hd_text, dst.w, dst.hd_scale, dst.hd_dirty_rows, dst.hd_any_dirty);
                } else {
                    std::fill_n(dst.hd_text, static_cast<size_t>(dst.w * dst.hd_scale) * static_cast<size_t>(dst.h * dst.hd_scale), 0u);
                }
            }
            return;
        }
        for (int y = y0; y < y1; ++y) {
            const bool row_hd = hd_active && (!dst.hd_dirty_rows || (y < 240 && dst.hd_dirty_rows[y]));
            uint32_t* gfx_row = dst.gfx + static_cast<size_t>(y) * dst.w;
            uint32_t* pix_row = dst.pix_text ? (dst.pix_text + static_cast<size_t>(y) * dst.w) : nullptr;
            for (int x = x0; x < x1; ++x) {
                gfx_row[x] = col;
                if (pix_row) pix_row[x] = 0u;
                if (row_hd) clear_hd_block(dst.hd_text, dst.w, dst.h, dst.hd_scale, x, y);
            }
        }
    } else {
        int x0 = std::max(0, rx), x1 = std::min(dst.w - 1, rx + rw);
        for (int x = x0; x <= x1; ++x) {
            clear_px(x, ry);
            clear_px(x, ry + rh);
        }
        int y0 = std::max(0, ry), y1 = std::min(dst.h - 1, ry + rh);
        for (int y = y0; y <= y1; ++y) {
            clear_px(rx, y);
            clear_px(rx + rw, y);
        }
    }
}

static void render_sized_glyph_clipped(uint32_t* buf, int bw, int /*bh*/,
                                       int clip_x0, int clip_y0, int clip_x1, int clip_y1,
                                       const StbFontEngine::CachedGlyph& gl, int gx, int gy,
                                       uint32_t color, bool is_pm, int hd_scale,
                                       uint8_t* dirty_rows_240 = nullptr, bool* any_dirty_out = nullptr) {
    if (!buf || gl.bmp.empty() || gl.rows <= 0 || gl.width <= 0) return;
    uint32_t a_col = (color >> 24) & 0xFFu;
    if (a_col == 0) a_col = 255u;
    uint8_t sr = static_cast<uint8_t>((color >> 16) & 0xFFu);
    uint8_t sg = static_cast<uint8_t>((color >> 8) & 0xFFu);
    uint8_t sb = static_cast<uint8_t>(color & 0xFFu);

    for (int ry = 0; ry < gl.rows; ++ry) {
        int dy = gy + ry;
        if (dy < clip_y0 || dy >= clip_y1) continue;
        bool row_wrote = false;
        for (int rx = 0; rx < gl.width; ++rx) {
            int dx = gx + rx;
            if (dx < clip_x0 || dx >= clip_x1) continue;
            uint8_t raw_a = gl.bmp[static_cast<size_t>(ry) * static_cast<size_t>(gl.width) + static_cast<size_t>(rx)];
            uint32_t ga = (static_cast<uint32_t>(raw_a) * a_col) / 255u;
            if (is_pm) {
                if (ga == 0) continue;
                blend_pm_over(buf[dy * bw + dx], sr, sg, sb, ga);
                row_wrote = true;
            } else {
                if (ga <= 24u) continue;
                row_wrote = true;
                if (ga >= 255u) {
                    buf[dy * bw + dx] = 0xFF000000u | (static_cast<uint32_t>(sr) << 16) |
                                        (static_cast<uint32_t>(sg) << 8) | static_cast<uint32_t>(sb);
                } else {
                    uint32_t dst = buf[dy * bw + dx];
                    uint32_t dr = (dst >> 16) & 0xFFu;
                    uint32_t dg = (dst >> 8) & 0xFFu;
                    uint32_t db = dst & 0xFFu;
                    uint32_t nr = (static_cast<uint32_t>(sr) * ga + dr * (255u - ga)) / 255u;
                    uint32_t ng = (static_cast<uint32_t>(sg) * ga + dg * (255u - ga)) / 255u;
                    uint32_t nb = (static_cast<uint32_t>(sb) * ga + db * (255u - ga)) / 255u;
                    buf[dy * bw + dx] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
                }
            }
        }
        if (row_wrote && dirty_rows_240 && hd_scale >= 2) {
            int ly = dy / hd_scale;
            if (ly >= 0 && ly < 240) {
                dirty_rows_240[ly] = 1;
                if (any_dirty_out) *any_dirty_out = true;
            }
        }
    }
}

static void render_image_overlay_text_layer(uint32_t* buf, int bw, int bh, int scale,
                                            bool is_pm, bool prefer_hd,
                                            int clip_x0, int clip_y0, int clip_x1, int clip_y1,
                                            int box_x, int box_y, int box_w, int box_h,
                                            const loc::ImageTextRegion& reg, double eff_font_px,
                                            uint32_t fg_col, bool has_outline, uint32_t outline_col,
                                            bool has_shadow, uint32_t shadow_col,
                                            uint8_t* dirty_rows_240 = nullptr, bool* any_dirty_out = nullptr) {
    if (!buf || bw <= 0 || bh <= 0 || reg.text.empty()) return;
    int cx0 = std::max(0, clip_x0 * scale);
    int cy0 = std::max(0, clip_y0 * scale);
    int cx1 = std::min(bw, clip_x1 * scale);
    int cy1 = std::min(bh, clip_y1 * scale);
    if (cx0 >= cx1 || cy0 >= cy1) return;

    const int sbx = box_x * scale;
    const int sby = box_y * scale;
    const int sbw = box_w * scale;
    const int sbh = box_h * scale;

    std::vector<std::vector<uint32_t>> lines;
    {
        size_t pos = 0;
        while (pos <= reg.text.size()) {
            size_t nl = reg.text.find('\n', pos);
            std::string part = (nl == std::string::npos) ? reg.text.substr(pos) : reg.text.substr(pos, nl - pos);
            lines.push_back(utf8_to_codepoints(part));
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }
    if (lines.empty()) return;

    int outline_r = 0;
    if (has_outline && reg.outline_px > 0) {
        outline_r = (scale <= 1) ? reg.outline_px : std::max(1, static_cast<int>(std::lround(reg.outline_px * scale * 0.7)));
    }
    const int pad_x = outline_r * 2;
    const int avail_w = std::max(1, sbw - pad_x);
    int glyph_px = std::clamp(static_cast<int>(std::lround(eff_font_px * scale)), 6, 96);

    struct LineLayout {
        std::vector<const StbFontEngine::CachedGlyph*> glyphs;
        std::vector<int> rel_x;
        int min_x = 0;
        int max_x = 0;
        int min_y = 0;
        int max_y = 0;
    };

    auto measure_lines = [&](int px) -> std::pair<std::vector<LineLayout>, std::pair<int, int>> {
        std::vector<LineLayout> out;
        out.reserve(lines.size());
        int max_w = 0;
        int total_h = 0;
        int gap = std::max(scale, reg.line_gap * scale + scale);
        for (size_t li = 0; li < lines.size(); ++li) {
            LineLayout ll{};
            int pen = 0;
            bool any_ink = false;
            for (uint32_t cp : lines[li]) {
                const auto* gl = g_ft.get_sized_glyph(cp, px, prefer_hd);
                ll.glyphs.push_back(gl);
                ll.rel_x.push_back(pen);
                if (gl) {
                    if (gl->width > 0 && gl->rows > 0) {
                        int x0 = pen + gl->xoff;
                        int x1 = x0 + gl->width;
                        int y0 = gl->yoff;
                        int y1 = y0 + gl->rows;
                        if (!any_ink) {
                            ll.min_x = x0; ll.max_x = x1;
                            ll.min_y = y0; ll.max_y = y1;
                            any_ink = true;
                        } else {
                            ll.min_x = std::min(ll.min_x, x0);
                            ll.max_x = std::max(ll.max_x, x1);
                            ll.min_y = std::min(ll.min_y, y0);
                            ll.max_y = std::max(ll.max_y, y1);
                        }
                    }
                    pen += gl->adv_x;
                } else {
                    pen += std::max(1, px / 2);
                }
            }
            if (!any_ink) {
                ll.min_x = 0; ll.max_x = pen;
                ll.min_y = -px; ll.max_y = 0;
            }
            int lw = ll.max_x - ll.min_x;
            int lh = ll.max_y - ll.min_y;
            max_w = std::max(max_w, lw);
            total_h += lh;
            if (li > 0) total_h += gap;
            out.push_back(std::move(ll));
        }
        return {std::move(out), {max_w, total_h}};
    };

    auto [layouts, dims] = measure_lines(glyph_px);
    int min_px = (scale <= 1) ? 6 : std::max(8, 6 * scale);
    while (glyph_px > min_px && (dims.first > avail_w || dims.second > std::max(1, sbh - outline_r))) {
        int step = (scale >= 2) ? std::max(1, scale / 2) : 1;
        glyph_px = std::max(min_px, glyph_px - step);
        auto res = measure_lines(glyph_px);
        layouts = std::move(res.first);
        dims = res.second;
    }

    int gap = std::max(scale, reg.line_gap * scale + scale);
    int cur_top = sby + (sbh - dims.second) / 2;

    auto draw_pass = [&](int off_x, int off_y, uint32_t col) {
        int y_top = cur_top;
        for (size_t li = 0; li < layouts.size(); ++li) {
            const auto& ll = layouts[li];
            int lw = ll.max_x - ll.min_x;
            int lh = ll.max_y - ll.min_y;
            int base_x = sbx + (sbw - lw) / 2 - ll.min_x + off_x;
            int base_y = y_top - ll.min_y + off_y;
            for (size_t gi = 0; gi < ll.glyphs.size(); ++gi) {
                const auto* gl = ll.glyphs[gi];
                if (!gl || gl->bmp.empty()) continue;
                render_sized_glyph_clipped(buf, bw, bh, cx0, cy0, cx1, cy1,
                                           *gl, base_x + ll.rel_x[gi] + gl->xoff, base_y + gl->yoff,
                                           col, is_pm, (scale >= 2) ? scale : 0,
                                           dirty_rows_240, any_dirty_out);
            }
            y_top += lh + gap;
        }
    };

    if (has_shadow) {
        draw_pass(reg.shadow_dx * scale, reg.shadow_dy * scale, shadow_col);
    }
    if (outline_r > 0) {
        for (int oy = -outline_r; oy <= outline_r; ++oy) {
            for (int ox = -outline_r; ox <= outline_r; ++ox) {
                if (ox == 0 && oy == 0) continue;
                if (scale <= 1 && outline_r == 1 && (std::abs(ox) + std::abs(oy) > 1)) continue;
                if (outline_r >= 2 && (ox * ox + oy * oy > outline_r * outline_r + 1)) continue;
                draw_pass(ox, oy, outline_col);
            }
        }
    }
    draw_pass(0, 0, fg_col);
}

static bool overlay_region_glyphs_available(const loc::ImageTextRegion& reg, bool prefer_hd) {
    if (reg.text.empty()) return true;
    int probe_px = std::clamp(static_cast<int>(std::lround(reg.font_px * (prefer_hd ? 2.0 : 1.0))), 6, 96);
    auto cps = utf8_to_codepoints(reg.text);
    for (uint32_t cp : cps) {
        if (cp <= 0x20u) continue;
        const auto* gl = g_ft.get_sized_glyph(cp, probe_px, prefer_hd);
        if (!gl || gl->bmp.empty()) return false;
    }
    return true;
}

static void blit_image_text_overlays(DojaRuntime& rt, const SurfaceTarget& dst,
                                     const loc::ImageOverlay& ov, const PaletteData* pal,
                                     int base_dx, int base_dy,
                                     int sx, int sy, int sw, int sh, int dw, int dh, int flip_mode) {
    if (flip_mode != 0 || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    const int clip_x0 = std::max(0, base_dx);
    const int clip_y0 = std::max(0, base_dy);
    const int clip_x1 = std::min(dst.w, base_dx + dw);
    const int clip_y1 = std::min(dst.h, base_dy + dh);
    if (clip_x0 >= clip_x1 || clip_y0 >= clip_y1) return;

    auto resolve_color = [&](int pal_idx, uint32_t fallback_rgb) -> uint32_t {
        if (pal_idx >= 0 && pal && pal_idx < pal->count) {
            return pal->entries[pal_idx] | 0xFF000000u;
        }
        return fallback_rgb | 0xFF000000u;
    };

    const bool bake_1x = rt.should_bake_1x_text_into_gfx();
    const bool prefer_hd_active = (dst.hd_text && dst.hd_scale >= 2 && g_ui.hd_font_mode);
    const double scale_y = static_cast<double>(dh) / static_cast<double>(sh);

    for (const auto& reg : ov.regions) {
        if (reg.text.empty() || reg.w <= 0 || reg.h <= 0) continue;
        if (!overlay_region_glyphs_available(reg, prefer_hd_active)) continue;
        const int ix0 = std::max(sx, reg.x);
        const int iy0 = std::max(sy, reg.y);
        const int ix1 = std::min(sx + sw, reg.x + reg.w);
        const int iy1 = std::min(sy + sh, reg.y + reg.h);
        if (ix1 <= ix0 || iy1 <= iy0) continue;

        int tx = base_dx + ((sw == dw) ? (reg.x - sx) : static_cast<int>(std::lround((reg.x - sx) * static_cast<double>(dw) / sw)));
        int ty = base_dy + ((sh == dh) ? (reg.y - sy) : static_cast<int>(std::lround((reg.y - sy) * scale_y)));
        int tw = (sw == dw) ? reg.w : std::max(1, static_cast<int>(std::lround(reg.w * static_cast<double>(dw) / sw)));
        int th = (sh == dh) ? reg.h : std::max(1, static_cast<int>(std::lround(reg.h * scale_y)));
        double eff_font_px = reg.font_px * scale_y;

        uint32_t fg_col = resolve_color(reg.fg_index, reg.fg_rgb);
        bool has_outline = (reg.outline_px > 0) && (reg.outline_index >= 0 || reg.has_outline_rgb);
        uint32_t outline_col = has_outline ? resolve_color(reg.outline_index, reg.outline_rgb) : 0u;
        bool has_shadow = (reg.shadow_index >= 0 || reg.has_shadow_rgb);
        uint32_t shadow_col = has_shadow ? resolve_color(reg.shadow_index, reg.shadow_rgb) : 0u;

        if (dst.pix_text) {
            render_image_overlay_text_layer(dst.pix_text, dst.w, dst.h, 1, true, false,
                                            clip_x0, clip_y0, clip_x1, clip_y1,
                                            tx, ty, tw, th, reg, eff_font_px,
                                            fg_col, has_outline, outline_col, has_shadow, shadow_col);
        }
        if (dst.hd_text && dst.hd_scale >= 2) {
            int S = dst.hd_scale;
            render_image_overlay_text_layer(dst.hd_text, dst.w * S, dst.h * S, S, true, true,
                                            clip_x0, clip_y0, clip_x1, clip_y1,
                                            tx, ty, tw, th, reg, eff_font_px,
                                            fg_col, has_outline, outline_col, has_shadow, shadow_col,
                                            dst.hd_dirty_rows, dst.hd_any_dirty);
        }
        if (bake_1x && dst.gfx) {
            render_image_overlay_text_layer(dst.gfx, dst.w, dst.h, 1, false, false,
                                            clip_x0, clip_y0, clip_x1, clip_y1,
                                            tx, ty, tw, th, reg, eff_font_px,
                                            fg_col, has_outline, outline_col, has_shadow, shadow_col);
        }
    }
}

static void blit_image_surface(DojaRuntime& rt, const SurfaceTarget& dst,
                               Ref img_ref, int base_dx, int base_dy,
                               int sx, int sy, int sw, int sh, int dw, int dh, int flip_mode) {
    if (!dst.gfx || img_ref <= 0 || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    HeapObject& img_obj = rt.get(img_ref);
    if (!img_obj.img) return;
    ImageData& img = *img_obj.img;

    // Both games start combat frames with an opaque, unscaled backdrop.
    // A whole-surface overwrite also erases both previous text layers.
    if (!img.is_paletted && !img.transparent_enabled && img.pix_text.empty() && img.hd_text.empty() &&
        flip_mode == 0 && sx == 0 && sy == 0 && base_dx == 0 && base_dy == 0 &&
        sw == dw && sh == dh && dw == dst.w && dh == dst.h && sw == img.width && sh == img.height &&
        dst.gfx != img.argb.data() && img.argb.size() == static_cast<size_t>(dw) * dh) {
        uint32_t alpha_and = 0xFF000000u;
        for (uint32_t c : img.argb) {
            alpha_and &= c;
        }
        if ((alpha_and & 0xFF000000u) == 0xFF000000u) {
            std::copy(img.argb.begin(), img.argb.end(), dst.gfx);
            if (dst.pix_text) std::fill_n(dst.pix_text, img.argb.size(), 0u);
            if (dst.hd_text) {
                if (dst.hd_dirty_rows && dst.hd_any_dirty) {
                    clear_hd_dirty_rows(dst.hd_text, dst.w, dst.hd_scale, dst.hd_dirty_rows, dst.hd_any_dirty);
                } else {
                    std::fill_n(dst.hd_text, img.argb.size() * dst.hd_scale * dst.hd_scale, 0u);
                }
            }
            return;
        }
    }

    const PaletteData* pal = nullptr;
    if (img.is_paletted && img.palette_ref > 0) {
        pal = rt.get(img.palette_ref).pal.get();
    }

    const loc::ImageOverlay* img_ov = nullptr;
    const uint8_t* active_indices = img.is_paletted ? img.indices.data() : nullptr;
    if (flip_mode == 0 && img.is_paletted && img.source_gif_hash != 0 && g_loc.is_enabled()) {
        img_ov = g_loc.find_image_overlay(img.source_gif_hash);
        if (img_ov) {
            const bool prefer_hd_active = (dst.hd_text && dst.hd_scale >= 2 && g_ui.hd_font_mode);
            const uint64_t cur_gen = (g_loc.overlay_generation() * 0x9E3779B97F4A7C15ULL) ^
                                     (g_ft.font_gen * 0xBF58476D1CE4E5B9ULL) ^
                                     (prefer_hd_active ? 1ULL : 2ULL);
            if (img.zh_indices_gen != cur_gen || img.zh_indices.size() != img.indices.size()) {
                std::vector<uint8_t> enabled_regions(img_ov->regions.size(), 1u);
                for (size_t ri = 0; ri < img_ov->regions.size(); ++ri) {
                    if (!overlay_region_glyphs_available(img_ov->regions[ri], prefer_hd_active)) {
                        enabled_regions[ri] = 0u;
                    }
                }
                loc::apply_image_erase_rects(*img_ov, img.width, img.height, img.indices, img.zh_indices, &enabled_regions);
                img.zh_indices_gen = cur_gen;
            }
            if (img.zh_indices.size() == img.indices.size()) {
                active_indices = img.zh_indices.data();
            }
        }
    }

    const bool flip_h = (flip_mode == 1 || flip_mode == 3);
    const bool flip_v = (flip_mode == 2 || flip_mode == 3);
    const int S = dst.hd_scale;
    const bool src_has_pix = !img.is_paletted &&
                             img.pix_text.size() == static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    const bool src_has_hd = !img.is_paletted && S >= 2 &&
                            img.hd_text.size() == static_cast<size_t>(img.width * S) * static_cast<size_t>(img.height * S);

    const int py0 = std::max(0, -base_dy);
    const int py1 = std::min(dh, dst.h - base_dy);
    const int px0 = std::max(0, -base_dx);
    const int px1 = std::min(dw, dst.w - base_dx);
    if (py0 >= py1 || px0 >= px1) return;

    const bool hd_clear_needed = dst.hd_text && (!dst.hd_any_dirty || *dst.hd_any_dirty);

    // Fast 1:1 unscaled sprite path (covers 99% of battle/overworld sprites with zero per-pixel integer division)
    if (sw == dw && sh == dh && !src_has_pix && !src_has_hd) {
        if (img.is_paletted) {
            const uint32_t* pal_entries = pal ? pal->entries : nullptr;
            const bool trans_en = img.transparent_enabled;
            const int trans_idx = img.transparent_index;
            for (int py = py0; py < py1; ++py) {
                const int out_y = base_dy + py;
                const int src_y = sy + (flip_v ? (sh - 1 - py) : py);
                if (src_y < 0 || src_y >= img.height) continue;
                const uint8_t* src_row = active_indices + static_cast<size_t>(src_y) * img.width;
                uint32_t* dst_gfx_row = dst.gfx + static_cast<size_t>(out_y) * dst.w;
                uint32_t* dst_pix_row = dst.pix_text ? (dst.pix_text + static_cast<size_t>(out_y) * dst.w) : nullptr;
                const bool row_hd_clear = hd_clear_needed && (!dst.hd_dirty_rows || (out_y < 240 && dst.hd_dirty_rows[out_y]));
                for (int px = px0; px < px1; ++px) {
                    const int src_x = sx + (flip_h ? (sw - 1 - px) : px);
                    if (src_x < 0 || src_x >= img.width) continue;
                    const uint8_t idx = src_row[src_x];
                    if (trans_en && idx == trans_idx) continue;
                    const int out_x = base_dx + px;
                    const uint32_t col = pal_entries ? (pal_entries[idx] | 0xFF000000u) : 0xFFFF00FFu;
                    dst_gfx_row[out_x] = col;
                    if (dst_pix_row) dst_pix_row[out_x] = 0u;
                    if (row_hd_clear) clear_hd_block(dst.hd_text, dst.w, dst.h, S, out_x, out_y);
                }
            }
            if (img_ov) {
                blit_image_text_overlays(rt, dst, *img_ov, pal, base_dx, base_dy, sx, sy, sw, sh, dw, dh, flip_mode);
            }
            return;
        } else {
            const bool trans_en = img.transparent_enabled;
            const uint32_t trans_rgb = img.transparent_color & 0xFFFFFFu;
            for (int py = py0; py < py1; ++py) {
                const int out_y = base_dy + py;
                const int src_y = sy + (flip_v ? (sh - 1 - py) : py);
                if (src_y < 0 || src_y >= img.height) continue;
                const uint32_t* src_row = img.argb.data() + static_cast<size_t>(src_y) * img.width;
                uint32_t* dst_gfx_row = dst.gfx + static_cast<size_t>(out_y) * dst.w;
                uint32_t* dst_pix_row = dst.pix_text ? (dst.pix_text + static_cast<size_t>(out_y) * dst.w) : nullptr;
                const bool row_hd_clear = hd_clear_needed && (!dst.hd_dirty_rows || (out_y < 240 && dst.hd_dirty_rows[out_y]));
                for (int px = px0; px < px1; ++px) {
                    const int src_x = sx + (flip_h ? (sw - 1 - px) : px);
                    if (src_x < 0 || src_x >= img.width) continue;
                    const uint32_t col = src_row[src_x];
                    if ((col >> 24) == 0 || (trans_en && ((col & 0xFFFFFFu) == trans_rgb))) continue;
                    const int out_x = base_dx + px;
                    dst_gfx_row[out_x] = col | 0xFF000000u;
                    if (dst_pix_row) dst_pix_row[out_x] = 0u;
                    if (row_hd_clear) clear_hd_block(dst.hd_text, dst.w, dst.h, S, out_x, out_y);
                }
            }
            return;
        }
    }

    for (int py = py0; py < py1; ++py) {
        const int out_y = base_dy + py;
        int rel_sy = (sh == dh) ? py : ((py * sh) / dh);
        if (flip_v) rel_sy = sh - 1 - rel_sy;
        const int src_y = sy + rel_sy;
        if (src_y < 0 || src_y >= img.height) continue;
        const bool row_hd_clear = hd_clear_needed && (!dst.hd_dirty_rows || (out_y < 240 && dst.hd_dirty_rows[out_y]));
        if (src_has_hd && dst.hd_text && dst.hd_dirty_rows && out_y < 240) {
            dst.hd_dirty_rows[out_y] = 1;
            if (dst.hd_any_dirty) *dst.hd_any_dirty = true;
        }

        for (int px = px0; px < px1; ++px) {
            const int out_x = base_dx + px;
            int rel_sx = (sw == dw) ? px : ((px * sw) / dw);
            if (flip_h) rel_sx = sw - 1 - rel_sx;
            const int src_x = sx + rel_sx;
            if (src_x < 0 || src_x >= img.width) continue;

            bool is_trans = false;
            uint32_t opaque_col = 0xFF000000u;
            if (img.is_paletted) {
                uint8_t idx = active_indices[static_cast<size_t>(src_y) * img.width + src_x];
                if (img.transparent_enabled && idx == img.transparent_index) {
                    is_trans = true;
                } else {
                    uint32_t col = pal ? pal->entries[idx] : 0xFFFF00FFu;
                    opaque_col = col | 0xFF000000u;
                }
            } else {
                uint32_t col = img.argb[static_cast<size_t>(src_y) * img.width + src_x];
                if ((col >> 24) == 0 ||
                    (img.transparent_enabled && ((col & 0xFFFFFFu) == (img.transparent_color & 0xFFFFFFu)))) {
                    is_trans = true;
                } else {
                    opaque_col = col | 0xFF000000u;
                }
            }

            if (!is_trans) {
                dst.gfx[static_cast<size_t>(out_y) * dst.w + out_x] = opaque_col;
                if (dst.pix_text) {
                    dst.pix_text[static_cast<size_t>(out_y) * dst.w + out_x] =
                        src_has_pix ? img.pix_text[static_cast<size_t>(src_y) * img.width + src_x] : 0u;
                }
            } else if (src_has_pix && dst.pix_text) {
                uint32_t spm = img.pix_text[static_cast<size_t>(src_y) * img.width + src_x];
                if (spm != 0u) {
                    blend_pm_pixel_over(dst.pix_text[static_cast<size_t>(out_y) * dst.w + out_x], spm);
                }
            }

            if (dst.hd_text) {
                if (!src_has_hd) {
                    if (!is_trans && row_hd_clear) {
                        clear_hd_block(dst.hd_text, dst.w, dst.h, S, out_x, out_y);
                    }
                } else {
                    int dst_hw = dst.w * S;
                    int src_hw = img.width * S;
                    int src_hh = img.height * S;
                    for (int sy_sub = 0; sy_sub < S; ++sy_sub) {
                        int dst_hy = out_y * S + sy_sub;
                        int rel_hy = (sh == dh) ? (py * S + sy_sub) : (((py * S + sy_sub) * sh) / dh);
                        if (flip_v) rel_hy = sh * S - 1 - rel_hy;
                        int src_hy = sy * S + rel_hy;
                        if (src_hy < 0 || src_hy >= src_hh) continue;
                        for (int sx_sub = 0; sx_sub < S; ++sx_sub) {
                            int dst_hx = out_x * S + sx_sub;
                            int rel_hx = (sw == dw) ? (px * S + sx_sub) : (((px * S + sx_sub) * sw) / dw);
                            if (flip_h) rel_hx = sw * S - 1 - rel_hx;
                            int src_hx = sx * S + rel_hx;
                            if (src_hx < 0 || src_hx >= src_hw) continue;
                            uint32_t spm = img.hd_text[static_cast<size_t>(src_hy) * src_hw + src_hx];
                            if (!is_trans) {
                                dst.hd_text[static_cast<size_t>(dst_hy) * dst_hw + dst_hx] = spm;
                            } else if (spm != 0u) {
                                blend_pm_pixel_over(dst.hd_text[static_cast<size_t>(dst_hy) * dst_hw + dst_hx], spm);
                            }
                        }
                    }
                }
            }
        }
    }
    if (img_ov) {
        blit_image_text_overlays(rt, dst, *img_ov, pal, base_dx, base_dy, sx, sy, sw, sh, dw, dh, flip_mode);
    }
}

static void blit_text_surface(const SurfaceTarget& dst,
                              const std::string& text, int pen_x, int baseline_y, uint32_t color,
                              bool also_draw_1x_to_gfx) {
    if (dst.pix_text) {
        UiInputManager::render_glyphs_to_buf(dst.pix_text, dst.w, dst.h, text, pen_x, baseline_y, color, true, 0);
    }
    if (dst.hd_text && dst.hd_scale >= 2) {
        int S = dst.hd_scale;
        UiInputManager::render_glyphs_to_buf(dst.hd_text, dst.w * S, dst.h * S, text,
                                             pen_x * S, baseline_y * S, color, true, S,
                                             dst.hd_dirty_rows, dst.hd_any_dirty);
    }
    if (also_draw_1x_to_gfx && dst.gfx) {
        UiInputManager::render_glyphs_to_buf(dst.gfx, dst.w, dst.h, text, pen_x, baseline_y, color, false, 0);
    }
}

struct FrameInterpolator {
    enum class CmdKind : uint8_t {
        FillRect,
        DrawRect,
        Image,
        Text,
        OP_FB_FILL_RECT_ALPHA,
        OP_FB_DRAW_BORDER,
        OP_FB_TEXT
    };

    struct DrawCmd {
        CmdKind kind = CmdKind::Image;
        Ref img_ref = 0;
        uint32_t img_gen = 0;
        int dx = 0, dy = 0;
        int sx = 0, sy = 0;
        int sw = 0, sh = 0;
        int dw = 0, dh = 0;
        int flip_mode = 0;
        uint32_t color = 0;
        bool shadow = true;
        std::string text;
        int prev_dx = 0, prev_dy = 0;
        bool has_match = false;
        bool exclude_interp = false;
        uint16_t interp_group = 0;   // 0 = ungrouped; >0 = rigid entity group (e.g. Ene[0..2] body + HP)
        bool interp_anchor = false;  // Authoritative world-position anchor within group (e.g. Ene.HpDraw)
    };

    std::unordered_map<Ref, uint32_t> img_gen;
    uint32_t lock_base_fb[240 * 240] = {0};
    uint32_t lock_base_pix_text[240 * 240] = {0};
    std::vector<uint32_t> lock_base_hd_text;
    uint8_t lock_base_hd_dirty_rows[240] = {0};
    bool lock_base_hd_any_dirty = false;
    uint32_t interp_fb[240 * 240] = {0};
    uint32_t interp_pix_text[240 * 240] = {0};
    std::vector<uint32_t> interp_hd_text;
    uint8_t interp_hd_dirty_rows[240] = {0};
    bool interp_hd_any_dirty = false;
    int hd_scale = 3;

    std::vector<DrawCmd> prev_cmds;
    std::vector<DrawCmd> curr_cmds;
    std::vector<DrawCmd> building_cmds;
    // Mode B (60 Hz sub-tick) world logic-tick boundary snapshots (updated ONLY at subtick_phase == 0)
    std::vector<DrawCmd> world_prev_cmds;
    std::vector<DrawCmd> world_curr_cmds;
    bool world_can_interpolate = false;
    bool world_any_motion = false;
    bool subtick_active = false;
    int subtick_phase = 0;
    int exclude_depth = 0;
    uint16_t active_group = 0;
    bool active_anchor = false;
    int building_coverage = 0;

    bool capturing = false;
    bool test_capture_override = false;
    bool can_interpolate = false;
    bool any_motion = false;
    int subframes_presented = 4; // 1..4 across ~62.5 ms 15Hz logic tick
    std::chrono::steady_clock::time_point tick_start_tp = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point tick_unlock_tp = std::chrono::steady_clock::now();

    void reset() {
        prev_cmds.clear();
        curr_cmds.clear();
        building_cmds.clear();
        world_prev_cmds.clear();
        world_curr_cmds.clear();
        world_can_interpolate = false;
        world_any_motion = false;
        subtick_active = false;
        subtick_phase = 0;
        exclude_depth = 0;
        active_group = 0;
        active_anchor = false;
        building_coverage = 0;
        capturing = false;
        test_capture_override = false;
        can_interpolate = false;
        any_motion = false;
        subframes_presented = 4;
        clear_hd_dirty_rows(lock_base_hd_text.data(), 240, hd_scale, lock_base_hd_dirty_rows, &lock_base_hd_any_dirty);
        clear_hd_dirty_rows(interp_hd_text.data(), 240, hd_scale, interp_hd_dirty_rows, &interp_hd_any_dirty);
    }

    void mark_offscreen_dirty(Ref target_img) {
        if (target_img > 0) {
            img_gen[target_img]++;
        }
    }

    uint32_t get_img_gen(Ref r) const {
        auto it = img_gen.find(r);
        return (it != img_gen.end()) ? it->second : 0u;
    }

    void ensure_hd_buffers(int s) {
        hd_scale = std::clamp(s, 2, 4);
        size_t need = static_cast<size_t>(240 * hd_scale) * static_cast<size_t>(240 * hd_scale);
        if (lock_base_hd_text.size() != need) {
            lock_base_hd_text.assign(need, 0u);
            std::memset(lock_base_hd_dirty_rows, 0, sizeof(lock_base_hd_dirty_rows));
            lock_base_hd_any_dirty = false;
        }
        if (interp_hd_text.size() != need) {
            interp_hd_text.assign(need, 0u);
            std::memset(interp_hd_dirty_rows, 0, sizeof(interp_hd_dirty_rows));
            interp_hd_any_dirty = false;
        }
    }

    void copy_lock_base(const uint32_t* fb, const uint32_t* pix_text, const uint32_t* hd_text,
                        const uint8_t* hd_dirty_rows, bool hd_any_dirty, int s) {
        ensure_hd_buffers(s);
        std::memcpy(lock_base_fb, fb, 240 * 240 * sizeof(uint32_t));
        if (pix_text) {
            std::memcpy(lock_base_pix_text, pix_text, 240 * 240 * sizeof(uint32_t));
        } else {
            std::fill(std::begin(lock_base_pix_text), std::end(lock_base_pix_text), 0u);
        }
        sync_hd_dirty_rows(lock_base_hd_text.data(), lock_base_hd_dirty_rows, lock_base_hd_any_dirty,
                           hd_text, hd_dirty_rows, hd_any_dirty, hd_scale);
    }

    void on_screen_lock(const uint32_t* current_fb, const uint32_t* current_pix_text,
                        const uint32_t* current_hd_text, const uint8_t* current_hd_dirty_rows,
                        bool current_hd_any_dirty, int s) {
        tick_start_tp = std::chrono::steady_clock::now();
        can_interpolate = false;
        any_motion = false;
        subframes_presented = 4;
        subtick_active = false;
        subtick_phase = 0;
        exclude_depth = 0;
        active_group = 0;
        active_anchor = false;
        copy_lock_base(current_fb, current_pix_text, current_hd_text, current_hd_dirty_rows, current_hd_any_dirty, s);
        building_cmds.clear();
        building_coverage = 0;
        capturing = true;
    }

    void add_coverage(int dx, int dy, int dw, int dh) {
        int x0 = std::clamp(dx, 0, 240), x1 = std::clamp(dx + dw, 0, 240);
        int y0 = std::clamp(dy, 0, 240), y1 = std::clamp(dy + dh, 0, 240);
        if (x1 > x0 && y1 > y0) {
            building_coverage += (x1 - x0) * (y1 - y0);
        }
    }

    void record_rect(bool fill, int rx, int ry, int rw, int rh, uint32_t col) {
        if (building_cmds.size() >= 2048) return;
        DrawCmd c{};
        c.kind = fill ? CmdKind::FillRect : CmdKind::DrawRect;
        c.dx = rx; c.dy = ry; c.dw = rw; c.dh = rh; c.color = col;
        c.exclude_interp = (exclude_depth > 0);
        c.interp_group = active_group;
        c.interp_anchor = active_anchor;
        building_cmds.push_back(std::move(c));
        if (fill) add_coverage(rx, ry, rw, rh);
    }

    void record_image(Ref img_ref, int dx, int dy, int sx, int sy, int sw, int sh, int dw, int dh, int flip) {
        if (building_cmds.size() >= 2048) return;
        DrawCmd c{};
        c.kind = CmdKind::Image;
        c.img_ref = img_ref;
        c.img_gen = get_img_gen(img_ref);
        c.dx = dx; c.dy = dy;
        c.sx = sx; c.sy = sy; c.sw = sw; c.sh = sh;
        c.dw = dw; c.dh = dh;
        c.flip_mode = flip;
        c.exclude_interp = (exclude_depth > 0);
        c.interp_group = active_group;
        c.interp_anchor = active_anchor;
        building_cmds.push_back(std::move(c));
        add_coverage(dx, dy, dw, dh);
    }

    void record_text(const std::string& txt, int px, int py, uint32_t col) {
        if (building_cmds.size() >= 2048) return;
        DrawCmd c{};
        c.kind = CmdKind::Text;
        c.dx = px; c.dy = py; c.color = col; c.text = txt;
        c.exclude_interp = (exclude_depth > 0);
        c.interp_group = active_group;
        c.interp_anchor = active_anchor;
        building_cmds.push_back(std::move(c));
    }

    void record_fb_rect_alpha(int rx, int ry, int rw, int rh, uint32_t argb) {
        if (!capturing || building_cmds.size() >= 2048) return;
        DrawCmd c{};
        c.kind = CmdKind::OP_FB_FILL_RECT_ALPHA;
        c.dx = rx; c.dy = ry; c.dw = rw; c.dh = rh; c.color = argb;
        c.exclude_interp = (exclude_depth > 0);
        building_cmds.push_back(std::move(c));
    }

    void record_fb_border(int rx, int ry, int rw, int rh, uint32_t argb) {
        if (!capturing || building_cmds.size() >= 2048) return;
        DrawCmd c{};
        c.kind = CmdKind::OP_FB_DRAW_BORDER;
        c.dx = rx; c.dy = ry; c.dw = rw; c.dh = rh; c.color = argb;
        c.exclude_interp = (exclude_depth > 0);
        building_cmds.push_back(std::move(c));
    }

    void record_fb_text(const std::string& txt, int px, int baseline_y, uint32_t col, bool shadow) {
        if (!capturing || building_cmds.size() >= 2048) return;
        DrawCmd c{};
        c.kind = CmdKind::OP_FB_TEXT;
        c.dx = px; c.dy = baseline_y; c.color = col; c.shadow = shadow; c.text = txt;
        c.exclude_interp = (exclude_depth > 0);
        building_cmds.push_back(std::move(c));
    }

    static bool same_primitive(const DrawCmd& c, const DrawCmd& p) {
        if (c.kind != p.kind) return false;
        if (c.kind == CmdKind::Image) {
            return c.img_ref == p.img_ref && c.img_gen == p.img_gen &&
                   c.sx == p.sx && c.sy == p.sy && c.sw == p.sw && c.sh == p.sh &&
                   c.dw == p.dw && c.dh == p.dh && c.flip_mode == p.flip_mode;
        }
        if (c.kind == CmdKind::FillRect || c.kind == CmdKind::DrawRect ||
            c.kind == CmdKind::OP_FB_FILL_RECT_ALPHA || c.kind == CmdKind::OP_FB_DRAW_BORDER) {
            return c.dw == p.dw && c.dh == p.dh && c.color == p.color;
        }
        if (c.kind == CmdKind::OP_FB_TEXT) {
            return c.color == p.color && c.shadow == p.shadow && c.text == p.text;
        }
        return c.color == p.color && c.text == p.text;
    }

    void match_command_lists(const std::vector<DrawCmd>& ref_prev, std::vector<DrawCmd>& target_curr,
                             bool& out_can_interp, bool& out_any_motion) {
        out_can_interp = false;
        out_any_motion = false;
        int n_prev = static_cast<int>(ref_prev.size());
        int n_curr = static_cast<int>(target_curr.size());
        if (n_prev == 0 || n_curr == 0) return;

        int non_excl_prev = 0, non_excl_curr = 0;
        for (const DrawCmd& p : ref_prev) if (!p.exclude_interp) ++non_excl_prev;
        for (const DrawCmd& c : target_curr) if (!c.exclude_interp) ++non_excl_curr;
        if (non_excl_prev == 0 || non_excl_curr == 0) return;
        if (std::abs(non_excl_curr - non_excl_prev) > std::max(16, (non_excl_curr * 3) / 5)) {
            return;
        }

        std::vector<uint8_t> used_prev(static_cast<size_t>(n_prev), 0);
        int matched_count = 0;

        // Detect static full-screen backdrop scenes (e.g. BattleMain 6x3 grid at 240x240)
        // vs scrolling overworld camera scenes (MapDraw imgMap2 quadrants)
        const DrawCmd& c0 = target_curr[0];
        const DrawCmd& p0 = ref_prev[0];
        bool is_static_backdrop = (!c0.exclude_interp && !p0.exclude_interp &&
                                   c0.kind == CmdKind::Image && p0.kind == CmdKind::Image &&
                                   c0.img_ref == p0.img_ref && c0.img_gen == p0.img_gen &&
                                   c0.dx == 0 && c0.dy == 0 && p0.dx == 0 && p0.dy == 0 &&
                                   c0.dw >= 240 && c0.dh >= 240);

        // Pass 0: Lock stationary primitives first (dx == prev_dx && dy == prev_dy) so newly
        // spawned battle warp silhouettes (Attack 59) or shots never steal stationary slots
        for (int i = 0; i < n_curr; ++i) {
            DrawCmd& c = target_curr[i];
            if (c.exclude_interp) continue;
            int best_j = -1;
            int best_dist = 999999;
            for (int j = 0; j < n_prev; ++j) {
                if (used_prev[j]) continue;
                const DrawCmd& p = ref_prev[j];
                if (p.exclude_interp) continue;
                if (c.interp_group != p.interp_group) continue;
                if (c.interp_group != 0 && c.interp_anchor != p.interp_anchor) continue;
                if (c.dx != p.dx || c.dy != p.dy || !same_primitive(c, p)) continue;
                int idx_dist = std::abs(i - j);
                if (idx_dist < best_dist) {
                    best_dist = idx_dist;
                    best_j = j;
                    if (idx_dist == 0) break;
                }
            }
            if (best_j >= 0) {
                used_prev[best_j] = 1;
                c.prev_dx = c.dx;
                c.prev_dy = c.dy;
                c.has_match = true;
                matched_count++;
            }
        }

        // Pass 1: Continuous translation match (overworld scrolling 4..8 px, projectiles 3..15 px).
        // Kept strictly below 6x3 battle grid panel spacing (BT_SIZE_X = 40 px, BT_SIZE_Y = 24 px)
        // so player & enemy panel warps snap cleanly instead of drifting across panel borders.
        for (int i = 0; i < n_curr; ++i) {
            DrawCmd& c = target_curr[i];
            if (c.exclude_interp || c.has_match ||
                c.kind == CmdKind::OP_FB_FILL_RECT_ALPHA ||
                c.kind == CmdKind::OP_FB_DRAW_BORDER ||
                c.kind == CmdKind::OP_FB_TEXT) {
                continue;
            }
            int best_j = -1;
            int best_score = 999999;
            for (int j = 0; j < n_prev; ++j) {
                if (used_prev[j]) continue;
                const DrawCmd& p = ref_prev[j];
                if (p.exclude_interp) continue;
                if (c.interp_group != p.interp_group) continue;
                if (c.interp_group != 0 && c.interp_anchor != p.interp_anchor) continue;
                if (!same_primitive(c, p)) continue;
                int adx = std::abs(c.dx - p.dx);
                int ady = std::abs(c.dy - p.dy);
                if (adx > 16 || ady > 15) continue;
                int score = (adx + ady) * 16 + std::min(15, std::abs(i - j));
                if (score < best_score) {
                    best_score = score;
                    best_j = j;
                }
            }
            if (best_j >= 0) {
                used_prev[best_j] = 1;
                c.prev_dx = ref_prev[best_j].dx;
                c.prev_dy = ref_prev[best_j].dy;
                c.has_match = true;
                matched_count++;
            }
        }

        // Pass 2: Overworld camera-scrolling walk cel match ONLY (!is_static_backdrop).
        // Disabled on static-backdrop battle scenes so multi-tile OAM characters never cross-match
        // head/leg pieces or smear discrete attack/warp cel transitions.
        if (!is_static_backdrop) {
            for (int i = 0; i < n_curr; ++i) {
                DrawCmd& c = target_curr[i];
                if (c.exclude_interp || c.has_match || c.kind != CmdKind::Image || c.dw > 64 || c.dh > 64) continue;
                int best_j = -1;
                int best_score = 999999;
                for (int j = 0; j < n_prev; ++j) {
                    if (used_prev[j]) continue;
                    const DrawCmd& p = ref_prev[j];
                    if (p.exclude_interp) continue;
                    if (p.kind != CmdKind::Image || c.img_ref != p.img_ref || c.img_gen != p.img_gen ||
                        c.sw != p.sw || c.sh != p.sh || c.dw != p.dw || c.dh != p.dh) {
                        continue;
                    }
                    int adx = std::abs(c.dx - p.dx);
                    int ady = std::abs(c.dy - p.dy);
                    if (adx > 10 || ady > 6) continue;
                    int score = (adx + ady) * 16 + std::min(15, std::abs(i - j));
                    if (score < best_score) {
                        best_score = score;
                        best_j = j;
                    }
                }
                if (best_j >= 0) {
                    used_prev[best_j] = 1;
                    c.prev_dx = ref_prev[best_j].dx;
                    c.prev_dy = ref_prev[best_j].dy;
                    c.has_match = true;
                    matched_count++;
                }
            }
        }

        // Unified rigid-entity group synchronization (e.g. Ene[0..2] body + HP digits):
        // Guarantees every digit of an enemy's HP moves together as one rigid block AND stays
        // locked with the enemy body even when leg cels swap or HP digits change mid-motion.
        {
            std::vector<uint16_t> groups;
            for (const DrawCmd& c : target_curr) {
                if (!c.exclude_interp && c.interp_group != 0 &&
                    std::find(groups.begin(), groups.end(), c.interp_group) == groups.end()) {
                    groups.push_back(c.interp_group);
                }
            }
            for (uint16_t g : groups) {
                int anchor_total = 0;
                int anchor_matched = 0;
                bool anchor_conflict = false;
                int avx = 0, avy = 0;
                bool body_has_match = false;
                bool body_conflict = false;
                int bvx = 0, bvy = 0;

                for (const DrawCmd& c : target_curr) {
                    if (c.exclude_interp || c.interp_group != g) continue;
                    if (c.interp_anchor) ++anchor_total;
                    if (!c.has_match) continue;
                    int vx = c.dx - c.prev_dx;
                    int vy = c.dy - c.prev_dy;
                    if (c.interp_anchor) {
                        if (anchor_matched == 0) {
                            avx = vx; avy = vy;
                        } else if (vx != avx || vy != avy) {
                            anchor_conflict = true;
                        }
                        ++anchor_matched;
                    } else {
                        if (!body_has_match) {
                            body_has_match = true;
                            bvx = vx; bvy = vy;
                        } else if (vx != bvx || vy != bvy) {
                            body_conflict = true;
                        }
                    }
                }

                // Only treat anchor (HP digits) displacement as authoritative when EVERY digit
                // matched with unanimous velocity (rules out digit transpositions like 40 -> 34
                // where '4' shifts +8px on a stationary enemy).
                const bool anchor_full_unanimous =
                    (anchor_total > 0 && anchor_matched == anchor_total && !anchor_conflict);
                const bool body_explicit_stationary =
                    (body_has_match && !body_conflict && bvx == 0 && bvy == 0);

                if (anchor_full_unanimous && !(body_explicit_stationary && (avx != 0 || avy != 0))) {
                    // Authoritative enemy world displacement from intact HP digits:
                    // Always lock ALL HP digits to (avx, avy); if moving smoothly (!= 0),
                    // propagate to the entire enemy body too so cel swaps glide seamlessly with HP.
                    for (DrawCmd& c : target_curr) {
                        if (c.exclude_interp || c.interp_group != g) continue;
                        if (c.interp_anchor || avx != 0 || avy != 0) {
                            if (!c.has_match) matched_count++;
                            c.prev_dx = c.dx - avx;
                            c.prev_dy = c.dy - avy;
                            c.has_match = true;
                        }
                    }
                } else if (body_has_match && !body_conflict && (bvx != 0 || bvy != 0)) {
                    // HP digits changed (e.g. 40 -> 34 or 40 -> 39) while enemy body glided smoothly
                    for (DrawCmd& c : target_curr) {
                        if (c.exclude_interp || c.interp_group != g) continue;
                        if (!c.has_match) matched_count++;
                        c.prev_dx = c.dx - bvx;
                        c.prev_dy = c.dy - bvy;
                        c.has_match = true;
                    }
                } else {
                    // Stationary enemy with HP change (40 -> 34), discrete panel warp, or conflict:
                    // snap ALL anchor digits to (0, 0) together and preserve stationary body.
                    for (DrawCmd& c : target_curr) {
                        if (c.exclude_interp || c.interp_group != g) continue;
                        if (c.interp_anchor) {
                            c.prev_dx = c.dx;
                            c.prev_dy = c.dy;
                        }
                    }
                }
            }
        }

        // Composite sprite rigidity guard for ungrouped (interp_group == 0) battle sprites:
        // Uses a clean fixpoint snap pass (no single-pass in-place tearing) so sibling sub-tiles
        // either all move together or all snap cleanly.
        if (is_static_backdrop) {
            std::vector<uint8_t> snapped(static_cast<size_t>(n_curr), 0);
            for (int iter = 0; iter < 4; ++iter) {
                bool changed = false;
                std::vector<uint8_t> next_snap = snapped;
                for (int i = 0; i < n_curr; ++i) {
                    if (snapped[i]) continue;
                    const DrawCmd& c = target_curr[i];
                    if (c.exclude_interp || c.interp_group != 0 || !c.has_match ||
                        c.kind != CmdKind::Image || c.dw > 64 || c.dh > 64) continue;
                    int vx = c.dx - c.prev_dx;
                    int vy = c.dy - c.prev_dy;
                    if (vx == 0 && vy == 0) continue;
                    for (int k : {i - 1, i + 1}) {
                        if (k < 0 || k >= n_curr) continue;
                        const DrawCmd& nb = target_curr[k];
                        if (nb.exclude_interp || nb.interp_group != 0 ||
                            nb.kind != CmdKind::Image || nb.img_ref != c.img_ref ||
                            nb.dw > 64 || nb.dh > 64) continue;
                        if (std::abs(nb.dx - c.dx) <= 32 && std::abs(nb.dy - c.dy) <= 32) {
                            int nbx = (nb.has_match && !snapped[k]) ? (nb.dx - nb.prev_dx) : 0;
                            int nby = (nb.has_match && !snapped[k]) ? (nb.dy - nb.prev_dy) : 0;
                            if (!nb.has_match || snapped[k] || nbx != vx || nby != vy) {
                                next_snap[i] = 1;
                                changed = true;
                                break;
                            }
                        }
                    }
                }
                snapped = std::move(next_snap);
                if (!changed) break;
            }
            for (int i = 0; i < n_curr; ++i) {
                if (snapped[i]) {
                    target_curr[i].prev_dx = target_curr[i].dx;
                    target_curr[i].prev_dy = target_curr[i].dy;
                }
            }
        }

        for (const DrawCmd& c : target_curr) {
            if (!c.exclude_interp && c.has_match && (c.prev_dx != c.dx || c.prev_dy != c.dy)) {
                out_any_motion = true;
                break;
            }
        }

        if (matched_count * 5 >= non_excl_curr * 2) {
            out_can_interp = true;
        }
    }

    void on_screen_unlock(const uint32_t* final_fb, const uint32_t* final_pix_text,
                          const uint32_t* final_hd_text, const uint8_t* final_hd_dirty_rows,
                          bool final_hd_any_dirty, int s, bool enable_interp) {
        capturing = false;
        exclude_depth = 0;
        active_group = 0;
        active_anchor = false;
        int cov = building_coverage;
        building_coverage = 0;

        tick_unlock_tp = std::chrono::steady_clock::now();
        can_interpolate = false;
        any_motion = false;

        if (subtick_active) {
            // Mode B (60 Hz sub-tick): each sub-tick renders 1 real 60 Hz frame,
            // so never pump duplicate sub-frames inside Thread.yield().
            subframes_presented = 4;
            curr_cmds = std::move(building_cmds);
            building_cmds.clear();

            if (subtick_phase == 0) {
                // World logic-tick boundary: rotate world snapshots and match ONLY !exclude_interp primitives.
                world_prev_cmds = std::move(world_curr_cmds);
                world_curr_cmds.clear();
                world_can_interpolate = false;
                world_any_motion = false;
                if (enable_interp && cov >= 240 * 160 && !world_prev_cmds.empty() && !curr_cmds.empty()) {
                    match_command_lists(world_prev_cmds, curr_cmds, world_can_interpolate, world_any_motion);
                }
                world_curr_cmds = curr_cmds;
                can_interpolate = world_can_interpolate;
                any_motion = world_any_motion;
                if (!can_interpolate || !any_motion) {
                    copy_lock_base(final_fb, final_pix_text, final_hd_text, final_hd_dirty_rows, final_hd_any_dirty, s);
                }
            } else {
                // Player-only sub-ticks (phase 1, 2, 3): preserve world_prev/world_curr intact.
                // Excluded (player/HUD) and newly spawned primitives stay uninterpolated (0 latency);
                // unchanged world sprites inherit their (prev_dx, prev_dy) delta from world_curr_cmds.
                if (subtick_phase < 3 && enable_interp && world_can_interpolate && world_any_motion &&
                    !world_curr_cmds.empty() && !curr_cmds.empty()) {
                    const int n_world = static_cast<int>(world_curr_cmds.size());
                    const int n_curr = static_cast<int>(curr_cmds.size());
                    std::vector<uint8_t> used_world(static_cast<size_t>(n_world), 0);
                    for (int i = 0; i < n_curr; ++i) {
                        DrawCmd& c = curr_cmds[i];
                        if (c.exclude_interp) continue;
                        int best_j = -1;
                        int best_dist = 999999;
                        for (int j = 0; j < n_world; ++j) {
                            if (used_world[j]) continue;
                            const DrawCmd& wc = world_curr_cmds[j];
                            if (wc.exclude_interp) continue;
                            if (c.interp_group != wc.interp_group || c.interp_anchor != wc.interp_anchor) continue;
                            if (c.dx != wc.dx || c.dy != wc.dy || !same_primitive(c, wc)) continue;
                            int dist = std::abs(i - j);
                            if (dist < best_dist) {
                                best_dist = dist;
                                best_j = j;
                                if (dist == 0) break;
                            }
                        }
                        if (best_j >= 0) {
                            used_world[best_j] = 1;
                            const DrawCmd& wc = world_curr_cmds[best_j];
                            c.prev_dx = wc.prev_dx;
                            c.prev_dy = wc.prev_dy;
                            c.has_match = wc.has_match;
                            if (c.has_match && (c.prev_dx != c.dx || c.prev_dy != c.dy)) {
                                any_motion = true;
                            }
                        }
                    }
                    can_interpolate = any_motion;
                }
                if (!can_interpolate || !any_motion) {
                    copy_lock_base(final_fb, final_pix_text, final_hd_text, final_hd_dirty_rows, final_hd_any_dirty, s);
                }
            }
            return;
        }

        // Standard Mode A / 15 FPS path: clear any stale Mode B world snapshots
        if (!world_curr_cmds.empty() || !world_prev_cmds.empty()) {
            world_prev_cmds.clear();
            world_curr_cmds.clear();
            world_can_interpolate = false;
            world_any_motion = false;
        }

        prev_cmds = std::move(curr_cmds);
        curr_cmds = std::move(building_cmds);
        building_cmds.clear();

        // Decouple 60 Hz display cadence from motion interpolation so partial redraws
        // (e.g. battle rewards popup) and scene transitions/flashes still re-present
        // the uploaded frame at 60 FPS instead of dropping back to 16 FPS.
        subframes_presented = enable_interp ? 1 : 4;

        if (!enable_interp || prev_cmds.empty() || curr_cmds.empty() || cov < 240 * 160) {
            copy_lock_base(final_fb, final_pix_text, final_hd_text, final_hd_dirty_rows, final_hd_any_dirty, s);
            return;
        }
        match_command_lists(prev_cmds, curr_cmds, can_interpolate, any_motion);
        if (!can_interpolate) {
            copy_lock_base(final_fb, final_pix_text, final_hd_text, final_hd_dirty_rows, final_hd_any_dirty, s);
        }
    }

    void rasterize_subframe(DojaRuntime& rt, float alpha) {
        ensure_hd_buffers(hd_scale);
        std::memcpy(interp_fb, lock_base_fb, 240 * 240 * sizeof(uint32_t));
        std::memcpy(interp_pix_text, lock_base_pix_text, 240 * 240 * sizeof(uint32_t));
        sync_hd_dirty_rows(interp_hd_text.data(), interp_hd_dirty_rows, interp_hd_any_dirty,
                           lock_base_hd_text.data(), lock_base_hd_dirty_rows, lock_base_hd_any_dirty, hd_scale);
        SurfaceTarget dst{interp_fb, interp_pix_text, interp_hd_text.data(), 240, 240, hd_scale,
                          interp_hd_dirty_rows, &interp_hd_any_dirty};
        bool draw_1x_to_gfx = rt.should_bake_1x_text_into_gfx();

        for (const DrawCmd& c : curr_cmds) {
            int dx = c.dx;
            int dy = c.dy;
            if (c.has_match && (c.prev_dx != c.dx || c.prev_dy != c.dy)) {
                // Shift-invariant rounding prevents 1px seams across scrolling tile quadrants
                dx = c.prev_dx + static_cast<int>(std::floor(static_cast<float>(c.dx - c.prev_dx) * alpha + 0.5f));
                dy = c.prev_dy + static_cast<int>(std::floor(static_cast<float>(c.dy - c.prev_dy) * alpha + 0.5f));
            }
            switch (c.kind) {
                case CmdKind::FillRect:
                    blit_rect_surface(dst, true, dx, dy, c.dw, c.dh, c.color);
                    break;
                case CmdKind::DrawRect:
                    blit_rect_surface(dst, false, dx, dy, c.dw, c.dh, c.color);
                    break;
                case CmdKind::Image:
                    blit_image_surface(rt, dst, c.img_ref, dx, dy,
                                       c.sx, c.sy, c.sw, c.sh, c.dw, c.dh, c.flip_mode);
                    break;
                case CmdKind::Text:
                    blit_text_surface(dst, c.text, dx, dy, c.color, draw_1x_to_gfx);
                    break;
                case CmdKind::OP_FB_FILL_RECT_ALPHA: {
                    UiInputManager::fill_rect_alpha(interp_fb, 240, 240, dx, dy, c.dw, c.dh, c.color);
                    uint32_t ca = (c.color >> 24) & 0xFFu;
                    attenuate_text_rect(interp_pix_text, interp_hd_text.data(), 240, 240, hd_scale, dx, dy, c.dw, c.dh, ca,
                                        interp_hd_dirty_rows, interp_hd_any_dirty);
                    break;
                }
                case CmdKind::OP_FB_DRAW_BORDER: {
                    UiInputManager::draw_rect_border(interp_fb, 240, 240, dx, dy, c.dw, c.dh, c.color);
                    uint32_t ca = (c.color >> 24) & 0xFFu;
                    attenuate_text_border(interp_pix_text, interp_hd_text.data(), 240, 240, hd_scale, dx, dy, c.dw, c.dh, ca,
                                          interp_hd_dirty_rows, interp_hd_any_dirty);
                    break;
                }
                case CmdKind::OP_FB_TEXT:
                    UiInputManager::draw_ui_text_pm(interp_pix_text, interp_hd_text.data(), 240, 240, hd_scale,
                                                    c.text, dx, dy, c.color, c.shadow,
                                                    interp_hd_dirty_rows, &interp_hd_any_dirty);
                    if (draw_1x_to_gfx) {
                        UiInputManager::draw_ui_text(interp_fb, 240, 240, c.text, dx, dy, c.color, c.shadow);
                    }
                    break;
            }
        }
    }
};

static FrameInterpolator g_interp;

} // namespace

// ============================================================================
// DojaRuntime implementation
// ============================================================================

DojaRuntime::DojaRuntime() {
    g_runtime = this;
    heap_.reserve(65536);
    audio_presenters_.reserve(kPermanentAudioPresenters + kDynamicAudioPresenterRing);
    // Index 0 is null
    heap_.push_back(HeapObject{});
    // Index 1 is shared Exception / System.out placeholder
    HeapObject exc{};
    exc.kind = ObjKind::ExceptionObj;
    heap_.push_back(exc);
}

Ref DojaRuntime::audio_presenter_sound_ref(Ref ap_ref) const {
    if ((ap_ref & 0x70000000) != kAudioPresenterTag) return 0;
    size_t idx = static_cast<size_t>(ap_ref & 0x0FFFFFFF);
    if (idx >= audio_presenters_.size()) return 0;
    return audio_presenters_[idx].sound_ref;
}

int DojaRuntime::last_played_port_sound_id(int port) const {
    if (port < 0 || port >= MldAudioEngine::NUM_PORTS) return -1;
    std::lock_guard<std::mutex> lk(g_audio.mtx);
    return g_audio.ports[port].sound_id;
}

DojaRuntime::~DojaRuntime() {
    shutdown();
}

void set_network_server(const std::string& host_port, bool enable_online) {
    g_ui.has_cli_net_override = true;
    g_ui.cli_online_mode = enable_online;
    if (!host_port.empty()) {
        g_ui.cli_server_url = host_port;
    }
}

void set_player_identity(const std::string& uid, const std::string& name) {
    if (!uid.empty()) g_ui.cli_player_uid = uid;
    if (!name.empty()) g_ui.cli_player_name = name;
}

void set_custom_sav_path(const std::string& sav_path) {
    g_ui.custom_sav_path = sav_path;
}

void set_cli_fps_override(int fps) {
    g_ui.has_cli_fps_override = true;
    g_ui.cli_high_fps_mode = (fps >= 30);
    // Explicit numeric --fps 15 / --fps 60 overrides persisted high_fps_mode=2 (and any earlier --gba-feel)
    g_ui.has_cli_gba_feel = true;
    g_ui.cli_gba_feel = false;
}

void set_cli_gba_feel(bool enabled) {
    g_ui.has_cli_gba_feel = true;
    g_ui.cli_gba_feel = enabled;
    if (enabled) {
        g_ui.has_cli_fps_override = true;
        g_ui.cli_high_fps_mode = true;
    }
}

void set_cli_show_fps(bool enabled) {
    g_ui.has_cli_show_fps = true;
    g_ui.cli_show_fps = enabled;
}

void set_cli_pvp_action(int mode, uint32_t room_id) {
    g_ui.cli_pvp_mode = mode;
    g_ui.cli_pvp_room_id = room_id;
    g_ui.cli_pvp_join_retries = 0;
}

void set_cli_lang_mode(const std::string& mode) {
    g_ui.has_cli_lang_override = true;
    g_ui.cli_lang_mode = UiInputManager::parse_lang_cfg(mode);
}

void clear_cli_lang_mode() {
    g_ui.has_cli_lang_override = false;
    g_ui.cli_lang_mode = loc::LangMode::Auto;
}

void set_cli_translation_path(const std::string& path) {
    g_ui.cli_translation_path = path;
}

void set_cli_font_mode(int mode) {
    if (mode == 0 || mode == 1) {
        g_ui.has_cli_font_mode = true;
        g_ui.cli_hd_font_mode = (mode != 0);
    }
}

void set_cli_font_paths(const std::string& pixel_font, const std::string& hd_font) {
    if (!pixel_font.empty()) g_ft.cli_pixel_font_path = pixel_font;
    if (!hd_font.empty()) g_ft.cli_hd_font_path = hd_font;
}

void set_cli_audio_synth_mode(int mode) {
    if (mode == 0 || mode == 1) {
        g_audio.cli_synth_mode = mode;
    }
}

void set_cli_soundfont_path(const std::string& sf2_path) {
    if (!sf2_path.empty()) {
        g_audio.cli_sf2_path = sf2_path;
        if (g_audio.cli_synth_mode < 0) g_audio.cli_synth_mode = 1;
    }
}

void set_cli_pvp_bo3(bool v) {
    g_ui.has_cli_pvp_bo3 = true;
    g_ui.cli_pvp_bo3 = v;
    if (v) {
        g_ui.pvp_bo3_mode = true;
        g_pvp.set_preferred_format(pvp::PVP_FORMAT_TRIPLE);
    } else {
        g_ui.pvp_bo3_mode = false;
        g_pvp.set_preferred_format(pvp::PVP_FORMAT_SINGLE);
    }
}

void set_cli_assist_buster_mult(int32_t mult) { g_ui.has_cli_assist_buster = true; g_ui.cli_assist_cfg.buster_mult = mult; }
void set_cli_assist_damage_pct(int32_t pct) { g_ui.has_cli_assist_damage = true; g_ui.cli_assist_cfg.damage_taken_pct = pct; }
void set_cli_assist_encounter_pct(int32_t pct) { g_ui.has_cli_assist_encounter = true; g_ui.cli_assist_cfg.encounter_rate_pct = pct; }
void set_cli_assist_wild_boss_only(bool en) { g_ui.has_cli_assist_wild_boss = true; g_ui.cli_assist_cfg.wild_boss_only = en; }
void set_cli_assist_show_ex_boss(int32_t mode) { g_ui.has_cli_assist_show_ex_boss = true; g_ui.cli_assist_cfg.show_ex_boss = mode; }
void set_cli_assist_ex_boss_tier(int32_t tier) { g_ui.has_cli_assist_ex_boss_tier = true; g_ui.cli_assist_cfg.ex_boss_tier = tier; }
void set_cli_assist_zenny_pct(int32_t pct) { g_ui.has_cli_assist_zenny = true; g_ui.cli_assist_cfg.zenny_rate_pct = pct; }
void set_cli_assist_run_speed_pct(int32_t pct) { g_ui.has_cli_assist_run_speed = true; g_ui.cli_assist_cfg.run_speed_pct = pct; }
void set_cli_assist_auto_full_hp(bool en) { g_ui.has_cli_assist_auto_full_hp = true; g_ui.cli_assist_cfg.auto_full_hp = en; }
void set_cli_assist_always_escape(bool en) { g_ui.has_cli_assist_always_escape = true; g_ui.cli_assist_cfg.always_escape = en; }
void set_cli_assist_custom_gauge_pct(int32_t pct) { g_ui.has_cli_assist_custom_gauge = true; g_ui.cli_assist_cfg.custom_gauge_pct = pct; }
void set_cli_assist_drop_rank_mode(int32_t mode) { g_ui.has_cli_assist_drop_rank = true; g_ui.cli_assist_cfg.drop_rank_mode = mode; }

const AssistConfig& DojaRuntime::assist_config() const { return g_ui.assist_cfg; }
AssistConfig& DojaRuntime::mutable_assist_config() { return g_ui.assist_cfg; }
void DojaRuntime::save_assist_config() {
    if (headless_ || assist_self_test_ || pvp_self_test_ || autosave_self_test_ || gba_feel_self_test_) return;
    g_ui.save_config();
}
bool DojaRuntime::assist_hold_key_down() const { return g_ui.assist_hold_down; }
void DojaRuntime::set_assist_hud_status(const AssistHudStatus& st) { g_ui.assist_hud = st; }
std::string DojaRuntime::decode_game_bytes_to_utf8(const uint8_t* data, size_t len) const {
    if (!data || len == 0) return "";
    if (g_loc.has_loaded_pack()) {
        return g_loc.decode_bytes_to_utf8(data, len, cp932_to_utf8);
    }
    return cp932_to_utf8(data, len);
}

pvp::PvpClientSession& DojaRuntime::pvp_session() {
    return g_pvp;
}

std::string DojaRuntime::player_nickname() const {
    return g_ui.player_name;
}

int DojaRuntime::take_cli_pvp_action(uint32_t& room_id_out) {
    if (g_ui.cli_pvp_mode == 0) return 0;
    std::string gm = g_ui.is_lon_game ? "lon" : "pon";
    std::string pvp_uid = g_ui.effective_pvp_uid();
    g_ui.online_mode = true;
    if (g_ui.cli_pvp_mode == 1) {
        g_ui.cli_pvp_mode = 0;
        bool use_bo3 = g_ui.has_cli_pvp_bo3 ? g_ui.cli_pvp_bo3 : g_ui.pvp_bo3_mode;
        g_pvp.set_preferred_format(use_bo3 ? pvp::PVP_FORMAT_TRIPLE : pvp::PVP_FORMAT_SINGLE);
        if (g_pvp.create_room(g_ui.server_url, pvp_uid, g_ui.player_name, gm)) {
            room_id_out = g_pvp.room_id();
            std::string fmt_tag = g_pvp.is_triple_battle() ? g_ui.tr(" [三回战]", " [BO3]", " [BO3]") : "";
            g_ui.show_toast(std::string(g_ui.tr("已创建房间 #", "部屋作成 #", "Created Room #")) + std::to_string(room_id_out) + fmt_tag +
                            g_ui.tr(" 等待加入...", " 相手待機中...", " waiting..."), 180);
            return 1;
        }
        return -1;
    }
    if (g_ui.cli_pvp_mode == 2) {
        if (g_pvp.join_room(g_ui.server_url, g_ui.cli_pvp_room_id, pvp_uid, g_ui.player_name, gm)) {
            g_ui.cli_pvp_mode = 0;
            room_id_out = g_pvp.room_id();
            g_ui.show_toast(std::string(g_ui.tr("已加入 #", "参加 #", "Joined #")) + std::to_string(room_id_out) + " VS " + g_pvp.opponent_name(), 150);
            return 2;
        }
        if (++g_ui.cli_pvp_join_retries > 80) {
            g_ui.cli_pvp_mode = 0;
            return -1;
        }
        return 0;
    }
    g_ui.cli_pvp_mode = 0;
    return 0;
}

int32_t DojaRuntime::poll_local_pvp_keypad() {
    poll_events();
    if (g_ui.overlay_open) {
        return 0; // Keep local Navi neutral while player navigates the non-blocking F1 overlay!
    }
    int32_t mask = keypad_state_;
    int target_f = frame_count_ + 1;
    for (const auto& kv : injected_keys_) {
        if (kv.doja_key >= 0 && kv.doja_key < 31 && target_f >= kv.start_frame && target_f <= kv.end_frame) {
            mask |= (1 << kv.doja_key);
        }
    }
    return mask;
}

void DojaRuntime::save_full_snapshot(FullHeapSnapshot& out) const {
    out.heap = heap_;
    out.palettes.clear();
    out.offscreen_argb.clear();
    out.offscreen_pix_text.clear();
    out.offscreen_hd_text.clear();
    out.paletted_image_refs.clear();
    for (size_t i = 1; i < heap_.size(); ++i) {
        const HeapObject& o = heap_[i];
        if (o.kind == ObjKind::Palette && o.pal) {
            out.palettes.emplace_back(static_cast<Ref>(i), *o.pal);
        } else if (o.kind == ObjKind::Image && o.img && !o.img->argb.empty()) {
            out.offscreen_argb.emplace_back(static_cast<Ref>(i), o.img->argb);
            if (!o.img->pix_text.empty()) {
                out.offscreen_pix_text.emplace_back(static_cast<Ref>(i), o.img->pix_text);
            }
            if (!o.img->hd_text.empty()) {
                out.offscreen_hd_text.emplace_back(static_cast<Ref>(i), o.img->hd_text);
            }
        } else if (o.kind == ObjKind::PalettedImage && o.img) {
            out.paletted_image_refs.emplace_back(static_cast<Ref>(i), o.img->palette_ref);
        }
    }
}

void DojaRuntime::restore_full_snapshot(const FullHeapSnapshot& in) {
    heap_ = in.heap;
    for (const auto& p : in.palettes) {
        if (p.first > 0 && static_cast<size_t>(p.first) < heap_.size() && heap_[p.first].pal) {
            *heap_[p.first].pal = p.second;
        }
    }
    for (const auto& im : in.offscreen_argb) {
        if (im.first > 0 && static_cast<size_t>(im.first) < heap_.size() && heap_[im.first].img) {
            heap_[im.first].img->argb = im.second;
            heap_[im.first].img->pix_text.clear();
            heap_[im.first].img->hd_text.clear();
        }
    }
    for (const auto& pt : in.offscreen_pix_text) {
        if (pt.first > 0 && static_cast<size_t>(pt.first) < heap_.size() && heap_[pt.first].img) {
            heap_[pt.first].img->pix_text = pt.second;
        }
    }
    for (const auto& ht : in.offscreen_hd_text) {
        if (ht.first > 0 && static_cast<size_t>(ht.first) < heap_.size() && heap_[ht.first].img) {
            heap_[ht.first].img->hd_text = ht.second;
        }
    }
    for (const auto& pr : in.paletted_image_refs) {
        if (pr.first > 0 && static_cast<size_t>(pr.first) < heap_.size() && heap_[pr.first].img) {
            heap_[pr.first].img->palette_ref = pr.second;
        }
    }
    std::fill(std::begin(fb_pix_text_), std::end(fb_pix_text_), 0u);
    std::fill(fb_hd_text_.begin(), fb_hd_text_.end(), 0u);
    g_interp.reset();
}

void DojaRuntime::save_combat_snapshot(FastCombatSnapshot& out, size_t min_ref) const {
    if (out.base_heap_size == 0) {
        out.base_heap_size = heap_.size();
    }
    size_t base_lim = std::min(out.base_heap_size, heap_.size());
    out.states.clear();
    out.paletted_image_refs.clear();
    for (size_t i = std::max<size_t>(1, min_ref); i < base_lim; ++i) {
        const HeapObject& o = heap_[i];
        if (o.kind == ObjKind::ClassInstance ||
            o.kind == ObjKind::IntArray ||
            o.kind == ObjKind::RefArray ||
            o.kind == ObjKind::Random) {
            FastCombatObjState st;
            st.ref = static_cast<Ref>(i);
            st.fields_i32 = o.fields_i32;
            st.fields_i64 = o.fields_i64;
            st.rng_seed = o.rng_seed;
            out.states.push_back(std::move(st));
        } else if (o.kind == ObjKind::PalettedImage && o.img) {
            out.paletted_image_refs.emplace_back(static_cast<Ref>(i), o.img->palette_ref);
        }
    }
    out.extra_objs.clear();
    if (heap_.size() > base_lim) {
        out.extra_objs.assign(heap_.begin() + static_cast<ptrdiff_t>(base_lim), heap_.end());
    }
}

void DojaRuntime::restore_combat_snapshot(const FastCombatSnapshot& in) {
    if (in.base_heap_size > 0 && heap_.size() > in.base_heap_size) {
        heap_.resize(in.base_heap_size);
    }
    for (const auto& st : in.states) {
        if (st.ref > 0 && static_cast<size_t>(st.ref) < heap_.size()) {
            HeapObject& o = heap_[st.ref];
            o.fields_i32 = st.fields_i32;
            o.fields_i64 = st.fields_i64;
            o.rng_seed = st.rng_seed;
        }
    }
    if (!in.extra_objs.empty()) {
        heap_.insert(heap_.end(), in.extra_objs.begin(), in.extra_objs.end());
    }
    for (const auto& pr : in.paletted_image_refs) {
        if (pr.first > 0 && static_cast<size_t>(pr.first) < heap_.size() && heap_[pr.first].img) {
            heap_[pr.first].img->palette_ref = pr.second;
        }
    }
}

void DojaRuntime::reset_interpolator() {
    g_interp.reset();
    reset_gba_60hz_pacer();
}

bool DojaRuntime::gba_feel_active() const {
    if (pvp_match_active_ || g_pvp.active() || pvp_self_test_) return false;
    if (gba_feel_force_test_) return true;
    if (fast_forward_ || g_ui.is_turbo_held()) return false;
    return g_ui.high_fps_mode && g_ui.gba_feel_mode;
}

void DojaRuntime::reset_gba_60hz_pacer() {
    gba_pacer_active_ = false;
    gba_pacer_next_ns_ = 0;
}

int32_t DojaRuntime::pace_gba_60hz_interval_ms() {
    if (fast_forward_ || gba_feel_force_test_ || g_ui.is_turbo_held()) {
        return 16;
    }
    constexpr int64_t kFrameNs = 16'666'667LL; // Exact 60.000 Hz (4 sub-ticks = 15.000 Hz world)
    auto now_tp = std::chrono::steady_clock::now();
    int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now_tp.time_since_epoch()).count();
    if (!gba_pacer_active_ || gba_pacer_next_ns_ == 0 || (now_ns - gba_pacer_next_ns_) > 50'000'000LL) {
        gba_pacer_active_ = true;
        gba_pacer_next_ns_ = now_ns + kFrameNs;
        return 0; // First tick starts immediately, subsequent ticks lock to exact 60.0 Hz
    }
    if (now_ns < gba_pacer_next_ns_) {
        return 1000; // Keep CpCanvas.exe() wait loop yielding until exact 16.667 ms deadline
    }
    gba_pacer_next_ns_ += kFrameNs;
    if (gba_pacer_next_ns_ < now_ns) {
        gba_pacer_next_ns_ = now_ns + kFrameNs;
    }
    return 0;
}

void DojaRuntime::interp_push_exclude() {
    ++g_interp.exclude_depth;
}

void DojaRuntime::interp_pop_exclude() {
    if (g_interp.exclude_depth > 0) --g_interp.exclude_depth;
}

void DojaRuntime::interp_set_entity_group(uint16_t group_id, bool is_anchor) {
    g_interp.active_group = group_id;
    g_interp.active_anchor = is_anchor;
}

void DojaRuntime::interp_set_subtick_phase(bool active, int phase) {
    g_interp.subtick_active = active;
    g_interp.subtick_phase = std::clamp(phase, 0, 3);
}

void DojaRuntime::interp_test_set_subtick(bool active, int phase) {
    g_interp.subtick_active = active;
    g_interp.subtick_phase = std::clamp(phase, 0, 3);
}

bool DojaRuntime::interp_test_world_any_motion() const {
    return g_interp.world_any_motion;
}

void DojaRuntime::push_buffered_key(int doja_key) {
    if (!gba_feel_active()) return;
    if (doja_key < 0 || doja_key >= 31) return;
    int32_t mask = (1 << doja_key);
    constexpr int kBufTtl = 7; // ~115 ms at 60 Hz
    if (doja_key >= 0x10 && doja_key <= 0x13) {
        buf_dir_key_ = mask;
        buf_dir_ttl_ = kBufTtl;
    } else if (doja_key == 0x14) {
        buf_select_ = true;
        buf_select_ttl_ = kBufTtl;
    } else if (doja_key == 0x15 || doja_key == 0x16) {
        buf_soft_key_ = mask;
        buf_soft_ttl_ = kBufTtl;
    } else {
        buf_other_key_ = mask;
        buf_other_ttl_ = kBufTtl;
    }
}

int32_t DojaRuntime::peek_buffered_dir() const {
    return (buf_dir_ttl_ > 0) ? buf_dir_key_ : 0;
}

int32_t DojaRuntime::consume_buffered_dir() {
    if (buf_dir_ttl_ <= 0) return 0;
    int32_t k = buf_dir_key_;
    buf_dir_key_ = 0;
    buf_dir_ttl_ = 0;
    return k;
}

bool DojaRuntime::consume_buffered_select() {
    if (!buf_select_ || buf_select_ttl_ <= 0) return false;
    buf_select_ = false;
    buf_select_ttl_ = 0;
    return true;
}

int32_t DojaRuntime::consume_buffered_softkey() {
    if (buf_soft_ttl_ <= 0) return 0;
    int32_t k = buf_soft_key_;
    buf_soft_key_ = 0;
    buf_soft_ttl_ = 0;
    return k;
}

int32_t DojaRuntime::consume_buffered_other() {
    if (buf_other_ttl_ <= 0) return 0;
    int32_t k = buf_other_key_;
    buf_other_key_ = 0;
    buf_other_ttl_ = 0;
    return k;
}

void DojaRuntime::clear_input_buffer() {
    buf_dir_key_ = 0; buf_dir_ttl_ = 0;
    buf_select_ = false; buf_select_ttl_ = 0;
    buf_soft_key_ = 0; buf_soft_ttl_ = 0;
    buf_other_key_ = 0; buf_other_ttl_ = 0;
}

void DojaRuntime::tick_input_buffer_ttl() {
    if (buf_dir_ttl_ > 0 && --buf_dir_ttl_ == 0) buf_dir_key_ = 0;
    if (buf_select_ttl_ > 0 && --buf_select_ttl_ == 0) buf_select_ = false;
    if (buf_soft_ttl_ > 0 && --buf_soft_ttl_ == 0) buf_soft_key_ = 0;
    if (buf_other_ttl_ > 0 && --buf_other_ttl_ == 0) buf_other_key_ = 0;
}

uint32_t DojaRuntime::interp_test_img_gen(Ref img_ref) const {
    return g_interp.get_img_gen(img_ref);
}

void DojaRuntime::interp_test_begin_frame() {
    g_interp.test_capture_override = true;
    g_interp.on_screen_lock(framebuffer_, fb_pix_text_, fb_hd_text_.data(), fb_hd_dirty_rows_, fb_hd_any_dirty_, hd_scale_);
}

bool DojaRuntime::interp_test_end_and_rasterize(float alpha, uint32_t* out_fb_240x240) {
    g_interp.on_screen_unlock(framebuffer_, fb_pix_text_, fb_hd_text_.data(), fb_hd_dirty_rows_, fb_hd_any_dirty_, hd_scale_, true);
    g_interp.test_capture_override = false;
    if (!g_interp.can_interpolate) return false;
    g_interp.rasterize_subframe(*this, alpha);
    if (out_fb_240x240) {
        for (int i = 0; i < 240 * 240; ++i) {
            uint32_t pm = g_interp.interp_pix_text[i];
            out_fb_240x240[i] = (pm != 0u) ? composite_pm_over_opaque(g_interp.interp_fb[i], pm)
                                           : (g_interp.interp_fb[i] | 0xFF000000u);
        }
    }
    return true;
}

void DojaRuntime::fb_fill_rect_alpha(int rx, int ry, int rw, int rh, uint32_t argb) {
    UiInputManager::fill_rect_alpha(framebuffer_, 240, 240, rx, ry, rw, rh, argb);
    uint32_t ca = (argb >> 24) & 0xFFu;
    attenuate_text_rect(fb_pix_text_, fb_hd_text_.data(), 240, 240, hd_scale_, rx, ry, rw, rh, ca,
                        fb_hd_dirty_rows_, fb_hd_any_dirty_);
    if (g_interp.capturing && (g_interp.test_capture_override || (g_ui.high_fps_mode && sdl_renderer_ && !fast_forward_))) {
        g_interp.record_fb_rect_alpha(rx, ry, rw, rh, argb);
    }
}

void DojaRuntime::fb_draw_border(int rx, int ry, int rw, int rh, uint32_t argb) {
    UiInputManager::draw_rect_border(framebuffer_, 240, 240, rx, ry, rw, rh, argb);
    uint32_t ca = (argb >> 24) & 0xFFu;
    attenuate_text_border(fb_pix_text_, fb_hd_text_.data(), 240, 240, hd_scale_, rx, ry, rw, rh, ca,
                          fb_hd_dirty_rows_, fb_hd_any_dirty_);
    if (g_interp.capturing && (g_interp.test_capture_override || (g_ui.high_fps_mode && sdl_renderer_ && !fast_forward_))) {
        g_interp.record_fb_border(rx, ry, rw, rh, argb);
    }
}

int DojaRuntime::fb_measure_text(const std::string& utf8) const {
    return g_ui.measure_ui_text(utf8);
}

void DojaRuntime::fb_draw_text(const std::string& utf8, int x, int baseline_y, uint32_t color, bool shadow) {
    UiInputManager::draw_ui_text_pm(fb_pix_text_, fb_hd_text_.data(), 240, 240, hd_scale_,
                                    utf8, x, baseline_y, color, shadow,
                                    fb_hd_dirty_rows_, &fb_hd_any_dirty_);
    if (should_bake_1x_text_into_gfx()) {
        UiInputManager::draw_ui_text(framebuffer_, 240, 240, utf8, x, baseline_y, color, shadow);
    }
    if (g_interp.capturing && (g_interp.test_capture_override || (g_ui.high_fps_mode && sdl_renderer_ && !fast_forward_))) {
        g_interp.record_fb_text(utf8, x, baseline_y, color, shadow);
    }
}

void DojaRuntime::show_ui_toast(const std::string& msg, int frames) {
    g_ui.show_toast(msg, frames);
}

UiLang DojaRuntime::ui_lang() const {
    return g_ui.effective_ui_lang();
}

void DojaRuntime::set_config_path(const std::string& path) {
    if (!path.empty()) {
        g_ui.config_path = path;
    }
}

void DojaRuntime::set_touch_controls(bool enabled) {
    g_ui.touch.set_enabled(enabled);
}

void DojaRuntime::set_collection_mode(bool enabled) {
    g_ui.collection_mode = enabled;
}

bool DojaRuntime::init(const std::string& jar_path, const std::string& sp_path, const std::string& /*jam_path*/, int scale, const std::string& window_title) {
#if defined(__ANDROID__) || defined(__IPHONEOS__)
    g_ui.touch.set_enabled(true);
#endif
    std::string base_dir = get_exe_base_dir();
#ifdef __ANDROID__
    if (data_dir_.empty()) {
        if (const char* intr = SDL_AndroidGetInternalStoragePath(); intr && *intr) {
            data_dir_ = intr;
        } else if (const char* ext = SDL_AndroidGetExternalStoragePath(); ext && *ext) {
            data_dir_ = ext;
        }
    }
    if (asset_dir_.empty() && !data_dir_.empty()) {
        asset_dir_ = data_dir_;
    }
#elif defined(__IPHONEOS__)
    if (data_dir_.empty()) {
        if (char* pref = SDL_GetPrefPath("rmexe", "recomp")) {
            data_dir_ = pref;
            SDL_free(pref);
        }
    }
#endif
    std::string search_base = !asset_dir_.empty() ? asset_dir_ : base_dir;
    g_ui.exe_base_dir = base_dir;
    g_ui.asset_dir = asset_dir_;
    g_ui.data_dir = data_dir_;
    jar_path_ = resolve_runtime_path(jar_path, search_base);
    sp_path_ = resolve_runtime_path(sp_path, search_base);
    jar_bytes_.clear();
    jar_index_.clear();
    {
        std::ifstream jf(jar_path_, std::ios::binary | std::ios::ate);
        if (jf) {
            std::streamsize sz = jf.tellg();
            if (sz > 0) {
                jar_bytes_.resize(static_cast<size_t>(sz));
                jf.seekg(0, std::ios::beg);
                if (!jf.read(reinterpret_cast<char*>(jar_bytes_.data()), sz)) {
                    jar_bytes_.clear();
                }
            }
        }
        // Index all ZIP local entries once in memory to avoid re-opening the .jar on every load
        const uint8_t* zip_data = jar_bytes_.data();
        const size_t zip_size = jar_bytes_.size();
        size_t pos = 0;
        while (pos + 30 <= zip_size) {
            if (zip_data[pos] != 'P' || zip_data[pos + 1] != 'K' ||
                zip_data[pos + 2] != 3 || zip_data[pos + 3] != 4) {
                break;
            }
            uint16_t flags = read_le16(zip_data + pos + 6);
            uint16_t method = read_le16(zip_data + pos + 8);
            uint32_t comp_size = read_le32(zip_data + pos + 18);
            uint32_t uncomp_size = read_le32(zip_data + pos + 22);
            uint16_t name_len = read_le16(zip_data + pos + 26);
            uint16_t extra_len = read_le16(zip_data + pos + 28);
            size_t data_start = pos + 30 + name_len + extra_len;
            if (pos + 30 + name_len > zip_size) break;
            std::string entry_name(reinterpret_cast<const char*>(zip_data + pos + 30), name_len);
            if ((flags & 0x0008) && comp_size == 0) {
                for (size_t cpos = data_start; cpos + 46 <= zip_size; ++cpos) {
                    if (zip_data[cpos] == 'P' && zip_data[cpos + 1] == 'K' && zip_data[cpos + 2] == 1 && zip_data[cpos + 3] == 2) {
                        uint16_t cname_len = read_le16(zip_data + cpos + 28);
                        uint16_t cextra_len = read_le16(zip_data + cpos + 30);
                        uint16_t ccomment_len = read_le16(zip_data + cpos + 32);
                        if (cpos + 46 + cname_len <= zip_size) {
                            std::string cname(reinterpret_cast<const char*>(zip_data + cpos + 46), cname_len);
                            if (cname == entry_name) {
                                comp_size = read_le32(zip_data + cpos + 20);
                                uncomp_size = read_le32(zip_data + cpos + 24);
                                break;
                            }
                        }
                        cpos += 45 + cname_len + cextra_len + ccomment_len;
                    }
                }
            }
            if (data_start + comp_size <= zip_size) {
                jar_index_.push_back({std::move(entry_name), JarZipEntry{data_start, method, comp_size, uncomp_size}});
            }
            pos = data_start + comp_size;
            if ((flags & 0x0008) && pos + 16 <= zip_size) {
                if (zip_data[pos] == 'P' && zip_data[pos + 1] == 'K' && zip_data[pos + 2] == 7 && zip_data[pos + 3] == 8) {
                    pos += 16;
                }
            }
        }
        std::sort(jar_index_.begin(), jar_index_.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
    }
    if (g_ui.config_path == "controls.cfg") {
        if (!data_dir_.empty()) {
            g_ui.config_path = (std::filesystem::path(data_dir_) / "controls.cfg").string();
        } else if (!std::filesystem::exists(g_ui.config_path) && !base_dir.empty()) {
            g_ui.config_path = (std::filesystem::path(base_dir) / "controls.cfg").string();
        }
    }
    window_scale_ = std::max(1, scale);
    hd_scale_ = (scale >= 2) ? std::clamp(scale, 2, 4) : 3;
    g_ui.hd_scale = hd_scale_;
    fb_hd_text_.assign(static_cast<size_t>(240 * hd_scale_) * static_cast<size_t>(240 * hd_scale_), 0u);
    std::memset(fb_hd_dirty_rows_, 0, sizeof(fb_hd_dirty_rows_));
    fb_hd_any_dirty_ = false;
    std::fill(std::begin(fb_pix_text_), std::end(fb_pix_text_), 0u);
    g_ui.fps_tracker.reset();
    g_ui.uploaded_hd.clear();
    g_ui.uploaded_pix_valid = false;
    g_ui.uploaded_scene_sig = 0;
    g_ui.last_present_tp = std::chrono::steady_clock::now();
    g_ui.total_presents = 0;
    ctm_spin_count_ = 0;
    ctm_last_poll_ns_ = 0;

    g_ft.init(base_dir, asset_dir_);
    g_audio.init_soundfonts(base_dir, asset_dir_);

    // Load ScratchPad (.sp) in memory (Copy-on-Write)
    std::ifstream sp_file(sp_path_, std::ios::binary);
    if (!sp_file) {
        std::cerr << "Failed to open ScratchPad file: " << sp_path_ << "\n";
        return false;
    }
    sp_data_.assign(std::istreambuf_iterator<char>(sp_file), std::istreambuf_iterator<char>());
    // Detect 64-byte DoJa SDK header (e.g. 511,964 or 512,064 bytes)
    sp_header_offset_ = (sp_data_.size() % 100 == 64) ? 64 : 0;

    // Detect PoN ("10000") vs LoN ("10001") from ScratchPad AppParam and initialize local Capcom offline DB
    bool is_lon = (sp_path_.find("LoN") != std::string::npos);
    if (sp_header_offset_ + 410624 + 5 <= sp_data_.size()) {
        std::string ver(reinterpret_cast<const char*>(sp_data_.data() + sp_header_offset_ + 410624), 5);
        if (ver == "10001") is_lon = true;
    }
    g_ui.is_lon_game = is_lon;
    bool is_en_rom = false;
    {
        auto sys_mes2 = read_jar_Bytes("data/new/sys_mes2.dat");
        if (!sys_mes2.empty()) {
            size_t check_n = std::min<size_t>(sys_mes2.size(), 90);
            bool has_non_ascii = false;
            bool has_ascii_alpha = false;
            for (size_t i = 0; i < check_n; ++i) {
                uint8_t b = sys_mes2[i];
                if (b >= 0x80u) {
                    has_non_ascii = true;
                    break;
                }
                if ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')) {
                    has_ascii_alpha = true;
                }
            }
            is_en_rom = (!has_non_ascii && has_ascii_alpha);
        }
    }
    g_ui.is_en_rom = is_en_rom;
    std::string db_path = "capcom_local.db";
    if (!data_dir_.empty()) {
        db_path = (std::filesystem::path(data_dir_) / "capcom_local.db").string();
    } else if (!std::filesystem::exists(db_path) && !base_dir.empty()) {
        db_path = (std::filesystem::path(base_dir) / "capcom_local.db").string();
    }
    g_capcom_local.set_db_path(db_path);
    if (sp_data_.size() > sp_header_offset_) {
        g_capcom_local.register_sp_image(
            is_lon,
            sp_data_.data() + sp_header_offset_,
            sp_data_.size() - sp_header_offset_
        );
    }

    if (!g_ui.custom_sav_path.empty()) {
        sav_path_ = g_ui.custom_sav_path;
    } else if (!data_dir_.empty()) {
        std::filesystem::path droot(data_dir_);
        const char* base_game = is_lon ? "LoN" : "PoN";
        const char* region_tag = is_en_rom ? "en" : "jp";
        std::filesystem::path variant_sav = droot / (std::string(base_game) + "_" + region_tag + ".sp.sav");
        std::filesystem::path other_sav = droot / (std::string(base_game) + "_" + (is_en_rom ? "jp" : "en") + ".sp.sav");
        std::filesystem::path legacy_sav = droot / (std::string(base_game) + ".sp.sav");
        std::error_code ec;
        // One-time migration from legacy region-agnostic PoN.sp.sav / LoN.sp.sav to the variant slot
        if (!std::filesystem::exists(variant_sav, ec) && !std::filesystem::exists(other_sav, ec) &&
            std::filesystem::is_regular_file(legacy_sav, ec)) {
            std::filesystem::copy_file(legacy_sav, variant_sav, std::filesystem::copy_options::overwrite_existing, ec);
            if (!ec) {
                std::filesystem::path legacy_auto = droot / (std::string(base_game) + ".sp.sav.autosave");
                std::filesystem::path variant_auto = droot / (variant_sav.filename().string() + ".autosave");
                if (std::filesystem::is_regular_file(legacy_auto, ec) && !std::filesystem::exists(variant_auto, ec)) {
                    std::filesystem::copy_file(legacy_auto, variant_auto, std::filesystem::copy_options::overwrite_existing, ec);
                }
                std::filesystem::rename(legacy_sav, droot / (std::string(base_game) + ".sp.sav.migrated"), ec);
            }
        }
        sav_path_ = variant_sav.string();
    } else {
        sav_path_ = sp_path_ + ".sav";
    }

    load_sav_overlay();
    is_lon_ = is_lon;
    sp_save_offset_ = is_lon ? 400u : 300u;
    sp_save_payload_size_ = is_lon ? (548u * 4u) : (437u * 4u);
    autosave_path_ = sav_path_ + ".autosave";
    sp_dirty_ = false;
    sp_batch_depth_ = 0;
    manual_save_timestamp_ = file_mtime_unix_sec(sav_path_);
    reload_autosave_from_disk();
    g_ui.load_config();
    g_ui.discover_and_load_translation();
#if defined(__linux__) && !defined(__ANDROID__)
    prctl(PR_SET_PDEATHSIG, SIGHUP);
#endif
    std::signal(SIGINT, on_termination_signal);
    std::signal(SIGTERM, on_termination_signal);
#ifdef SIGHUP
    std::signal(SIGHUP, on_termination_signal);
#endif

    // Allocate screen Graphics object and default Font
    HeapObject gfx{};
    gfx.kind = ObjKind::Graphics;
    gfx.aux_i32 = 0xFFFFFFFF;
    screen_graphics_ref_ = static_cast<Ref>(heap_.size());
    heap_.push_back(gfx);

    HeapObject fnt{};
    fnt.kind = ObjKind::Font;
    default_font_ref_ = static_cast<Ref>(heap_.size());
    heap_.push_back(fnt);

    // Initialize SDL2 window & renderer (unless headless)
    if (!headless_ && scale > 0) {
#ifdef SDL_HINT_TIMER_RESOLUTION
        // Request 1ms OS timer resolution on Windows so unfocused windows in multi-instance PvP
        // never degrade to 15.625ms sleep granularity during CpCanvas.exe() frame pacing
        SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "1");
#endif
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "1");
        const uint32_t want_sdl = SDL_INIT_TIMER | SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER;
        const uint32_t missing_sdl = want_sdl & ~SDL_WasInit(want_sdl);
        if (missing_sdl != 0 && SDL_InitSubSystem(missing_sdl) != 0) {
            SDL_Log("SDL_InitSubSystem warning: %s", SDL_GetError());
            std::cerr << "SDL_Init warning: " << SDL_GetError() << "\n";
        }
        if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) != 0) {
#if defined(__linux__) && !defined(__ANDROID__)
            prctl(PR_SET_PDEATHSIG, SIGHUP);
#endif
            std::signal(SIGINT, on_termination_signal);
            std::signal(SIGTERM, on_termination_signal);
#ifdef SIGHUP
            std::signal(SIGHUP, on_termination_signal);
#endif
            g_ui.load_config();
            if (!std::ifstream(g_ui.config_path).good()) {
                g_ui.save_config();
            }
            g_ui.open_controllers();
            int init_h = g_ui.show_softkey_bar ? 260 : 240;
            const char* wtitle = window_title.empty() ? "Rockman EXE Mobile Recomp (PoN / LoN)" : window_title.c_str();
            SDL_Window* win = static_cast<SDL_Window*>(sdl_window_);
            if (win) {
                SDL_SetWindowTitle(win, wtitle);
#if !defined(__ANDROID__) && !defined(__IPHONEOS__)
                if (!g_ui.is_fullscreen && !g_ui.touch.enabled()) {
                    SDL_SetWindowSize(win, 240 * window_scale_, init_h * window_scale_);
                }
#endif
            } else {
#if defined(__ANDROID__) || defined(__IPHONEOS__)
                uint32_t win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
#else
                uint32_t win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
#endif
                win = SDL_CreateWindow(
                    wtitle,
                    SDL_WINDOWPOS_CENTERED,
                    SDL_WINDOWPOS_CENTERED,
                    240 * window_scale_,
                    init_h * window_scale_,
                    win_flags
                );
            }
            if (win) {
                sdl_window_ = win;
                // Disable SDL2's default text-input mode during gameplay so Chinese IME never intercepts WASD/ZX/F1/Esc
                SDL_StopTextInput();
                SDL_Renderer* ren = static_cast<SDL_Renderer*>(sdl_renderer_);
                if (!ren) {
                    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
                    if (!ren) {
                        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
                    }
                }
                sdl_renderer_ = ren;
                if (ren) {
                    if (!g_ui.touch.enabled()) {
                        int init_s = g_ui.hd_font_mode ? hd_scale_ : 1;
                        SDL_RenderSetLogicalSize(ren, 240 * init_s, init_h * init_s);
                    } else {
                        SDL_RenderSetLogicalSize(ren, 0, 0);
                    }
                    sdl_texture_ = SDL_CreateTexture(
                        ren,
                        SDL_PIXELFORMAT_ARGB8888,
                        SDL_TEXTUREACCESS_STREAMING,
                        240,
                        260
                    );
                    if (sdl_texture_) {
                        SDL_SetTextureScaleMode(static_cast<SDL_Texture*>(sdl_texture_), SDL_ScaleModeNearest);
                    }
                    sdl_texture_hd_ = SDL_CreateTexture(
                        ren,
                        SDL_PIXELFORMAT_ARGB8888,
                        SDL_TEXTUREACCESS_STREAMING,
                        240 * hd_scale_,
                        260 * hd_scale_
                    );
                    if (sdl_texture_hd_) {
                        SDL_SetTextureScaleMode(static_cast<SDL_Texture*>(sdl_texture_hd_), SDL_ScaleModeLinear);
                    }
                }
            }
            g_audio.init_sdl_audio();
            std::string fps_tag = !g_ui.high_fps_mode ? "15FPS" : (g_ui.gba_feel_mode ? "60Hz GBA" : "60FPS");
            if (g_ui.touch.enabled()) {
                g_ui.show_toast(
                    g_ui.online_mode
                        ? (std::string(g_ui.tr("在线 (", "通信 (", "Online (")) + g_ui.server_url + ") | " + fps_tag +
                           g_ui.tr(" | MENU:设置", " | MENU:設定", " | MENU:Opt"))
                        : (std::string(g_ui.tr("当前: ", "現在: ", "Mode: ")) + fps_tag +
                           g_ui.tr(" | 点 MENU 打开设置/布局", " | MENUで設定/配置", " | Tap MENU for Options")),
                    120
                );
            } else {
                g_ui.show_toast(
                    g_ui.online_mode
                        ? (std::string(g_ui.tr("在线 (", "通信 (", "Online (")) + g_ui.server_url + ") | " + fps_tag +
                           g_ui.tr(" | F1:设置 F3:帧率", " | F1:設定 F3:FPS", " | F1:Menu F3:FPS"))
                        : (std::string(g_ui.tr("当前: ", "現在: ", "Mode: ")) + fps_tag +
                           g_ui.tr(" | F1:设置  F3:切换60/15帧", " | F1:設定  F3:60/15FPS切替", " | F1:Menu  F3:60/15 FPS")),
                    120
                );
            }
        }
    }

    std::fill(std::begin(framebuffer_), std::end(framebuffer_), 0xFF000000u);
    return true;
}

void DojaRuntime::shutdown() {
    if (shut_down_) return;
    shut_down_ = true;
    if (sp_dirty_) save_sav_overlay();
    g_http_conns.clear();
    g_interp.reset();
    g_pvp.close_udp();
    g_ui.stop_probe_worker();
    g_ui.close_controllers();
    g_audio.shutdown_sdl_audio();
    g_ui.uploaded_hd.clear();
    g_ui.uploaded_pix_valid = false;
    g_ui.uploaded_scene_sig = 0;
    jar_bytes_.clear();
    jar_index_.clear();
    if (sdl_texture_hd_) {
        SDL_DestroyTexture(static_cast<SDL_Texture*>(sdl_texture_hd_));
        sdl_texture_hd_ = nullptr;
    }
    if (sdl_texture_) {
        SDL_DestroyTexture(static_cast<SDL_Texture*>(sdl_texture_));
        sdl_texture_ = nullptr;
    }
    if (!borrows_launcher_sdl_) {
        if (sdl_renderer_) SDL_DestroyRenderer(static_cast<SDL_Renderer*>(sdl_renderer_));
        if (sdl_window_) SDL_DestroyWindow(static_cast<SDL_Window*>(sdl_window_));
        if (SDL_WasInit(0) != 0) SDL_Quit();
    }
    sdl_renderer_ = nullptr;
    sdl_window_ = nullptr;
    if (g_runtime == this) {
        g_runtime = nullptr;
    }
}

namespace {

[[noreturn]] void clean_exit_runtime(DojaRuntime& rt, bool save_ui_cfg, int code) {
    if (save_ui_cfg) {
        g_ui.save_config();
    }
    rt.shutdown();
    // This exits the whole process, not just a game borrowing launcher SDL.
    if (SDL_WasInit(0) != 0) SDL_Quit();
    std::exit(code);
}

} // namespace

void DojaRuntime::load_sav_overlay() {
    std::ifstream sav(sav_path_, std::ios::binary);
    if (!sav) return;
    // Supports both legacy 4096-byte .sav files and full ScratchPad overlays
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(sav)), std::istreambuf_iterator<char>());
    if (sp_header_offset_ + buf.size() <= sp_data_.size()) {
        std::memcpy(sp_data_.data() + sp_header_offset_, buf.data(), buf.size());
    }
}

void DojaRuntime::save_sav_overlay() {
    if (assist_self_test_ || pvp_self_test_ || gba_feel_self_test_) return;
    if (sp_data_.size() <= sp_header_offset_) return;
    // Persist full mutable ScratchPad image (excluding 64-byte SDK header) so local saves,
    // downloaded quests (QDawn), ranking courses (GetRank), and sys_dat all persist cleanly
    size_t save_len = sp_data_.size() - sp_header_offset_;
    std::ofstream sav(sav_path_, std::ios::binary | std::ios::trunc);
    if (sav) {
        sav.write(reinterpret_cast<const char*>(sp_data_.data() + sp_header_offset_), save_len);
        if (sav.good()) {
            sp_dirty_ = false;
        }
    }
}

bool DojaRuntime::auto_save_enabled() const {
    return g_ui.auto_save_enabled;
}

void DojaRuntime::set_auto_save_enabled(bool en) {
    g_ui.auto_save_enabled = en;
}

bool DojaRuntime::has_manual_save() const {
    const size_t base = sp_header_offset_ + sp_save_offset_;
    if (base + sp_save_payload_size_ > sp_data_.size()) return false;
    SaveSlotSummary tmp{};
    return parse_raw_save_payload(sp_data_.data() + base, sp_save_payload_size_, is_lon_, tmp);
}

bool DojaRuntime::has_auto_save() const {
    if (!has_autosave_ || autosave_payload_.size() != sp_save_payload_size_) return false;
    SaveSlotSummary tmp{};
    return parse_raw_save_payload(autosave_payload_.data(), autosave_payload_.size(), is_lon_, tmp);
}

void DojaRuntime::set_location_name_tables(std::vector<std::string> map_names, std::vector<std::string> machi_names) {
    map_name_table_ = std::move(map_names);
    machi_name_table_ = std::move(machi_names);
}

std::string DojaRuntime::resolve_location_name(int32_t back_menu, int32_t map_no, int32_t machi_no) const {
    if (back_menu == 3) {
        if (map_no >= 0 && static_cast<size_t>(map_no) < map_name_table_.size() && !map_name_table_[static_cast<size_t>(map_no)].empty()) {
            return map_name_table_[static_cast<size_t>(map_no)];
        }
        return std::string(g_ui.tr("电脑世界 #", "電脳世界 #", "Cyberworld #")) + std::to_string(map_no);
    }
    if (machi_no >= 0 && static_cast<size_t>(machi_no) < machi_name_table_.size() && !machi_name_table_[static_cast<size_t>(machi_no)].empty()) {
        return machi_name_table_[static_cast<size_t>(machi_no)];
    }
    return std::string(g_ui.tr("现实区域 #", "現実エリア #", "Real World #")) + std::to_string(machi_no);
}

SaveSlotSummary DojaRuntime::get_manual_save_summary() const {
    SaveSlotSummary out{};
    out.is_autosave = false;
    const size_t base = sp_header_offset_ + sp_save_offset_;
    if (base + sp_save_payload_size_ > sp_data_.size()) return out;
    const uint8_t* ptr = sp_data_.data() + base;
    if (!parse_raw_save_payload(ptr, sp_save_payload_size_, is_lon_, out)) return out;
    uint32_t cur_crc = fnv1a_32(ptr, sp_save_payload_size_);
    if (has_autosave_ && cur_crc == autosave_manual_crc_hint_ && autosave_manual_ts_hint_ > 0) {
        out.timestamp = autosave_manual_ts_hint_;
    } else {
        out.timestamp = (manual_save_timestamp_ > 0) ? manual_save_timestamp_ : file_mtime_unix_sec(sav_path_);
    }
    out.location_name = resolve_location_name(out.back_menu, out.map_no, out.machi_no);
    return out;
}

SaveSlotSummary DojaRuntime::get_auto_save_summary() const {
    SaveSlotSummary out{};
    out.is_autosave = true;
    if (!has_autosave_ || autosave_payload_.size() != sp_save_payload_size_) return out;
    if (!parse_raw_save_payload(autosave_payload_.data(), autosave_payload_.size(), is_lon_, out)) {
        out = SaveSlotSummary{};
        out.is_autosave = true;
        return out;
    }
    out.timestamp = autosave_timestamp_;
    out.location_name = resolve_location_name(out.back_menu, out.map_no, out.machi_no);
    return out;
}

void DojaRuntime::begin_autosave_capture() {
    autosave_capture_buf_.clear();
    autosave_capture_active_ = true;
}

void DojaRuntime::abort_autosave_capture() {
    autosave_capture_active_ = false;
    autosave_capture_buf_.clear();
}

bool DojaRuntime::commit_autosave_capture(const SaveSlotSummary& meta) {
    autosave_capture_active_ = false;
    if (autosave_capture_buf_.size() != sp_save_payload_size_) {
        autosave_capture_buf_.clear();
        return false;
    }
    if (read_be32(autosave_capture_buf_.data() + 3 * 4) <= 0 || autosave_path_.empty()) {
        autosave_capture_buf_.clear();
        return false;
    }
    const SaveSlotSummary cur_manual = get_manual_save_summary();
    uint32_t manual_crc = 0;
    const size_t base = sp_header_offset_ + sp_save_offset_;
    if (base + sp_save_payload_size_ <= sp_data_.size()) {
        manual_crc = fnv1a_32(sp_data_.data() + base, sp_save_payload_size_);
    }
    const int64_t now_ts = static_cast<int64_t>(std::time(nullptr));

    AutosaveFileHeader hdr{};
    std::memcpy(hdr.magic, "RMEXAS01", 8);
    hdr.version = 1u;
    hdr.game_kind = is_lon_ ? 1u : 0u;
    hdr.timestamp = now_ts;
    hdr.manual_crc_at_save = manual_crc;
    hdr.manual_ts_hint = cur_manual.exists ? cur_manual.timestamp : 0;
    hdr.sina_no = meta.sina_no;
    hdr.back_menu = meta.back_menu;
    hdr.map_no = meta.map_no;
    hdr.machi_no = meta.machi_no;
    hdr.now_hp = meta.now_hp;
    hdr.max_hp = meta.max_hp;
    hdr.zenny = meta.zenny;
    hdr.payload_size = static_cast<uint32_t>(sp_save_payload_size_);
    hdr.payload_crc = fnv1a_32(autosave_capture_buf_.data(), sp_save_payload_size_);

    const std::string tmp_path = autosave_path_ + ".tmp";
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            autosave_capture_buf_.clear();
            return false;
        }
        out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        out.write(reinterpret_cast<const char*>(autosave_capture_buf_.data()),
                  static_cast<std::streamsize>(sp_save_payload_size_));
        if (!out.good()) {
            std::remove(tmp_path.c_str());
            autosave_capture_buf_.clear();
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, autosave_path_, ec);
    if (ec) {
        std::ofstream out(autosave_path_, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::remove(tmp_path.c_str());
            autosave_capture_buf_.clear();
            return false;
        }
        out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        out.write(reinterpret_cast<const char*>(autosave_capture_buf_.data()),
                  static_cast<std::streamsize>(sp_save_payload_size_));
        bool ok = out.good();
        std::remove(tmp_path.c_str());
        if (!ok) {
            autosave_capture_buf_.clear();
            return false;
        }
    }
    has_autosave_ = true;
    autosave_timestamp_ = now_ts;
    autosave_manual_crc_hint_ = manual_crc;
    autosave_manual_ts_hint_ = hdr.manual_ts_hint;
    autosave_payload_ = std::move(autosave_capture_buf_);
    autosave_capture_buf_.clear();
    trigger_autosave_badge();
    return true;
}

bool DojaRuntime::arm_oneshot_autosave_read() {
    if (!has_auto_save()) {
        oneshot_autosave_read_ = false;
        return false;
    }
    oneshot_autosave_read_ = true;
    return true;
}

void DojaRuntime::disarm_oneshot_autosave_read() {
    oneshot_autosave_read_ = false;
}

void DojaRuntime::clear_autosave() {
    has_autosave_ = false;
    oneshot_autosave_read_ = false;
    autosave_capture_active_ = false;
    autosave_capture_buf_.clear();
    autosave_payload_.clear();
    autosave_timestamp_ = 0;
    autosave_manual_crc_hint_ = 0;
    autosave_manual_ts_hint_ = 0;
    if (!autosave_path_.empty()) {
        std::error_code ec;
        std::filesystem::remove(autosave_path_, ec);
        std::filesystem::remove(autosave_path_ + ".tmp", ec);
    }
}

void DojaRuntime::begin_sp_batch_write() {
    ++sp_batch_depth_;
}

void DojaRuntime::end_sp_batch_write() {
    if (sp_batch_depth_ > 0) {
        --sp_batch_depth_;
    }
    if (sp_batch_depth_ == 0 && sp_dirty_) {
        save_sav_overlay();
    }
}

bool DojaRuntime::reload_autosave_from_disk() {
    has_autosave_ = false;
    autosave_timestamp_ = 0;
    autosave_manual_crc_hint_ = 0;
    autosave_manual_ts_hint_ = 0;
    autosave_payload_.clear();
    if (autosave_path_.empty()) return false;
    std::ifstream in(autosave_path_, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const size_t expected_total = sizeof(AutosaveFileHeader) + sp_save_payload_size_;
    if (raw.size() != expected_total) return false;
    AutosaveFileHeader hdr{};
    std::memcpy(&hdr, raw.data(), sizeof(AutosaveFileHeader));
    if (std::memcmp(hdr.magic, "RMEXAS01", 8) != 0) return false;
    if (hdr.version != 1u) return false;
    if (hdr.game_kind != (is_lon_ ? 1u : 0u)) return false;
    if (hdr.payload_size != sp_save_payload_size_) return false;
    const uint8_t* payload_ptr = raw.data() + sizeof(AutosaveFileHeader);
    if (fnv1a_32(payload_ptr, sp_save_payload_size_) != hdr.payload_crc) return false;
    if (read_be32(payload_ptr + 3 * 4) <= 0) return false;
    has_autosave_ = true;
    autosave_timestamp_ = hdr.timestamp;
    autosave_manual_crc_hint_ = hdr.manual_crc_at_save;
    autosave_manual_ts_hint_ = hdr.manual_ts_hint;
    autosave_payload_.assign(payload_ptr, payload_ptr + sp_save_payload_size_);
    return true;
}

int DojaRuntime::consume_pending_save_load_request() {
    int req = pending_save_load_request_;
    pending_save_load_request_ = 0;
    return req;
}

void DojaRuntime::request_save_load(int slot) {
    if (slot == 1 || slot == 2) {
        pending_save_load_request_ = slot;
    }
}

void DojaRuntime::trigger_autosave_badge() {
    if (headless_ || pvp_match_active_ || pvp_self_test_) return;
    g_ui.autosave_badge_until_ms = pvp::steady_millis() + 1800ULL;
}

int DojaRuntime::run_save_slot_chooser_modal(const SaveSlotSummary& auto_sum, const SaveSlotSummary& manual_sum) {
    if (!sdl_window_ || !sdl_renderer_ || headless_) return 1;
    SDL_Renderer* ren = static_cast<SDL_Renderer*>(sdl_renderer_);
    SDL_Texture* tex_pix = static_cast<SDL_Texture*>(sdl_texture_);
    SDL_Texture* tex_hd = static_cast<SDL_Texture*>(sdl_texture_hd_);
    if (!tex_pix && !tex_hd) return 1;

    auto modal_t0 = std::chrono::steady_clock::now();
    keypad_state_ = 0;
    g_ui.clear_held_states();

    int sel = (auto_sum.timestamp >= manual_sum.timestamp) ? 0 : 1; // 0 = Auto, 1 = Manual
    int choice = 0;
    bool done = false;
    int stick_dir = 0;
    uint32_t prev_touch_mask = 0u;

    auto matches_act = [&](int act_idx, SDL_Keycode k) {
        return (g_ui.binds[act_idx].keys[0] != SDLK_UNKNOWN && g_ui.binds[act_idx].keys[0] == k) ||
               (g_ui.binds[act_idx].keys[1] != SDLK_UNKNOWN && g_ui.binds[act_idx].keys[1] == k);
    };
    auto truncate_fit = [&](std::string txt, int max_px) {
        if (g_ui.measure_ui_text(txt) <= max_px) return txt;
        while (g_ui.measure_ui_text(txt + "..") > max_px && txt.size() > 3) {
            UiInputManager::pop_utf8_char(txt);
        }
        return txt + "..";
    };

    while (!done) {
        if (g_quit_signal.load(std::memory_order_relaxed)) {
            clean_exit_runtime(*this, true, 0);
        }

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT ||
                ev.type == SDL_APP_TERMINATING ||
                (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) {
                clean_exit_runtime(*this, true, 0);
            } else if (ev.type == SDL_APP_WILLENTERBACKGROUND) {
                g_ui.save_config();
                if (sp_dirty_) save_sav_overlay();
                continue;
            } else if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED) {
                g_ui.open_controllers();
                continue;
            }

            if (g_ui.touch.enabled()) {
                int out_w = 0, out_h = 0;
                SDL_GetRendererOutputSize(ren, &out_w, &out_h);
                g_ui.touch.update_layout(out_w, out_h, g_ui.show_softkey_bar ? 260 : 240);
                TouchActionDelta td;
                if (g_ui.touch.handle_event(ev, out_w, out_h, false, td)) {
                    uint32_t newly = td.doja_mask & ~prev_touch_mask;
                    prev_touch_mask = td.doja_mask;
                    if ((newly & ((1u << 0x11) | (1u << 0x13))) != 0u) {
                        sel = 1 - sel;
                    } else if ((newly & (1u << 0x14)) != 0u) {
                        choice = (sel == 0) ? 2 : 1;
                        done = true;
                        break;
                    } else if ((newly & (1u << 0x0A)) != 0u) {
                        choice = 0;
                        done = true;
                        break;
                    }
                    if (td.has_game_tap && td.game_tap_x >= 12 && td.game_tap_x < 228) {
                        if (td.game_tap_y >= 48 && td.game_tap_y < 112) {
                            choice = 2;
                            done = true;
                            break;
                        } else if (td.game_tap_y >= 118 && td.game_tap_y < 182) {
                            choice = 1;
                            done = true;
                            break;
                        }
                    }
                    continue;
                }
            }

            if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                SDL_Keycode k = ev.key.keysym.sym;
                if (k == SDLK_UP || k == SDLK_DOWN || matches_act(ACT_UP, k) || matches_act(ACT_DOWN, k)) {
                    sel = 1 - sel;
                } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE || matches_act(ACT_SELECT, k)) {
                    choice = (sel == 0) ? 2 : 1;
                    done = true;
                } else if (k == SDLK_ESCAPE || k == SDLK_BACKSPACE || k == SDLK_AC_BACK || matches_act(ACT_CANCEL, k)) {
                    choice = 0;
                    done = true;
                }
            } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                int b = ev.cbutton.button;
                if (b == SDL_CONTROLLER_BUTTON_DPAD_UP || b == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                    sel = 1 - sel;
                } else if (b == SDL_CONTROLLER_BUTTON_A || b == SDL_CONTROLLER_BUTTON_START) {
                    choice = (sel == 0) ? 2 : 1;
                    done = true;
                } else if (b == SDL_CONTROLLER_BUTTON_B || b == SDL_CONTROLLER_BUTTON_BACK) {
                    choice = 0;
                    done = true;
                }
            } else if (ev.type == SDL_CONTROLLERAXISMOTION && ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                int nd = (ev.caxis.value < -16000) ? -1 : ((ev.caxis.value > 16000) ? 1 : 0);
                if (nd != 0 && nd != stick_dir) {
                    sel = 1 - sel;
                }
                stick_dir = nd;
            } else if (!g_ui.touch.enabled() && ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                float lx = 0.0f, ly = 0.0f;
                SDL_RenderWindowToLogical(ren, ev.button.x, ev.button.y, &lx, &ly);
                int s = std::max(1, g_ui.active_ui_scale());
                int gx = static_cast<int>(lx) / s;
                int gy = static_cast<int>(ly) / s;
                if (gx >= 12 && gx < 228) {
                    if (gy >= 48 && gy < 112) {
                        choice = 2;
                        done = true;
                    } else if (gy >= 118 && gy < 182) {
                        choice = 1;
                        done = true;
                    }
                }
            }
        }
        if (done) break;

        g_ui.compose_display_buffer(framebuffer_, fb_pix_text_, fb_hd_text_.data(), hd_scale_, 0, false, true);
        g_ui.ui_fill_rect(0, 0, 240, 240, 0xCC060A16u);
        g_ui.ui_fill_rect(6, 18, 228, 204, 0xF4101A32u);
        g_ui.ui_draw_border(6, 18, 228, 204, 0xFF5A8AE0u);

        g_ui.ui_fill_rect(8, 20, 224, 20, 0xFF1A2D54u);
        g_ui.ui_draw_border(8, 20, 224, 20, 0xFF4F78C8u);
        std::string hdr = g_ui.tr("选择要读取的存档", "ロードするセーブを選択", "Select Save Slot to Load");
        g_ui.ui_draw_text(hdr, 120 - g_ui.measure_ui_text(hdr) / 2, 34, 0xFFFFFFFFu);

        const UiLang lang = g_ui.effective_ui_lang();
        auto fmt_ch = [&](int32_t sina_no) -> std::string {
            if (lang == UiLang::En) return "Ch." + std::to_string(sina_no);
            return std::string("第") + std::to_string(sina_no) + (lang == UiLang::Jp ? "話" : "章");
        };
        auto draw_slot_card = [&](int idx, int y, const SaveSlotSummary& sum, bool is_auto) {
            const bool is_sel = (sel == idx);
            uint32_t bg = is_sel ? (is_auto ? 0xFF163256u : 0xFF282B4Eu) : 0xFF0D162Au;
            uint32_t bd = is_sel ? (is_auto ? 0xFF68D8FFu : 0xFFFFD866u) : 0xFF344A74u;
            g_ui.ui_fill_rect(12, y, 216, 64, bg);
            g_ui.ui_draw_border(12, y, 216, 64, bd);
            if (is_sel) {
                g_ui.ui_draw_border(13, y + 1, 214, 62, bd);
            }

            std::string title = is_auto
                ? g_ui.tr("自动存档 (AUTO)", "自動セーブ (AUTO)", "AUTO SAVE")
                : g_ui.tr("手动存档 (MANUAL)", "手動セーブ (MANUAL)", "MANUAL SAVE");
            uint32_t tcol = is_auto ? 0xFF74D8FFu : 0xFFFFD874u;
            std::string sel_pfx = is_sel ? g_ui.tr("▶ ", "▶ ", "> ") : "  ";
            g_ui.ui_draw_text(sel_pfx + title, 18, y + 17, tcol);

            bool is_newer = is_auto ? (auto_sum.timestamp >= manual_sum.timestamp)
                                    : (manual_sum.timestamp > auto_sum.timestamp);
            if (is_newer) {
                std::string badge = g_ui.tr("[最新]", "[最新]", "[NEW]");
                g_ui.ui_draw_text(badge, 220 - g_ui.measure_ui_text(badge), y + 17, 0xFF88FFAAu);
            }

            std::string loc = truncate_fit(fmt_ch(sum.sina_no) + "  " + sum.location_name, 202);
            std::string info = "HP " + std::to_string(sum.now_hp) + "/" + std::to_string(sum.max_hp) +
                               "   " + format_save_timestamp(sum.timestamp);
            g_ui.ui_draw_text(loc, 20, y + 37, 0xFFEBF2FFu);
            g_ui.ui_draw_text(info, 20, y + 55, 0xFFAEC4E4u);
        };

        draw_slot_card(0, 48, auto_sum, true);
        draw_slot_card(1, 118, manual_sum, false);

        std::string f1 = g_ui.tr("↑↓:选择  确认:读档  取消:返回标题", "↑↓:選択  決定:ロード  戻る:タイトル", "Up/Dn:Pick  OK:Load  Cancel:Title");
        std::string f2 = g_ui.tr("自动档与手动档独立存储，互不覆盖", "自動・手動セーブは独立保存", "Auto & Manual saves do not overwrite");
        g_ui.ui_draw_text(f1, 120 - g_ui.measure_ui_text(f1) / 2, 198, 0xFF88EEFFu);
        g_ui.ui_draw_text(f2, 120 - g_ui.measure_ui_text(f2) / 2, 214, 0xFF889CC0u);

        g_ui.present_sdl_frame(ren, tex_pix, tex_hd);
        SDL_Delay(16);
    }

    keypad_state_ = 0;
    g_ui.clear_held_states();
    auto modal_t1 = std::chrono::steady_clock::now();
    g_ui.paused_duration_ms += std::chrono::duration_cast<std::chrono::milliseconds>(modal_t1 - modal_t0).count();
    return choice;
}

Ref DojaRuntime::alloc_object(uint16_t class_id, size_t num_i32_fields, size_t num_i64_fields) {
    HeapObject obj{};
    obj.kind = ObjKind::ClassInstance;
    obj.class_id = class_id;
    obj.fields_i32.assign(num_i32_fields, 0);
    obj.fields_i64.assign(num_i64_fields, 0);
    Ref r = static_cast<Ref>(heap_.size());
    heap_.push_back(std::move(obj));
    return r;
}

Ref DojaRuntime::alloc_int_array(int32_t count) {
    if (count < 0) throw JavaException(1);
    HeapObject obj{};
    obj.kind = ObjKind::IntArray;
    obj.fields_i32.assign(static_cast<size_t>(count), 0);
    Ref r = static_cast<Ref>(heap_.size());
    heap_.push_back(std::move(obj));
    return r;
}

Ref DojaRuntime::alloc_byte_array(int32_t count) {
    if (count < 0) throw JavaException(1);
    HeapObject obj{};
    obj.kind = ObjKind::ByteArray;
    obj.bytes.assign(static_cast<size_t>(count), 0);
    Ref r = static_cast<Ref>(heap_.size());
    heap_.push_back(std::move(obj));
    return r;
}

Ref DojaRuntime::alloc_ref_array(int32_t count) {
    if (count < 0) throw JavaException(1);
    HeapObject obj{};
    obj.kind = ObjKind::RefArray;
    obj.fields_i32.assign(static_cast<size_t>(count), 0);
    Ref r = static_cast<Ref>(heap_.size());
    heap_.push_back(std::move(obj));
    return r;
}

Ref DojaRuntime::alloc_multi_int_array(int32_t dim1, int32_t dim2) {
    Ref outer = alloc_ref_array(dim1);
    for (int32_t i = 0; i < dim1; ++i) {
        Ref inner = alloc_int_array(dim2);
        heap_[outer].fields_i32[i] = inner;
    }
    return outer;
}

Ref DojaRuntime::alloc_multi_byte_array(int32_t dim1, int32_t dim2) {
    Ref outer = alloc_ref_array(dim1);
    for (int32_t i = 0; i < dim1; ++i) {
        Ref inner = alloc_byte_array(dim2);
        heap_[outer].fields_i32[i] = inner;
    }
    return outer;
}

Ref DojaRuntime::alloc_multi_int_array3(int32_t dim1, int32_t dim2, int32_t dim3) {
    Ref outer = alloc_ref_array(dim1);
    for (int32_t i = 0; i < dim1; ++i) {
        Ref mid = alloc_multi_int_array(dim2, dim3);
        heap_[outer].fields_i32[i] = mid;
    }
    return outer;
}

Ref DojaRuntime::alloc_raw_string(const std::string& utf8) {
    HeapObject obj{};
    obj.kind = ObjKind::String;
    obj.str = utf8;
    Ref r = static_cast<Ref>(heap_.size());
    heap_.push_back(std::move(obj));
    return r;
}

Ref DojaRuntime::alloc_string(const std::string& utf8) {
    if (g_loc.is_enabled()) {
        return alloc_raw_string(g_loc.translate_class_string(utf8));
    }
    return alloc_raw_string(utf8);
}

int32_t DojaRuntime::array_length(Ref r) {
    HeapObject& o = get(r);
    if (o.kind == ObjKind::ByteArray) {
        return static_cast<int32_t>(o.bytes.size());
    }
    return static_cast<int32_t>(o.fields_i32.size());
}

int32_t& DojaRuntime::iaload(Ref arr, int32_t idx) {
    HeapObject& o = get(arr);
    if (idx < 0 || static_cast<size_t>(idx) >= o.fields_i32.size()) {
        throw JavaException(1, "iaload", idx, static_cast<int32_t>(o.fields_i32.size()));
    }
    return o.fields_i32[idx];
}

int32_t DojaRuntime::baload(Ref arr, int32_t idx) {
    HeapObject& o = get(arr);
    if (idx < 0 || static_cast<size_t>(idx) >= o.bytes.size()) {
        throw JavaException(1, "baload", idx, static_cast<int32_t>(o.bytes.size()));
    }
    return static_cast<int8_t>(o.bytes[idx]);
}

void DojaRuntime::bastore(Ref arr, int32_t idx, int32_t val) {
    HeapObject& o = get(arr);
    if (idx < 0 || static_cast<size_t>(idx) >= o.bytes.size()) {
        throw JavaException(1, "bastore", idx, static_cast<int32_t>(o.bytes.size()));
    }
    o.bytes[idx] = static_cast<uint8_t>(val & 0xFF);
}

std::vector<uint8_t> DojaRuntime::read_jar_Bytes(const std::string& entry_path) {
    std::string clean_target = entry_path;
    while (!clean_target.empty() && clean_target[0] == '/') {
        clean_target.erase(0, 1);
    }
    if (!jar_bytes_.empty() && !jar_index_.empty()) {
        auto it = std::lower_bound(jar_index_.begin(), jar_index_.end(), clean_target,
            [](const auto& kv, const std::string& key) { return kv.first < key; });
        if (it != jar_index_.end() && it->first == clean_target) {
            const JarZipEntry& e = it->second;
            std::vector<uint8_t> out;
            if (e.method == 0) {
                out.assign(jar_bytes_.data() + e.data_start, jar_bytes_.data() + e.data_start + e.comp_size);
                return out;
            }
            if (e.method == 8) {
                out.resize(e.uncomp_size > 0 ? e.uncomp_size : e.comp_size * 4 + 4096);
                z_stream strm{};
                strm.next_in = const_cast<Bytef*>(jar_bytes_.data() + e.data_start);
                strm.avail_in = e.comp_size;
                strm.next_out = out.data();
                strm.avail_out = out.size();
                if (inflateInit2(&strm, -MAX_WBITS) != Z_OK) return {};
                int ret = inflate(&strm, Z_FINISH);
                while (ret == Z_OK || ret == Z_BUF_ERROR) {
                    if (strm.avail_in == 0) break;
                    size_t old_sz = out.size();
                    out.resize(old_sz * 2);
                    strm.next_out = out.data() + strm.total_out;
                    strm.avail_out = out.size() - strm.total_out;
                    ret = inflate(&strm, Z_FINISH);
                }
                out.resize(strm.total_out);
                inflateEnd(&strm);
                return out;
            }
        }
        return {};
    }
    std::ifstream jf(jar_path_, std::ios::binary);
    if (!jf) return {};
    std::vector<uint8_t> zip_bytes((std::istreambuf_iterator<char>(jf)), std::istreambuf_iterator<char>());
    std::vector<uint8_t> out;
    extract_zip_entry(zip_bytes.data(), zip_bytes.size(), clean_target, out);
    return out;
}

void DojaRuntime::draw_image_internal(HeapObject& gfx, Ref img_ref, int dx, int dy, int sx, int sy, int sw, int sh, int dw, int dh) {
    if (img_ref <= 0 || dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;

    bool src_has_text = false;
    {
        HeapObject& s_obj = get(img_ref);
        if (s_obj.img) {
            if (!s_obj.img->is_paletted) {
                src_has_text = !s_obj.img->pix_text.empty() || !s_obj.img->hd_text.empty();
            } else if (s_obj.img->source_gif_hash != 0 && g_loc.is_enabled()) {
                src_has_text = (g_loc.find_image_overlay(s_obj.img->source_gif_hash) != nullptr);
            }
        }
    }

    SurfaceTarget dst{framebuffer_, fb_pix_text_, fb_hd_text_.data(), 240, 240, hd_scale_,
                      fb_hd_dirty_rows_, &fb_hd_any_dirty_};
    if (gfx.target_image > 0) {
        HeapObject& t_obj = get(gfx.target_image);
        if (t_obj.img && !t_obj.img->argb.empty()) {
            int tw = t_obj.img->width;
            int th = t_obj.img->height;
            if (src_has_text) {
                if (t_obj.img->pix_text.empty()) {
                    t_obj.img->pix_text.assign(static_cast<size_t>(tw) * static_cast<size_t>(th), 0u);
                }
                if (t_obj.img->hd_text.empty()) {
                    t_obj.img->hd_text.assign(static_cast<size_t>(tw * hd_scale_) * static_cast<size_t>(th * hd_scale_), 0u);
                }
            }
            dst.gfx = t_obj.img->argb.data();
            dst.pix_text = t_obj.img->pix_text.empty() ? nullptr : t_obj.img->pix_text.data();
            dst.hd_text = t_obj.img->hd_text.empty() ? nullptr : t_obj.img->hd_text.data();
            dst.w = tw;
            dst.h = th;
            dst.hd_dirty_rows = nullptr;
            dst.hd_any_dirty = nullptr;
        }
        g_interp.mark_offscreen_dirty(gfx.target_image);
    }

    int base_dx = dx + gfx.origin_x;
    int base_dy = dy + gfx.origin_y;
    blit_image_surface(*this, dst, img_ref, base_dx, base_dy, sx, sy, sw, sh, dw, dh, gfx.flip_mode);

    if (gfx.target_image == 0 && (g_interp.test_capture_override || (g_ui.high_fps_mode && sdl_renderer_ && !fast_forward_))) {
        g_interp.record_image(img_ref, base_dx, base_dy, sx, sy, sw, sh, dw, dh, gfx.flip_mode);
    }
}

void DojaRuntime::draw_text_internal(HeapObject& gfx, const std::string& text, int x, int y) {
    SurfaceTarget dst{framebuffer_, fb_pix_text_, fb_hd_text_.data(), 240, 240, hd_scale_,
                      fb_hd_dirty_rows_, &fb_hd_any_dirty_};
    if (gfx.target_image > 0) {
        HeapObject& t_obj = get(gfx.target_image);
        if (t_obj.img && !t_obj.img->argb.empty()) {
            int tw = t_obj.img->width;
            int th = t_obj.img->height;
            if (t_obj.img->pix_text.empty()) {
                t_obj.img->pix_text.assign(static_cast<size_t>(tw) * static_cast<size_t>(th), 0u);
            }
            if (t_obj.img->hd_text.empty()) {
                t_obj.img->hd_text.assign(static_cast<size_t>(tw * hd_scale_) * static_cast<size_t>(th * hd_scale_), 0u);
            }
            dst.gfx = t_obj.img->argb.data();
            dst.pix_text = t_obj.img->pix_text.data();
            dst.hd_text = t_obj.img->hd_text.data();
            dst.w = tw;
            dst.h = th;
            dst.hd_dirty_rows = nullptr;
            dst.hd_any_dirty = nullptr;
        }
        g_interp.mark_offscreen_dirty(gfx.target_image);
    }

    uint32_t color = static_cast<uint32_t>(gfx.aux_i32) | 0xFF000000u;
    int pen_x = x + gfx.origin_x;
    int baseline_y = y + gfx.origin_y;
    blit_text_surface(dst, text, pen_x, baseline_y, color, should_bake_1x_text_into_gfx());

    if (gfx.target_image == 0 && (g_interp.test_capture_override || (g_ui.high_fps_mode && sdl_renderer_ && !fast_forward_))) {
        g_interp.record_text(text, pen_x, baseline_y, color);
    }
}

void DojaRuntime::poll_events() {
    if (g_quit_signal.load(std::memory_order_relaxed)) {
        clean_exit_runtime(*this, sdl_window_ != nullptr, 0);
    }
    g_ui.poll_async_probe();
    g_ui.maybe_periodic_room_refresh();
    if (!pvp_self_test_ && !suppress_av_ && !pvp_match_active_ &&
        g_pvp.active() && !g_pvp.match_started()) {
        if (g_pvp.poll_udp()) {
            g_ui.show_toast(std::string(g_ui.tr("挑战者已连接! VS ", "挑戦者接続! VS ", "Challenger joined! ")) + g_ui.player_name + " vs " + g_pvp.opponent_name(), 150);
        }
    }
    if (!sdl_window_) return;

    auto trigger_return_to_launcher = [&]() {
        g_ui.save_config();
        save_sav_overlay();
        g_ui.prepare_for_launcher_return();
        shutdown();
        throw ReturnToLauncherException{};
    };

    auto sync_action_edge = [&](int act_idx) {
        ActionBinding& ab = g_ui.binds[act_idx];
        bool now_down = ab.key_down[0] || ab.key_down[1] || ab.pad_down || ab.axis_down || ab.touch_down;
        if (now_down == ab.effective_down) return;
        ab.effective_down = now_down;
        if (ab.doja_key >= 0) {
            if (now_down) {
                keypad_state_ |= (1 << ab.doja_key);
                if (!pvp_match_active_) {
                    push_buffered_key(ab.doja_key);
                    if (current_canvas_ref_ > 0) {
                        dispatch_process_event(current_canvas_ref_, 0, ab.doja_key);
                    }
                }
            } else {
                keypad_state_ &= ~(1 << ab.doja_key);
                if (current_canvas_ref_ > 0 && !pvp_match_active_) {
                    dispatch_process_event(current_canvas_ref_, 1, ab.doja_key);
                }
            }
        }
    };

    auto trigger_direct_doja_key = [&](int doja_key, bool pressed) {
        if (doja_key < 0) return;
        int32_t mask = (1 << doja_key);
        bool was_down = (keypad_state_ & mask) != 0;
        if (pressed == was_down) return;
        if (pressed) {
            keypad_state_ |= mask;
            if (!pvp_match_active_) {
                push_buffered_key(doja_key);
                if (current_canvas_ref_ > 0) {
                    dispatch_process_event(current_canvas_ref_, 0, doja_key);
                }
            }
        } else {
            keypad_state_ &= ~mask;
            if (current_canvas_ref_ > 0 && !pvp_match_active_) {
                dispatch_process_event(current_canvas_ref_, 1, doja_key);
            }
        }
    };

    auto open_pause_or_overlay = [&]() {
        keypad_state_ = 0;
        g_ui.clear_held_states();
        if (g_pvp.active()) {
            // Online PvP / Room Wait: open menu as a non-blocking background-running overlay!
            g_ui.open_overlay(false);
            return false; // Did NOT block
        }
        if (in_modal_) return true;
        in_modal_ = true;
        bool quit = g_ui.run_pause_config_modal(
            static_cast<SDL_Window*>(sdl_window_),
            static_cast<SDL_Renderer*>(sdl_renderer_),
            static_cast<SDL_Texture*>(sdl_texture_),
            static_cast<SDL_Texture*>(sdl_texture_hd_),
            framebuffer_,
            fb_pix_text_,
            fb_hd_text_.data(),
            hd_scale_,
            window_scale_
        );
        in_modal_ = false;
        if (quit) {
            clean_exit_runtime(*this, true, 0);
        }
        if (g_ui.return_to_launcher_req) {
            trigger_return_to_launcher();
        }
        return true; // Blocked inside modal
    };

    if (g_ui.overlay_open) {
        keypad_state_ = 0;
    }

    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_RENDER_DEVICE_RESET || ev.type == SDL_RENDER_TARGETS_RESET) {
            g_ui.uploaded_hd.clear();
            g_ui.uploaded_pix_valid = false;
            g_ui.uploaded_scene_sig = 0;
        }
        if (g_ui.overlay_open) {
            bool quit_req = false;
            g_ui.handle_overlay_event(
                ev,
                static_cast<SDL_Window*>(sdl_window_),
                static_cast<SDL_Renderer*>(sdl_renderer_),
                window_scale_,
                quit_req
            );
            keypad_state_ = 0;
            if (quit_req) {
                clean_exit_runtime(*this, true, 0);
            }
            if (g_ui.return_to_launcher_req) {
                trigger_return_to_launcher();
            }
            continue;
        }
        if (g_ui.touch.enabled() && sdl_renderer_) {
            SDL_Renderer* ren = static_cast<SDL_Renderer*>(sdl_renderer_);
            int out_w = 0, out_h = 0;
            SDL_GetRendererOutputSize(ren, &out_w, &out_h);
            g_ui.touch.update_layout(out_w, out_h, g_ui.show_softkey_bar ? 260 : 240);
            TouchActionDelta td;
            if (g_ui.touch.handle_event(ev, out_w, out_h, false, td)) {
                if (td.layout_saved) {
                    g_ui.save_config();
                    g_ui.show_toast(g_ui.tr("触控布局已保存", "タッチ配置を保存", "Touch layout saved"), 90);
                }
                if (td.has_game_tap) {
                    queue_game_touch_tap(td.game_tap_x, td.game_tap_y);
                }
                for (int i = 0; i < ACT_COUNT; ++i) {
                    if (g_ui.binds[i].doja_key >= 0) {
                        g_ui.binds[i].touch_down = ((td.doja_mask & (1u << g_ui.binds[i].doja_key)) != 0u);
                    } else if (i == ACT_TURBO) {
                        g_ui.binds[i].touch_down = td.turbo_down;
                    }
                    sync_action_edge(i);
                }
                if (td.menu_triggered) {
                    if (open_pause_or_overlay()) return;
                }
                continue;
            }
        }
        if (ev.type == SDL_QUIT ||
            ev.type == SDL_APP_TERMINATING ||
            (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) {
            clean_exit_runtime(*this, true, 0);
        } else if (ev.type == SDL_APP_WILLENTERBACKGROUND) {
            save_sav_overlay();
            g_ui.save_config();
            g_ui.fps_tracker.pause_break();
            if (g_audio.dev_id != 0) SDL_PauseAudioDevice(g_audio.dev_id, 1);
            g_ui.assist_hold_down = false;
        } else if (ev.type == SDL_APP_DIDENTERFOREGROUND) {
            g_ui.fps_tracker.pause_break();
            g_ui.uploaded_scene_sig = 0;
            if (g_audio.dev_id != 0) SDL_PauseAudioDevice(g_audio.dev_id, 0);
        } else if (ev.type == SDL_WINDOWEVENT &&
                   (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                    ev.window.event == SDL_WINDOWEVENT_MINIMIZED)) {
            g_ui.assist_hold_down = false;
        } else if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED) {
            g_ui.open_controllers();
        } else if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) {
            if (ev.key.repeat) continue;
            bool pressed = (ev.type == SDL_KEYDOWN);
            SDL_Keycode sym = ev.key.keysym.sym;

            if (sym == SDLK_F6) {
                if (g_ui.assist_cfg.hotkey_mode == 1) {
                    g_ui.assist_hold_down = pressed;
                } else if (pressed) {
                    g_ui.toggle_assist_master();
                }
                continue;
            }

            // Emulator hotkeys on key-down
            if (pressed) {
                if (sym == SDLK_F1 || sym == SDLK_ESCAPE || sym == SDLK_AC_BACK) {
                    if (open_pause_or_overlay()) return;
                    continue;
                }
                if (sym == SDLK_F2) {
                    g_ui.show_softkey_bar = !g_ui.show_softkey_bar;
                    g_ui.apply_softbar_geometry(
                        static_cast<SDL_Window*>(sdl_window_),
                        static_cast<SDL_Renderer*>(sdl_renderer_),
                        window_scale_
                    );
                    g_ui.save_config();
                    g_ui.show_toast(g_ui.show_softkey_bar
                        ? g_ui.tr("底部软键栏: 开启", "ソフトキー欄: ON", "Softkey Bar: ON")
                        : g_ui.tr("底部软键栏: 关闭", "ソフトキー欄: OFF", "Softkey Bar: OFF"));
                    continue;
                }
                if (sym == SDLK_F3) {
                    g_ui.toggle_fps_mode(1);
                    g_interp.reset();
                    continue;
                }
                if (sym == SDLK_F4) {
                    g_ui.toggle_language_mode();
                    continue;
                }
                if (sym == SDLK_F5) {
                    g_ui.toggle_font_mode();
                    continue;
                }
                if (sym == SDLK_F7) {
                    g_ui.toggle_assist_buster_quick();
                    continue;
                }
                if (sym == SDLK_F8) {
                    g_ui.cycle_assist_encounter_quick();
                    continue;
                }
                if (sym == SDLK_F10) {
                    g_ui.toggle_fps_overlay();
                    continue;
                }
                if (sym == SDLK_F11 || (sym == SDLK_RETURN && (ev.key.keysym.mod & KMOD_ALT))) {
                    g_ui.toggle_fullscreen(static_cast<SDL_Window*>(sdl_window_));
                    continue;
                }
                if (sym == SDLK_F12) {
                    g_ui.save_screenshot_bmp(framebuffer_, fb_pix_text_, fb_hd_text_.data(), hd_scale_);
                    continue;
                }
                if (sym == SDLK_F9 || (sym == SDLK_m && !g_ui.is_keycode_bound(SDLK_m))) {
                    bool muted_now = false;
                    int vol_now = 100;
                    {
                        std::lock_guard<std::mutex> lk(g_audio.mtx);
                        g_audio.muted = !g_audio.muted;
                        muted_now = g_audio.muted;
                        vol_now = g_audio.master_volume;
                    }
                    g_ui.save_config();
                    g_ui.show_toast(muted_now
                        ? std::string(g_ui.tr("静音: 开启", "ミュート: ON", "Muted: ON"))
                        : (std::string(g_ui.tr("主音量: ", "音量: ", "Volume: ")) + std::to_string(vol_now) + "%"));
                    continue;
                }
                if ((sym == SDLK_MINUS || sym == SDLK_EQUALS) && !g_ui.is_keycode_bound(sym)) {
                    int delta = (sym == SDLK_EQUALS) ? 5 : -5;
                    int vol_now = 100;
                    {
                        std::lock_guard<std::mutex> lk(g_audio.mtx);
                        g_audio.muted = false;
                        g_audio.master_volume = std::clamp(g_audio.master_volume + delta, 0, 100);
                        vol_now = g_audio.master_volume;
                    }
                    g_ui.save_config();
                    g_ui.show_toast(std::string(g_ui.tr("主音量: ", "音量: ", "Volume: ")) + std::to_string(vol_now) + "%");
                    continue;
                }
            }

            // Check customizable action bindings
            bool matched_bind = false;
            for (int i = 0; i < ACT_COUNT; ++i) {
                for (int s = 0; s < 2; ++s) {
                    if (g_ui.binds[i].keys[s] != SDLK_UNKNOWN && g_ui.binds[i].keys[s] == sym) {
                        g_ui.binds[i].key_down[s] = pressed;
                        sync_action_edge(i);
                        matched_bind = true;
                    }
                }
            }
            if (matched_bind) continue;

            // Built-in convenience fallbacks when unbound: 0..9 digits + Enter/Space for Confirm
            int fallback_doja = -1;
            if (sym >= SDLK_0 && sym <= SDLK_9) {
                fallback_doja = sym - SDLK_0;
            } else if (sym >= SDLK_KP_1 && sym <= SDLK_KP_9) {
                fallback_doja = 1 + (sym - SDLK_KP_1);
            } else if (sym == SDLK_KP_0) {
                fallback_doja = 0;
            } else if (sym == SDLK_RETURN || sym == SDLK_SPACE) {
                fallback_doja = 0x14; // KEY_SELECT
            } else if (sym == SDLK_BACKSPACE) {
                fallback_doja = 0x16; // KEY_SOFT2
            }
            if (fallback_doja >= 0) {
                trigger_direct_doja_key(fallback_doja, pressed);
            }
        } else if (ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_CONTROLLERBUTTONUP) {
            bool pressed = (ev.type == SDL_CONTROLLERBUTTONDOWN);
            if (pressed && g_ui.touch.enabled() && !g_ui.touch.buttons_hidden()) {
                g_ui.touch.set_buttons_hidden(true);
            }
            int btn = ev.cbutton.button;
            if (pressed && btn == SDL_CONTROLLER_BUTTON_START && !in_modal_) {
                if (open_pause_or_overlay()) return;
                continue;
            }
            for (int i = 0; i < ACT_COUNT; ++i) {
                if (g_ui.binds[i].pad_btn == btn) {
                    g_ui.binds[i].pad_down = pressed;
                    sync_action_edge(i);
                }
            }
        } else if (ev.type == SDL_CONTROLLERAXISMOTION) {
            constexpr int DEADZONE = 10000;
            if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) {
                g_ui.binds[ACT_LEFT].axis_down  = (ev.caxis.value < -DEADZONE);
                g_ui.binds[ACT_RIGHT].axis_down = (ev.caxis.value >  DEADZONE);
                sync_action_edge(ACT_LEFT);
                sync_action_edge(ACT_RIGHT);
            } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                g_ui.binds[ACT_UP].axis_down   = (ev.caxis.value < -DEADZONE);
                g_ui.binds[ACT_DOWN].axis_down = (ev.caxis.value >  DEADZONE);
                sync_action_edge(ACT_UP);
                sync_action_edge(ACT_DOWN);
            } else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ||
                       ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                int trig_btn = (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) ? PAD_BTN_LT : PAD_BTN_RT;
                bool trig_down = (ev.caxis.value > DEADZONE);
                for (int i = 0; i < ACT_COUNT; ++i) {
                    if (g_ui.binds[i].pad_btn == trig_btn) {
                        g_ui.binds[i].pad_down = trig_down;
                        sync_action_edge(i);
                    }
                }
            }
        }
    }
}

void DojaRuntime::present_screen() {
    ctm_spin_count_ = 0;
    ctm_last_poll_ns_ = 0;
    ++frame_count_;
    if (pending_tap_ttl_ > 0) --pending_tap_ttl_;
    // Support deterministic synthetic UI hotkeys in --inject-key
    // (100=F1, 101=Enter, 102=Down, 103=Left, 104=Right, 105=Up)
    for (const auto& kv : injected_keys_) {
        if (kv.start_frame == frame_count_ && kv.doja_key >= 100) {
            SDL_Keycode sym = SDLK_DOWN;
            switch (kv.doja_key) {
                case 100: sym = SDLK_F1; break;
                case 101: sym = SDLK_RETURN; break;
                case 102: sym = SDLK_DOWN; break;
                case 103: sym = SDLK_LEFT; break;
                case 104: sym = SDLK_RIGHT; break;
                case 105: sym = SDLK_UP; break;
                case 106: sym = SDLK_F5; break;
                default: break;
            }
            if (sdl_window_) {
                SDL_Event kev{};
                kev.type = SDL_KEYDOWN;
                kev.key.state = SDL_PRESSED;
                kev.key.repeat = 0;
                kev.key.keysym.sym = sym;
                SDL_PushEvent(&kev);
            } else {
                // Headless mode fallback for automated UI overlay testing
                if (sym == SDLK_F1) {
                    if (g_ui.overlay_open) g_ui.close_overlay();
                    else { keypad_state_ = 0; g_ui.open_overlay(false); }
                } else if (g_ui.overlay_open) {
                    SDL_Event kev{};
                    kev.type = SDL_KEYDOWN;
                    kev.key.state = SDL_PRESSED;
                    kev.key.keysym.sym = sym;
                    bool quit_req = false;
                    g_ui.handle_overlay_event(kev, nullptr, nullptr, window_scale_, quit_req);
                    if (quit_req) clean_exit_runtime(*this, false, 0);
                }
            }
        }
    }
    if (!pvp_match_active_) {
        for (const auto& kv : injected_keys_) {
            if (kv.doja_key < 0 || kv.doja_key >= 31 || g_ui.overlay_open) continue;
            if (kv.start_frame == frame_count_) {
                keypad_state_ |= (1 << kv.doja_key);
                push_buffered_key(kv.doja_key);
                if (current_canvas_ref_ > 0) {
                    dispatch_process_event(current_canvas_ref_, 0, kv.doja_key);
                }
            } else if (kv.end_frame + 1 == frame_count_) {
                keypad_state_ &= ~(1 << kv.doja_key);
                if (current_canvas_ref_ > 0) {
                    dispatch_process_event(current_canvas_ref_, 1, kv.doja_key);
                }
            }
        }
        poll_events();
        if (g_pvp.active()) {
            if (g_pvp.poll_udp()) {
                g_ui.show_toast(std::string(g_ui.tr("挑战者已连接! VS ", "挑戦者接続! VS ", "Challenger joined! ")) + g_ui.player_name + " vs " + g_pvp.opponent_name(), 150);
            }
            if (!g_pvp.match_started() && (frame_count_ % 120) == 0) {
                g_pvp.send_ping();
            }
        }
    } else {
        poll_events();
    }
    if (sdl_renderer_ && (sdl_texture_ || sdl_texture_hd_)) {
        SDL_Renderer* ren = static_cast<SDL_Renderer*>(sdl_renderer_);
        SDL_Texture* tex_pix = static_cast<SDL_Texture*>(sdl_texture_);
        SDL_Texture* tex_hd = static_cast<SDL_Texture*>(sdl_texture_hd_);
        SDL_Window* win = static_cast<SDL_Window*>(sdl_window_);
        bool win_minimized = win && ((SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) != 0);
        bool interp_active = !win_minimized && g_ui.high_fps_mode && !fast_forward_ &&
                             (!g_ui.is_turbo_held() || g_pvp.active());
        if (!g_ui.overlay_open) {
            g_ui.fps_tracker.on_logic_tick(FpsOverlayTracker::Clock::now());
        }
        g_interp.on_screen_unlock(framebuffer_, fb_pix_text_, fb_hd_text_.data(),
                                  fb_hd_dirty_rows_, fb_hd_any_dirty_, hd_scale_, interp_active);

        if (!(win_minimized && g_pvp.active())) {
            const uint32_t* present_fb = framebuffer_;
            const uint32_t* present_pix_text = fb_pix_text_;
            const uint32_t* present_hd_text = fb_hd_text_.data();
            const uint8_t* present_hd_dirty_rows = fb_hd_dirty_rows_;
            bool present_hd_any_dirty = fb_hd_any_dirty_;
            const float present_alpha = g_interp.subtick_active
                ? (static_cast<float>(g_interp.subtick_phase + 1) * 0.25f)
                : 0.25f;
            if (interp_active && g_interp.can_interpolate && g_interp.any_motion && present_alpha < 0.999f) {
                g_interp.rasterize_subframe(*this, present_alpha);
                present_fb = g_interp.interp_fb;
                present_pix_text = g_interp.interp_pix_text;
                present_hd_text = g_interp.interp_hd_text.data();
                present_hd_dirty_rows = g_interp.interp_hd_dirty_rows;
                present_hd_any_dirty = g_interp.interp_hd_any_dirty;
            }
            const bool hide_assist = pvp_match_active_ || pvp_self_test_;
            g_ui.compose_display_buffer(present_fb, present_pix_text, present_hd_text, hd_scale_, keypad_state_, true,
                                        hide_assist, present_hd_dirty_rows, present_hd_any_dirty);
            uint64_t scene_sig = (!g_interp.any_motion) ? g_ui.compute_repeat_scene_sig(keypad_state_, hide_assist) : 0ULL;
            g_ui.present_sdl_frame(ren, tex_pix, tex_hd, false, false, scene_sig);
        } else if (g_ui.toast_frames > 0) {
            --g_ui.toast_frames;
        }
        // Stamp unlock timestamp AFTER VSync present completes so CpCanvas.sePlay() -> Thread.yield()
        // (called immediately after Graphics.unlock() during Buster Charging SE loops) sees ~0ms elapsed
        // and never triggers an extra blocking SDL_RenderPresent!
        g_interp.tick_unlock_tp = std::chrono::steady_clock::now();
    } else {
        g_interp.reset();
        if (g_ui.toast_frames > 0) --g_ui.toast_frames;
        if (!fast_forward_) {
            static thread_local auto s_last_headless_tp = std::chrono::steady_clock::now();
            auto now_tp = std::chrono::steady_clock::now();
            auto dt_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now_tp - s_last_headless_tp).count();
            if (dt_ms < 15) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15 - dt_ms));
            }
            s_last_headless_tp = std::chrono::steady_clock::now();
        }
    }
    if (max_frames_ > 0 && frame_count_ >= max_frames_) {
        if (!dump_ppm_path_.empty()) {
            g_ui.compose_display_buffer(framebuffer_, fb_pix_text_, fb_hd_text_.data(), hd_scale_, keypad_state_, false,
                                        pvp_match_active_ || pvp_self_test_, fb_hd_dirty_rows_, fb_hd_any_dirty_);
            int dump_h = g_ui.show_softkey_bar ? 260 : 240;
            std::ofstream ppm(dump_ppm_path_, std::ios::binary | std::ios::trunc);
            if (ppm) {
                if (g_ui.hd_font_mode && !g_ui.display_buf_hd.empty()) {
                    int s = std::clamp(hd_scale_, 2, 4);
                    int out_w = 240 * s;
                    int out_h = dump_h * s;
                    ppm << "P6\n" << out_w << " " << out_h << "\n255\n";
                    for (int i = 0; i < out_w * out_h; ++i) {
                        uint32_t c = g_ui.display_buf_hd[static_cast<size_t>(i)];
                        uint8_t rgb[3] = {
                            static_cast<uint8_t>((c >> 16) & 0xFF),
                            static_cast<uint8_t>((c >> 8) & 0xFF),
                            static_cast<uint8_t>(c & 0xFF)
                        };
                        ppm.write(reinterpret_cast<const char*>(rgb), 3);
                    }
                } else {
                    int s = std::max(1, window_scale_);
                    int out_w = 240 * s;
                    int out_h = dump_h * s;
                    ppm << "P6\n" << out_w << " " << out_h << "\n255\n";
                    for (int y = 0; y < dump_h; ++y) {
                        for (int sy = 0; sy < s; ++sy) {
                            for (int x = 0; x < 240; ++x) {
                                uint32_t c = g_ui.display_buf[y * 240 + x];
                                uint8_t rgb[3] = {
                                    static_cast<uint8_t>((c >> 16) & 0xFF),
                                    static_cast<uint8_t>((c >> 8) & 0xFF),
                                    static_cast<uint8_t>(c & 0xFF)
                                };
                                for (int sx = 0; sx < s; ++sx) {
                                    ppm.write(reinterpret_cast<const char*>(rgb), 3);
                                }
                            }
                        }
                    }
                }
            }
        }
        clean_exit_runtime(*this, false, 0);
    }
}

uint64_t DojaRuntime::sdl_present_count() const {
    return g_ui.total_presents;
}

bool DojaRuntime::pump_wait_frame(bool allow_compose_framebuffer) {
    if (fast_forward_ || g_pvp.active() || !g_ui.high_fps_mode || g_ui.overlay_open || g_ui.is_turbo_held()) {
        return false;
    }
    if (!sdl_renderer_ || (!sdl_texture_ && !sdl_texture_hd_)) {
        return false;
    }
    SDL_Window* win = static_cast<SDL_Window*>(sdl_window_);
    if (win && ((SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) != 0)) {
        return false;
    }
    SDL_Renderer* ren = static_cast<SDL_Renderer*>(sdl_renderer_);
    SDL_Texture* tex_pix = static_cast<SDL_Texture*>(sdl_texture_);
    SDL_Texture* tex_hd = static_cast<SDL_Texture*>(sdl_texture_hd_);
    if (!g_ui.has_uploaded_texture(tex_hd)) {
        return false;
    }
    if (allow_compose_framebuffer) {
        const bool hide_assist = pvp_match_active_ || pvp_self_test_;
        uint64_t scene_sig = g_ui.compute_repeat_scene_sig(keypad_state_, hide_assist);
        if (g_ui.can_reuse_uploaded_texture(scene_sig, tex_hd)) {
            g_ui.present_sdl_frame(ren, tex_pix, tex_hd, true, true, scene_sig);
            return true;
        }
        // Composing the final framebuffer supersedes any pending motion subframes
        // so a later Thread.yield() can never step a moving sprite backward.
        g_interp.can_interpolate = false;
        g_interp.any_motion = false;
        g_interp.subframes_presented = 4;
        g_ui.compose_display_buffer(framebuffer_, fb_pix_text_, fb_hd_text_.data(), hd_scale_, keypad_state_, false,
                                    hide_assist, fb_hd_dirty_rows_, fb_hd_any_dirty_);
        g_ui.present_sdl_frame(ren, tex_pix, tex_hd, true, false, scene_sig);
        return true;
    }
    g_ui.present_sdl_frame(ren, tex_pix, tex_hd, true, true, g_ui.uploaded_scene_sig);
    return true;
}

void DojaRuntime::throttle_java_clock_spin() {
    if (fast_forward_ || g_pvp.active() || g_ui.is_turbo_held()) {
        ctm_spin_count_ = 0;
        ctm_last_poll_ns_ = 0;
        return;
    }
    auto now_tp = std::chrono::steady_clock::now();
    int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now_tp.time_since_epoch()).count();
    if (ctm_last_poll_ns_ == 0 || (now_ns - ctm_last_poll_ns_) > 2'000'000LL) {
        ctm_spin_count_ = 1;
    } else if (ctm_spin_count_ < 16) {
        ++ctm_spin_count_;
    }
    if (ctm_spin_count_ >= 16) {
        // Confirmed tight System.currentTimeMillis() spin-wait loop (e.g. CpCanvas.Wait
        // or BattleMain's 1800ms post-battle fanfare wait): keep 60 FPS presentation
        // alive and yield 1ms so handheld CPUs don't peg at 100%.
        double since_present_ms = std::chrono::duration<double, std::milli>(now_tp - g_ui.last_present_tp).count();
        if (since_present_ms >= 15.0) {
            if (!pump_wait_frame(!graphics_locked_)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        now_tp = std::chrono::steady_clock::now();
        now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now_tp.time_since_epoch()).count();
    }
    ctm_last_poll_ns_ = now_ns;
}

int64_t DojaRuntime::current_time_millis() {
    poll_events();
    if (fast_forward_) {
        fake_time_ms_ += 20;
        return fake_time_ms_;
    }
    if (g_ui.is_turbo_held() && !g_pvp.active()) {
        g_ui.turbo_bonus_ms += 12;
    }
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    int64_t wall_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    return wall_ms - g_ui.paused_duration_ms + g_ui.turbo_bonus_ms;
}

void DojaRuntime::sleep_ms(int64_t ms) {
    ctm_spin_count_ = 0;
    ctm_last_poll_ns_ = 0;
    poll_events();
    if (fast_forward_) return;
    if (g_ui.is_turbo_held() && !g_pvp.active()) {
        g_ui.turbo_bonus_ms += std::max<int64_t>(0, ms - 12);
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min<int64_t>(ms, 12)));
        return;
    }
    if (ms <= 0) return;

    SDL_Window* win = static_cast<SDL_Window*>(sdl_window_);
    bool win_minimized = win && ((SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) != 0);
    SDL_Texture* tex_hd = static_cast<SDL_Texture*>(sdl_texture_hd_);
    if (!g_pvp.active() && g_ui.high_fps_mode && !win_minimized &&
        sdl_renderer_ && (sdl_texture_ || sdl_texture_hd_) &&
        g_ui.has_uploaded_texture(tex_hd) && ms >= 16) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (true) {
            int64_t paused_before = g_ui.paused_duration_ms;
            poll_events();
            if (g_ui.paused_duration_ms > paused_before) {
                deadline += std::chrono::milliseconds(g_ui.paused_duration_ms - paused_before);
            }
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;
            if (g_ui.is_turbo_held()) {
                auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                g_ui.turbo_bonus_ms += std::max<int64_t>(0, rem);
                break;
            }
            double rem_ms = std::chrono::duration<double, std::milli>(deadline - now).count();
            if (rem_ms < 14.0) {
                int64_t rem_i = std::max<int64_t>(1, static_cast<int64_t>(std::ceil(rem_ms)));
                std::this_thread::sleep_for(std::chrono::milliseconds(rem_i));
                break;
            }
            double since_present_ms = std::chrono::duration<double, std::milli>(now - g_ui.last_present_tp).count();
            if (since_present_ms >= 15.0) {
                if (!pump_wait_frame(!graphics_locked_)) {
                    int64_t rem_i = std::max<int64_t>(1, static_cast<int64_t>(std::ceil(rem_ms)));
                    std::this_thread::sleep_for(std::chrono::milliseconds(rem_i));
                    break;
                }
                now = std::chrono::steady_clock::now();
                if (now >= deadline) break;
                rem_ms = std::chrono::duration<double, std::milli>(deadline - now).count();
                since_present_ms = std::chrono::duration<double, std::milli>(now - g_ui.last_present_tp).count();
            }
            int64_t sleep_slice = static_cast<int64_t>(std::ceil(std::clamp(15.0 - since_present_ms, 1.0, 2.0)));
            int64_t rem_i = std::max<int64_t>(1, static_cast<int64_t>(std::floor(rem_ms)));
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<int64_t>(sleep_slice, rem_i)));
        }
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

void DojaRuntime::yield_spin_wait() {
    ctm_spin_count_ = 0;
    ctm_last_poll_ns_ = 0;
    auto start_tp = std::chrono::steady_clock::now();
    if (!sdl_window_) {
        // Headless / automated test mode: advance synthetic frame counter so
        // --inject-key and --max-frames work inside blocking key-wait loops.
        present_screen();
        return;
    }
    poll_events();
    // Keep the SDL window responsive and repaint overlays/exposes while spinning,
    // without disturbing Graphics.lock()/unlock() interpolation state.
    if (sdl_renderer_ && (sdl_texture_ || sdl_texture_hd_)) {
        SDL_Window* win = static_cast<SDL_Window*>(sdl_window_);
        bool win_minimized = win && ((SDL_GetWindowFlags(win) & SDL_WINDOW_MINIMIZED) != 0);
        if (!(win_minimized && g_pvp.active())) {
            g_ui.compose_display_buffer(
                framebuffer_, fb_pix_text_, fb_hd_text_.data(), hd_scale_, keypad_state_, false,
                pvp_match_active_ || pvp_self_test_, fb_hd_dirty_rows_, fb_hd_any_dirty_);
            g_ui.present_sdl_frame(
                static_cast<SDL_Renderer*>(sdl_renderer_),
                static_cast<SDL_Texture*>(sdl_texture_),
                static_cast<SDL_Texture*>(sdl_texture_hd_));
        }
    }
    if (!fast_forward_) {
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start_tp).count();
        if (elapsed_ms < 16) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16 - elapsed_ms));
        }
    }
}

Slot DojaRuntime::invoke_external(const char* cls, const char* name, const char* desc, Slot* args, int num_args) {
    std::string c(cls);
    std::string m(name);
    std::string d(desc);

    // ------------------------------------------------------------------------
    // 1. java.lang.System / Thread / Object / Boolean
    // ------------------------------------------------------------------------
    if (c == "java/lang/System") {
        if (m == "currentTimeMillis") {
            throttle_java_clock_spin();
            return Slot(current_time_millis());
        }
        if (m == "gc") return Slot(0);
    }
    if (c == "java/lang/Thread") {
        if (m == "sleep") {
            sleep_ms(args[0].j);
            return Slot(0);
        }
        if (m == "yield") {
            ctm_spin_count_ = 0;
            ctm_last_poll_ns_ = 0;
            poll_events();
            if (fast_forward_) {
                return Slot(0);
            }
            if (g_ui.is_turbo_held() && !g_pvp.active()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                return Slot(0);
            }
            // During CpCanvas's ~62.0 ms wait between 16 Hz logic ticks, present smooth
            // 60 FPS interpolated sub-frames when 60 FPS mode is active.
            // In online PvP, stop sub-frame VSync presents after sub-frame 2 (< 35ms after unlock VSync)
            // so a 60 Hz VSync boundary never overshoots CpCanvas.exe()'s 62ms tick clock (66.7ms vs 62.0ms).
            SDL_Window* ywin = static_cast<SDL_Window*>(sdl_window_);
            bool y_minimized = ywin && ((SDL_GetWindowFlags(ywin) & SDL_WINDOW_MINIMIZED) != 0);
            int max_sf = g_pvp.active() ? 3 : 4;
            if (!graphics_locked_ && !y_minimized && g_ui.high_fps_mode && sdl_renderer_ && (sdl_texture_ || sdl_texture_hd_) &&
                g_interp.subframes_presented < max_sf) {
                auto now_tp = std::chrono::steady_clock::now();
                double elapsed_ms = std::chrono::duration<double, std::milli>(now_tp - g_interp.tick_unlock_tp).count();
                double tick_elapsed_ms = std::chrono::duration<double, std::milli>(now_tp - g_interp.tick_start_tp).count();
                static constexpr double kSubTargetsMs[4] = {0.0, 14.0, 28.5, 43.0};
                int next_sf = g_interp.subframes_presented; // 1 -> 2 (-> 3 in offline mode)
                double max_allowed_ms = g_pvp.active() ? 35.0 : 52.0;
                // In offline mode, only guard against overshooting the 62ms logic deadline when the
                // tick itself already stalled past ~58.5ms; normal 60Hz presents (with ~3ms left to
                // the next VSync after the 43ms target) still land cleanly before 62ms.
                double max_tick_elapsed_ms = g_pvp.active() ? 52.0 : 58.5;
                if (elapsed_ms >= kSubTargetsMs[next_sf] && elapsed_ms < max_allowed_ms &&
                    (g_pvp.active() || tick_elapsed_ms < max_tick_elapsed_ms)) {
                    g_interp.subframes_presented = next_sf + 1;
                    const bool hide_assist = pvp_match_active_ || pvp_self_test_;
                    SDL_Texture* tex_hd = static_cast<SDL_Texture*>(sdl_texture_hd_);
                    if (!g_interp.any_motion) {
                        uint64_t scene_sig = g_ui.compute_repeat_scene_sig(keypad_state_, hide_assist);
                        if (g_ui.can_reuse_uploaded_texture(scene_sig, tex_hd)) {
                            g_ui.present_sdl_frame(
                                static_cast<SDL_Renderer*>(sdl_renderer_),
                                static_cast<SDL_Texture*>(sdl_texture_),
                                tex_hd,
                                true,
                                true,
                                scene_sig
                            );
                            return Slot(0);
                        }
                    }
                    const uint32_t* sub_fb = framebuffer_;
                    const uint32_t* sub_pix_text = fb_pix_text_;
                    const uint32_t* sub_hd_text = fb_hd_text_.data();
                    const uint8_t* sub_hd_dirty_rows = fb_hd_dirty_rows_;
                    bool sub_hd_any_dirty = fb_hd_any_dirty_;
                    if (g_interp.can_interpolate && g_interp.any_motion && next_sf < (max_sf - 1)) {
                        float alpha = std::clamp(static_cast<float>((elapsed_ms + 15.5) / 62.0), 0.25f, 1.0f);
                        g_interp.rasterize_subframe(*this, alpha);
                        sub_fb = g_interp.interp_fb;
                        sub_pix_text = g_interp.interp_pix_text;
                        sub_hd_text = g_interp.interp_hd_text.data();
                        sub_hd_dirty_rows = g_interp.interp_hd_dirty_rows;
                        sub_hd_any_dirty = g_interp.interp_hd_any_dirty;
                    }
                    g_ui.compose_display_buffer(sub_fb, sub_pix_text, sub_hd_text, hd_scale_, keypad_state_, false,
                                                hide_assist, sub_hd_dirty_rows, sub_hd_any_dirty);
                    uint64_t scene_sig = (!g_interp.any_motion) ? g_ui.compute_repeat_scene_sig(keypad_state_, hide_assist) : 0ULL;
                    g_ui.present_sdl_frame(
                        static_cast<SDL_Renderer*>(sdl_renderer_),
                        static_cast<SDL_Texture*>(sdl_texture_),
                        tex_hd,
                        !g_interp.any_motion,
                        false,
                        scene_sig
                    );
                    return Slot(0);
                }
            }
            if (gba_pacer_active_ && gba_pacer_next_ns_ > 0) {
                auto now_tp = std::chrono::steady_clock::now();
                int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now_tp.time_since_epoch()).count();
                int64_t rem_ns = gba_pacer_next_ns_ - now_ns;
                if (rem_ns > 2'000'000LL) {
                    // Sleep slightly short of deadline so OS wake jitter never overshoots 16.667 ms
                    int64_t sleep_us = std::min<int64_t>((rem_ns - 1'200'000LL) / 1000LL, 4000LL);
                    if (sleep_us > 0) {
                        std::this_thread::sleep_for(std::chrono::microseconds(sleep_us));
                    }
                } else if (rem_ns > 200'000LL) {
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                } else {
                    std::this_thread::yield();
                }
                return Slot(0);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return Slot(0);
        }
    }
    if (c == "java/lang/Object" && m == "<init>") {
        return Slot(0);
    }
    if (c == "java/lang/Boolean") {
        if (m == "<init>") {
            get(args[0].r).aux_i32 = args[1].i;
            return Slot(0);
        }
        if (m == "toString") {
            return Slot(alloc_raw_string(get(args[0].r).aux_i32 ? "true" : "false"));
        }
    }
    if (c == "java/io/PrintStream" && m == "println") {
        if (args[1].r > 0) {
            std::cout << "[GameLog] " << get(args[1].r).str << "\n";
        }
        return Slot(0);
    }

    // ------------------------------------------------------------------------
    // 2. java.lang.String & java.lang.StringBuffer
    // ------------------------------------------------------------------------
    if (c == "java/lang/String") {
        auto decode_str_bytes = [&](const uint8_t* ptr, size_t len) -> std::string {
            if (g_loc.has_loaded_pack()) {
                return g_loc.decode_bytes_to_utf8(ptr, len, cp932_to_utf8);
            }
            return cp932_to_utf8(ptr, len);
        };
        if (m == "<init>") {
            HeapObject& s_obj = get(args[0].r);
            s_obj.kind = ObjKind::String;
            HeapObject& b_arr = get(args[1].r);
            if (d == "([B)V") {
                s_obj.str = decode_str_bytes(b_arr.bytes.data(), b_arr.bytes.size());
            } else if (d == "([BII)V") {
                int off = std::max(0, args[2].i);
                int len = std::max(0, args[3].i);
                if (static_cast<size_t>(off + len) <= b_arr.bytes.size()) {
                    s_obj.str = decode_str_bytes(b_arr.bytes.data() + off, static_cast<size_t>(len));
                }
            }
            return Slot(0);
        }
        const std::string& s = get(args[0].r).str;
        if (m == "length") {
            return Slot(static_cast<int32_t>(utf8_to_codepoints(s).size()));
        }
        if (m == "charAt") {
            auto cps = utf8_to_codepoints(s);
            int idx = args[1].i;
            if (idx < 0 || static_cast<size_t>(idx) >= cps.size()) throw JavaException(1);
            return Slot(static_cast<int32_t>(cps[idx]));
        }
        if (m == "substring") {
            auto cps = utf8_to_codepoints(s);
            int b = std::max(0, args[1].i);
            int e = std::min(static_cast<int>(cps.size()), args[2].i);
            return Slot(alloc_raw_string(codepoints_to_utf8(cps, b, e)));
        }
        if (m == "getBytes") {
            auto bytes = g_loc.is_enabled() ? g_loc.encode_text_to_bytes(s) : utf8_to_cp932(s);
            Ref barr = alloc_byte_array(static_cast<int32_t>(bytes.size()));
            get(barr).bytes = std::move(bytes);
            return Slot(barr);
        }
        if (m == "equals") {
            if (args[1].r <= 0) return Slot(0);
            return Slot(s == get(args[1].r).str ? 1 : 0);
        }
        if (m == "compareTo") {
            if (args[1].r <= 0) throw JavaException(1);
            int cmp = s.compare(get(args[1].r).str);
            return Slot(cmp < 0 ? -1 : (cmp > 0 ? 1 : 0));
        }
        if (m == "indexOf") {
            auto cps = utf8_to_codepoints(s);
            uint32_t ch = static_cast<uint32_t>(args[1].i);
            size_t start = (d == "(II)I") ? static_cast<size_t>(std::max(0, args[2].i)) : 0;
            for (size_t i = start; i < cps.size(); ++i) {
                if (cps[i] == ch) return Slot(static_cast<int32_t>(i));
            }
            return Slot(-1);
        }
    }

    if (c == "java/lang/StringBuffer") {
        HeapObject& sb = get(args[0].r);
        if (m == "<init>") {
            sb.kind = ObjKind::StringBuffer;
            sb.str.clear();
            return Slot(0);
        }
        if (m == "append") {
            if (d == "(Ljava/lang/String;)Ljava/lang/StringBuffer;") {
                sb.str += (args[1].r > 0) ? get(args[1].r).str : "null";
            } else if (d == "(I)Ljava/lang/StringBuffer;") {
                sb.str += std::to_string(args[1].i);
            } else if (d == "(C)Ljava/lang/StringBuffer;") {
                uint32_t cp = static_cast<uint32_t>(args[1].i);
                sb.str += codepoints_to_utf8({cp}, 0, 1);
            } else {
                sb.str += (args[1].r > 0) ? get(args[1].r).str : "null";
            }
            return Slot(args[0].r);
        }
        if (m == "toString") {
            return Slot(alloc_raw_string(sb.str));
        }
    }

    // ------------------------------------------------------------------------
    // 3. java.util.Random / Date / Calendar
    // ------------------------------------------------------------------------
    if (c == "java/util/Random") {
        HeapObject& rnd = get(args[0].r);
        if (m == "<init>") {
            rnd.kind = ObjKind::Random;
            rnd.rng_seed = (static_cast<uint64_t>(current_time_millis()) ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1);
            return Slot(0);
        }
        if (m == "nextInt") {
            rnd.rng_seed = (rnd.rng_seed * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1);
            return Slot(static_cast<int32_t>(rnd.rng_seed >> 16));
        }
    }
    if (c == "java/util/Date" && m == "<init>") {
        return Slot(0);
    }
    if (c == "java/util/Calendar") {
        if (m == "getInstance") {
            Ref r = alloc_object(0, 4, 0);
            get(r).kind = ObjKind::Calendar;
            return Slot(r);
        }
        if (m == "setTime") return Slot(0);
        if (m == "get") {
            std::time_t t = std::time(nullptr);
            std::tm* lt = std::localtime(&t);
            int field = args[1].i;
            if (field == 1) return Slot(lt->tm_year + 1900);
            if (field == 2) return Slot(lt->tm_mon);
            if (field == 5) return Slot(lt->tm_mday);
            if (field == 11) return Slot(lt->tm_hour);
            if (field == 12) return Slot(lt->tm_min);
            return Slot(0);
        }
    }

    // ------------------------------------------------------------------------
    // 4. javax.microedition.io.Connector & java.io.* Streams & JarInflater
    // ------------------------------------------------------------------------
    if (c == "javax/microedition/io/Connector") {
        std::string url = (args[0].r > 0) ? get(args[0].r).str : "";
        if (m == "openInputStream" || m == "openDataInputStream") {
            HeapObject st_obj{};
            st_obj.kind = ObjKind::InputStream;
            st_obj.stream = std::make_shared<StreamData>();
            if (url.rfind("scratchpad:///0", 0) == 0) {
                size_t pos_val = 0;
                size_t len_val = sp_data_.size() - sp_header_offset_;
                auto p_idx = url.find("pos=");
                if (p_idx != std::string::npos) pos_val = std::stoul(url.substr(p_idx + 4));
                auto l_idx = url.find("length=");
                if (l_idx != std::string::npos) len_val = std::stoul(url.substr(l_idx + 7));
                if (oneshot_autosave_read_ && pos_val == sp_save_offset_ &&
                    has_autosave_ && autosave_payload_.size() == sp_save_payload_size_) {
                    oneshot_autosave_read_ = false;
                    size_t avail = std::min(len_val, autosave_payload_.size());
                    st_obj.stream->buffer.assign(autosave_payload_.begin(), autosave_payload_.begin() + avail);
                } else {
                    size_t real_off = sp_header_offset_ + pos_val;
                    if (real_off < sp_data_.size()) {
                        size_t avail = std::min(len_val, sp_data_.size() - real_off);
                        st_obj.stream->buffer.assign(sp_data_.begin() + real_off, sp_data_.begin() + real_off + avail);
                    }
                }
            } else if (url.rfind("resource:///", 0) == 0) {
                st_obj.stream->buffer = read_jar_Bytes(url.substr(12));
            }
            if (g_loc.is_enabled() && st_obj.stream->buffer.size() >= 4 &&
                std::memcmp(st_obj.stream->buffer.data(), "PK\x03\x04", 4) != 0) {
                if (const auto* ov = g_loc.resolve_stream_overlay(
                        st_obj.stream->buffer.data(), st_obj.stream->buffer.size())) {
                    st_obj.stream->buffer = *ov;
                }
            }
            Ref r = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(st_obj));
            return Slot(r);
        }
        if (m == "openOutputStream" || m == "openDataOutputStream") {
            HeapObject st_obj{};
            st_obj.kind = ObjKind::OutputStream;
            st_obj.stream = std::make_shared<StreamData>();
            if (url.rfind("scratchpad:///0", 0) == 0) {
                auto p_idx = url.find("pos=");
                if (p_idx != std::string::npos) st_obj.stream->sp_write_offset = std::stoi(url.substr(p_idx + 4));
                auto l_idx = url.find("length=");
                if (l_idx != std::string::npos) st_obj.stream->sp_write_length = std::stoi(url.substr(l_idx + 7));
            }
            Ref r = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(st_obj));
            return Slot(r);
        }
        if (m == "open") {
            HeapObject hc{};
            hc.kind = ObjKind::HttpConnection;
            hc.str = url;
            Ref r = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(hc));

            HttpConnState st{};
            st.url = url;
            st.method = "GET";
            g_http_conns[r] = std::move(st);
            return Slot(r);
        }
    }

    if (c == "com/nttdocomo/util/JarInflater") {
        HeapObject& ji = get(args[0].r);
        if (m == "<init>") {
            ji.kind = ObjKind::JarInflater;
            ji.inflater = std::make_shared<JarInflaterData>();
            HeapObject& in_st = get(args[1].r);
            if (in_st.stream) {
                ji.inflater->zip_bytes.assign(
                    in_st.stream->buffer.begin() + in_st.stream->pos,
                    in_st.stream->buffer.end()
                );
                in_st.stream->pos = in_st.stream->buffer.size();
            }
            return Slot(0);
        }
        if (m == "getInputStream") {
            std::string entry = (args[1].r > 0) ? get(args[1].r).str : "data.dat";
            HeapObject st_obj{};
            st_obj.kind = ObjKind::InputStream;
            st_obj.stream = std::make_shared<StreamData>();
            if (ji.inflater) {
                extract_zip_entry(
                    ji.inflater->zip_bytes.data(),
                    ji.inflater->zip_bytes.size(),
                    entry,
                    st_obj.stream->buffer
                );
            }
            if (g_loc.is_enabled() && !st_obj.stream->buffer.empty()) {
                if (const auto* ov = g_loc.resolve_stream_overlay(
                        st_obj.stream->buffer.data(), st_obj.stream->buffer.size())) {
                    st_obj.stream->buffer = *ov;
                }
            }
            Ref r = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(st_obj));
            return Slot(r);
        }
        if (m == "close") return Slot(0);
    }

    if (c == "java/io/InputStream" || c == "java/io/DataInputStream") {
        HeapObject& st = get(args[0].r);
        if (!st.stream) return Slot(-1);
        StreamData& sd = *st.stream;
        if (m == "read") {
            if (d == "()I") {
                if (sd.pos >= sd.buffer.size()) return Slot(-1);
                return Slot(static_cast<int32_t>(sd.buffer[sd.pos++]));
            }
            if (d == "([B)I") {
                HeapObject& barr = get(args[1].r);
                size_t want = barr.bytes.size();
                size_t avail = std::min(want, sd.buffer.size() - sd.pos);
                if (avail == 0) return Slot(-1);
                std::memcpy(barr.bytes.data(), sd.buffer.data() + sd.pos, avail);
                sd.pos += avail;
                return Slot(static_cast<int32_t>(avail));
            }
            if (d == "([BII)I") {
                HeapObject& barr = get(args[1].r);
                int off = std::max(0, args[2].i);
                int len = std::max(0, args[3].i);
                size_t avail = std::min<size_t>(len, sd.buffer.size() - sd.pos);
                if (avail == 0) return Slot(-1);
                if (static_cast<size_t>(off) + avail <= barr.bytes.size()) {
                    std::memcpy(barr.bytes.data() + off, sd.buffer.data() + sd.pos, avail);
                }
                sd.pos += avail;
                return Slot(static_cast<int32_t>(avail));
            }
        }
        if (m == "readInt") {
            if (sd.pos + 4 > sd.buffer.size()) throw JavaException(1);
            int32_t v = (static_cast<int32_t>(sd.buffer[sd.pos]) << 24) |
                        (static_cast<int32_t>(sd.buffer[sd.pos + 1]) << 16) |
                        (static_cast<int32_t>(sd.buffer[sd.pos + 2]) << 8) |
                        static_cast<int32_t>(sd.buffer[sd.pos + 3]);
            sd.pos += 4;
            return Slot(v);
        }
        if (m == "skip") {
            int64_t n = std::max<int64_t>(0, args[1].j);
            size_t avail = std::min<size_t>(static_cast<size_t>(n), sd.buffer.size() - sd.pos);
            sd.pos += avail;
            return Slot(static_cast<int64_t>(avail));
        }
        if (m == "close") return Slot(0);
    }

    if (c == "java/io/OutputStream" || c == "java/io/DataOutputStream") {
        HeapObject& st = get(args[0].r);
        if (!st.stream) return Slot(0);
        StreamData& sd = *st.stream;
        if (m == "write") {
            HeapObject& barr = get(args[1].r);
            if (d == "([B)V") {
                sd.buffer.insert(sd.buffer.end(), barr.bytes.begin(), barr.bytes.end());
            } else if (d == "([BII)V") {
                int off = std::max(0, args[2].i);
                int len = std::max(0, args[3].i);
                if (static_cast<size_t>(off + len) <= barr.bytes.size()) {
                    sd.buffer.insert(sd.buffer.end(), barr.bytes.begin() + off, barr.bytes.begin() + off + len);
                }
            }
            return Slot(0);
        }
        if (m == "writeInt") {
            int32_t v = args[1].i;
            sd.buffer.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
            sd.buffer.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
            sd.buffer.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            sd.buffer.push_back(static_cast<uint8_t>(v & 0xFF));
            return Slot(0);
        }
        if (m == "flush" || m == "close") {
            if (sd.sp_write_offset >= 0 && !sd.buffer.empty()) {
                if (autosave_capture_active_ &&
                    static_cast<size_t>(sd.sp_write_offset) == sp_save_offset_) {
                    autosave_capture_buf_ = sd.buffer;
                    return Slot(0);
                }
                size_t dst_off = sp_header_offset_ + static_cast<size_t>(sd.sp_write_offset);
                if (dst_off + sd.buffer.size() <= sp_data_.size()) {
                    std::memcpy(sp_data_.data() + dst_off, sd.buffer.data(), sd.buffer.size());
                    sp_dirty_ = true;
                    if (static_cast<size_t>(sd.sp_write_offset) == sp_save_offset_) {
                        manual_save_timestamp_ = static_cast<int64_t>(std::time(nullptr));
                    }
                    if (sp_batch_depth_ <= 0) {
                        save_sav_overlay();
                    }
                }
            }
            return Slot(0);
        }
    }

    // ------------------------------------------------------------------------
    // 5. com.nttdocomo.ui.* (IApplication, Display, Canvas, Graphics, Image, Audio)
    // ------------------------------------------------------------------------
    if (c == "com/nttdocomo/ui/IApplication") {
        if (m == "<init>") {
            current_app_ref_ = args[0].r;
            return Slot(0);
        }
        if (m == "getCurrentApp") return Slot(current_app_ref_);
        if (m == "getSourceURL") return Slot(alloc_raw_string("http://localhost/"));
        if (m == "getArgs") {
            std::string ver = "10000";
            if (sp_header_offset_ + 410624 + 5 <= sp_data_.size()) {
                ver.assign(reinterpret_cast<const char*>(sp_data_.data() + sp_header_offset_ + 410624), 5);
            }
            Ref arr = alloc_ref_array(1);
            get(arr).fields_i32[0] = alloc_raw_string(ver);
            return Slot(arr);
        }
        if (m == "launch") {
            browser_launch_frame_ = frame_count_;
            g_ui.show_toast(g_ui.tr("已模拟访问卡普空会员站点 (点数已自动补充)", "カプコン会員サイト模擬 (ポイント補充)", "Capcom Mobile site simulated (+pts)"), 120);
            return Slot(0);
        }
        if (m == "terminate") {
            if (browser_launch_frame_ == frame_count_) {
                browser_launch_frame_ = -999;
                return Slot(0);
            }
            clean_exit_runtime(*this, false, 0);
        }
    }

    if (c == "com/nttdocomo/ui/PhoneSystem" && m == "setAttribute") {
        return Slot(0);
    }

    if (c == "com/nttdocomo/ui/Display" && m == "setCurrent") {
        current_canvas_ref_ = args[0].r;
        return Slot(0);
    }

    if (c == "com/nttdocomo/ui/Canvas" || c == "app/CpCanvas") {
        if (m == "<init>") return Slot(0);
        if (m == "getWidth") return Slot(240);
        if (m == "getHeight") return Slot(240);
        if (m == "getGraphics") return Slot(screen_graphics_ref_);
        if (m == "getKeypadState") {
            if (keypad_override_enabled_) {
                return Slot(keypad_override_mask_ & ~keypad_mask_out_);
            }
            poll_events();
            return Slot(keypad_state_ & ~keypad_mask_out_);
        }
        if (m == "setSoftLabel") {
            if (suppress_av_) return Slot(0);
            int idx = args[1].i;
            std::string lbl = (args[2].r > 0) ? get(args[2].r).str : "";
            if (idx == 0) g_ui.soft_label_left = lbl;
            else if (idx == 1) g_ui.soft_label_right = lbl;
            return Slot(0);
        }
    }

    if (c == "com/nttdocomo/ui/Font") {
        if (m == "getFont") return Slot(default_font_ref_);
        if (m == "getDescent") return Slot(2);
        if (m == "stringWidth") {
            if (args[1].r <= 0) return Slot(0);
            auto cps = utf8_to_codepoints(get(args[1].r).str);
            int w = 0;
            for (uint32_t cp : cps) w += default_doja_char_width(cp);
            return Slot(w);
        }
    }

    if (c == "com/nttdocomo/ui/Graphics") {
        if (m == "getColorOfRGB") {
            uint32_t r = static_cast<uint32_t>(args[0].i & 0xFF);
            uint32_t g = static_cast<uint32_t>(args[1].i & 0xFF);
            uint32_t b = static_cast<uint32_t>(args[2].i & 0xFF);
            return Slot(static_cast<int32_t>(0xFF000000u | (r << 16) | (g << 8) | b));
        }
        HeapObject& gfx = get(args[0].r);
        if (m == "setColor") {
            gfx.aux_i32 = args[1].i;
            return Slot(0);
        }
        if (m == "setOrigin") {
            gfx.origin_x = args[1].i;
            gfx.origin_y = args[2].i;
            return Slot(0);
        }
        if (m == "setFlipMode") {
            gfx.flip_mode = args[1].i;
            return Slot(0);
        }
        if (m == "setFont") return Slot(0);
        if (suppress_av_) return Slot(0);
        if (m == "lock") {
            graphics_locked_ = true;
            ctm_spin_count_ = 0;
            ctm_last_poll_ns_ = 0;
            if (gfx.target_image == 0) {
                g_interp.on_screen_lock(framebuffer_, fb_pix_text_, fb_hd_text_.data(),
                                        fb_hd_dirty_rows_, fb_hd_any_dirty_, hd_scale_);
            }
            return Slot(0);
        }
        if (m == "unlock") {
            graphics_locked_ = false;
            if (gfx.target_image == 0) {
                present_screen();
            }
            return Slot(0);
        }
        if (m == "fillRect" || m == "drawRect") {
            int rx = args[1].i + gfx.origin_x;
            int ry = args[2].i + gfx.origin_y;
            int rw = args[3].i;
            int rh = args[4].i;
            uint32_t col = static_cast<uint32_t>(gfx.aux_i32) | 0xFF000000u;

            SurfaceTarget dst{framebuffer_, fb_pix_text_, fb_hd_text_.data(), 240, 240, hd_scale_,
                              fb_hd_dirty_rows_, &fb_hd_any_dirty_};
            if (gfx.target_image > 0) {
                HeapObject& t_obj = get(gfx.target_image);
                if (t_obj.img && !t_obj.img->argb.empty()) {
                    dst.gfx = t_obj.img->argb.data();
                    dst.pix_text = t_obj.img->pix_text.empty() ? nullptr : t_obj.img->pix_text.data();
                    dst.hd_text = t_obj.img->hd_text.empty() ? nullptr : t_obj.img->hd_text.data();
                    dst.w = t_obj.img->width;
                    dst.h = t_obj.img->height;
                    dst.hd_dirty_rows = nullptr;
                    dst.hd_any_dirty = nullptr;
                }
                g_interp.mark_offscreen_dirty(gfx.target_image);
            }
            bool is_fill = (m == "fillRect");
            blit_rect_surface(dst, is_fill, rx, ry, rw, rh, col);
            if (gfx.target_image == 0 && (g_interp.test_capture_override || (g_ui.high_fps_mode && sdl_renderer_ && !fast_forward_))) {
                g_interp.record_rect(is_fill, rx, ry, rw, rh, col);
            }
            return Slot(0);
        }
        if (m == "drawImage") {
            Ref img_ref = args[1].r;
            if (img_ref <= 0) return Slot(0);
            HeapObject& img_o = get(img_ref);
            if (!img_o.img) return Slot(0);
            if (d == "(Lcom/nttdocomo/ui/Image;II)V") {
                draw_image_internal(gfx, img_ref, args[2].i, args[3].i, 0, 0, img_o.img->width, img_o.img->height, img_o.img->width, img_o.img->height);
            } else {
                draw_image_internal(gfx, img_ref, args[2].i, args[3].i, args[4].i, args[5].i, args[6].i, args[7].i, args[6].i, args[7].i);
            }
            return Slot(0);
        }
        if (m == "drawScaledImage") {
            draw_image_internal(gfx, args[1].r, args[2].i, args[3].i, args[6].i, args[7].i, args[8].i, args[9].i, args[4].i, args[5].i);
            return Slot(0);
        }
        if (m == "drawString") {
            if (args[1].r > 0) {
                draw_text_internal(gfx, get(args[1].r).str, args[2].i, args[3].i);
            }
            return Slot(0);
        }
    }

    if (c == "com/nttdocomo/ui/Image") {
        if (m == "createImage") {
            int w = std::max(1, args[0].i);
            int h = std::max(1, args[1].i);
            HeapObject img_o{};
            img_o.kind = ObjKind::Image;
            img_o.img = std::make_shared<ImageData>();
            img_o.img->width = w;
            img_o.img->height = h;
            img_o.img->is_paletted = false;
            img_o.img->transparent_enabled = false;
            img_o.img->argb.assign(static_cast<size_t>(w * h), 0xFF000000u);
            Ref img_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(img_o));

            HeapObject gfx_o{};
            gfx_o.kind = ObjKind::Graphics;
            gfx_o.aux_i32 = 0xFFFFFFFF;
            gfx_o.target_image = img_ref;
            Ref gfx_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(gfx_o));
            heap_[img_ref].img->graphics_ref = gfx_ref;
            return Slot(img_ref);
        }
        HeapObject& img_o = get(args[0].r);
        if (m == "getGraphics" && img_o.img) return Slot(img_o.img->graphics_ref);
        if (m == "setTransparentEnabled" && img_o.img) {
            img_o.img->transparent_enabled = (args[1].i != 0);
            return Slot(0);
        }
        if (m == "setTransparentColor" && img_o.img) {
            img_o.img->transparent_color = static_cast<uint32_t>(args[1].i);
            return Slot(0);
        }
    }

    if (c == "com/nttdocomo/ui/PalettedImage") {
        if (m == "createPalettedImage") {
            HeapObject& barr = get(args[0].r);
            HeapObject pal_o{};
            pal_o.kind = ObjKind::Palette;
            pal_o.pal = std::make_shared<PaletteData>();
            Ref pal_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(pal_o));

            HeapObject img_o{};
            img_o.kind = ObjKind::PalettedImage;
            img_o.img = std::make_shared<ImageData>();
            decode_gif(barr.bytes.data(), barr.bytes.size(), *img_o.img, *heap_[pal_ref].pal);
            img_o.img->palette_ref = pal_ref;
            Ref img_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(img_o));
            return Slot(img_ref);
        }
        HeapObject& img_o = get(args[0].r);
        if (m == "getPalette" && img_o.img) {
            // Return a new Palette cloned from the image's current palette
            HeapObject pal_o{};
            pal_o.kind = ObjKind::Palette;
            pal_o.pal = std::make_shared<PaletteData>();
            if (img_o.img->palette_ref > 0 && get(img_o.img->palette_ref).pal) {
                *pal_o.pal = *get(img_o.img->palette_ref).pal;
            }
            Ref pal_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(pal_o));
            return Slot(pal_ref);
        }
        if (m == "setPalette" && img_o.img) {
            img_o.img->palette_ref = args[1].r;
            return Slot(0);
        }
    }

    if (c == "com/nttdocomo/ui/Palette" && m == "setEntry") {
        if (suppress_av_) return Slot(0);
        HeapObject& pal_o = get(args[0].r);
        int idx = args[1].i;
        if (pal_o.pal && idx >= 0 && idx < 256) {
            pal_o.pal->entries[idx] = static_cast<uint32_t>(args[2].i) | 0xFF000000u;
        }
        return Slot(0);
    }

    if (c == "com/nttdocomo/ui/MediaManager") {
        if (m == "getImage") {
            std::string url = (args[0].r > 0) ? get(args[0].r).str : "";
            std::vector<uint8_t> bytes;
            if (url.rfind("resource:///", 0) == 0) {
                bytes = read_jar_Bytes(url.substr(12));
            }
            HeapObject pal_o{};
            pal_o.kind = ObjKind::Palette;
            pal_o.pal = std::make_shared<PaletteData>();
            Ref pal_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(pal_o));

            HeapObject img_o{};
            img_o.kind = ObjKind::PalettedImage;
            img_o.img = std::make_shared<ImageData>();
            decode_gif(bytes.data(), bytes.size(), *img_o.img, *heap_[pal_ref].pal);
            img_o.img->palette_ref = pal_ref;
            Ref img_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(img_o));

            HeapObject mi_o{};
            mi_o.kind = ObjKind::MediaImage;
            mi_o.aux_i32 = img_ref;
            Ref mi_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(mi_o));
            return Slot(mi_ref);
        }
        if (m == "getSound") {
            std::vector<uint8_t> mld_bytes;
            if (d == "(Ljava/lang/String;)Lcom/nttdocomo/ui/MediaSound;") {
                std::string url = (args[0].r > 0) ? get(args[0].r).str : "";
                if (url.rfind("resource:///", 0) == 0) {
                    mld_bytes = read_jar_Bytes(url.substr(12));
                }
            } else if (args[0].r > 0) {
                HeapObject& barr = get(args[0].r);
                mld_bytes = barr.bytes;
            }
            int snd_id = g_audio.load_mld(mld_bytes.data(), mld_bytes.size());
            HeapObject ms_o{};
            ms_o.kind = ObjKind::MediaSound;
            ms_o.aux_i32 = snd_id;
            Ref ms_ref = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(ms_o));
            return Slot(ms_ref);
        }
    }

    if (c == "com/nttdocomo/ui/MediaImage") {
        if (m == "use") return Slot(0);
        if (m == "getImage") return Slot(get(args[0].r).aux_i32);
    }
    if (c == "com/nttdocomo/ui/MediaSound" && m == "use") return Slot(0);

    if (c == "com/nttdocomo/ui/AudioPresenter") {
        if (m == "getAudioPresenter") {
            int port = (num_args >= 1) ? args[0].i : 0;
            if (port < 0 || port >= 4) {
                throw JavaException(1);
            }
            // Keep AudioPresenter handles outside heap_ so rollback heap truncation never invalidates
            // CpCanvas.m_audio_se[1..3], while giving every startup BGM/jingle presenter (audio[0..15],
            // m_audio[0..29]) its own permanent independent slot so setSound() bindings never alias!
            size_t idx = 0;
            if (audio_presenters_.size() < kPermanentAudioPresenters + kDynamicAudioPresenterRing) {
                idx = audio_presenters_.size();
                audio_presenters_.push_back(AudioPresenterSlot{port, 0, 100});
                if (idx >= kPermanentAudioPresenters) {
                    dynamic_audio_presenter_cursor_ = (idx - kPermanentAudioPresenters + 1) % kDynamicAudioPresenterRing;
                }
            } else {
                idx = kPermanentAudioPresenters + dynamic_audio_presenter_cursor_;
                dynamic_audio_presenter_cursor_ = (dynamic_audio_presenter_cursor_ + 1) % kDynamicAudioPresenterRing;
                audio_presenters_[idx] = AudioPresenterSlot{port, 0, 100};
            }
            return Slot(kAudioPresenterTag | static_cast<Ref>(idx));
        }
        if ((args[0].r & 0x70000000) != kAudioPresenterTag) {
            return Slot(0);
        }
        size_t idx = static_cast<size_t>(args[0].r & 0x0FFFFFFF);
        if (idx >= audio_presenters_.size()) {
            return Slot(0);
        }
        AudioPresenterSlot& ap = audio_presenters_[idx];
        if (m == "setSound") {
            ap.sound_ref = args[1].r;
            return Slot(0);
        }
        if (m == "setAttribute") {
            if (suppress_av_) return Slot(0);
            if (args[1].i == 4) {
                ap.volume = std::clamp(args[2].i, 0, 100);
                g_audio.set_port_volume(ap.port, args[0].r, ap.volume);
            }
            return Slot(0);
        }
        if (m == "play") {
            if (suppress_av_) return Slot(0);
            if (ap.sound_ref > 0 && static_cast<size_t>(ap.sound_ref) < heap_.size()) {
                int snd_id = heap_[ap.sound_ref].aux_i32;
                g_audio.play_port(ap.port, snd_id, ap.volume, args[0].r, current_time_millis());
            }
            return Slot(0);
        }
        if (m == "stop") {
            if (suppress_av_) return Slot(0);
            g_audio.stop_port(ap.port, args[0].r);
            return Slot(0);
        }
        if (m == "getCurrentTime") {
            return Slot(g_audio.get_current_time(ap.port, args[0].r, current_time_millis()));
        }
    }

    if (c == "com/nttdocomo/ui/Dialog") {
        if (m == "<init>" || m == "setText") return Slot(0);
        if (m == "show") return Slot(0);
    }

    if (c == "com/nttdocomo/io/HttpConnection") {
        Ref hc_ref = args[0].r;
        if (hc_ref <= 0) return Slot(0);
        HttpConnState& st = g_http_conns[hc_ref];
        if (st.url.empty()) {
            st.url = get(hc_ref).str;
        }

        auto ensure_connected = [&]() {
            if (st.connected) return;
            st.connected = true;
            st.req_headers["X-RMEXE-UID"] = g_ui.player_uid;
            st.req_headers["X-RMEXE-NAME"] = net::url_encode(g_ui.player_name);
            const std::vector<uint8_t> empty_body;
            const std::vector<uint8_t>& req_body = st.req_stream ? st.req_stream->buffer : empty_body;

            bool handled_online = false;
            if (g_ui.online_mode && !g_ui.server_url.empty()) {
                if (net::http_request_tcp(g_ui.server_url, st.method, st.url, st.req_headers, req_body, st.resp, 2500)) {
                    handled_online = true;
                } else {
                    g_ui.show_toast(g_ui.tr("服务器未连接，已自动回退本地模拟", "サーバー未接続: オフライン模擬に切替", "Server unreachable; using offline sim"), 90);
                }
            }
            if (!handled_online) {
                st.resp = g_capcom_local.handle_request(st.method, st.url, st.req_headers, req_body);
            }
        };

        if (m == "setRequestMethod") {
            if (args[1].r > 0) st.method = get(args[1].r).str;
            return Slot(0);
        }
        if (m == "setRequestProperty") {
            if (args[1].r > 0 && args[2].r > 0) {
                st.req_headers[get(args[1].r).str] = get(args[2].r).str;
            }
            return Slot(0);
        }
        if (m == "openOutputStream") {
            if (!st.req_stream) {
                st.req_stream = std::make_shared<StreamData>();
            }
            HeapObject st_obj{};
            st_obj.kind = ObjKind::OutputStream;
            st_obj.stream = st.req_stream;
            Ref r = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(st_obj));
            return Slot(r);
        }
        if (m == "connect") {
            ensure_connected();
            return Slot(0);
        }
        if (m == "getHeaderField") {
            ensure_connected();
            std::string key = (args[1].r > 0) ? get(args[1].r).str : "";
            std::string val = st.resp.get_header(key);
            if (val.empty()) return Slot(Ref(0));
            return Slot(alloc_raw_string(val));
        }
        if (m == "openInputStream") {
            ensure_connected();
            HeapObject st_obj{};
            st_obj.kind = ObjKind::InputStream;
            st_obj.stream = std::make_shared<StreamData>();
            st_obj.stream->buffer = st.resp.body;
            Ref r = static_cast<Ref>(heap_.size());
            heap_.push_back(std::move(st_obj));
            return Slot(r);
        }
        if (m == "close") {
            g_http_conns.erase(hc_ref);
            return Slot(0);
        }
        return Slot(0);
    }

    if (c == "com/nttdocomo/net/URLEncoder" && m == "encode") {
        if (args[0].r <= 0) return Slot(Ref(0));
        return Slot(alloc_raw_string(net::url_encode(get(args[0].r).str)));
    }

    return Slot(0);
}

} // namespace rmexe
