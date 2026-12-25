#pragma once

#include "cp932_table.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rmexe::loc {

inline uint64_t fnv1a_64(const uint8_t* data, size_t len) {
    uint64_t h = 0xCBF29CE484222325ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(data[i]);
        h *= 0x100000001B3ULL;
    }
    return h;
}

inline void append_cp_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline std::vector<uint32_t> utf8_to_codepoints(const std::string& s) {
    std::vector<uint32_t> cps;
    cps.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        uint8_t c = static_cast<uint8_t>(s[i]);
        if (c < 0x80u) {
            cps.push_back(c);
            i += 1;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            uint32_t cp = ((c & 0x1Fu) << 6) | (static_cast<uint8_t>(s[i + 1]) & 0x3Fu);
            cps.push_back(cp);
            i += 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            uint32_t cp = ((c & 0x0Fu) << 12) |
                          ((static_cast<uint8_t>(s[i + 1]) & 0x3Fu) << 6) |
                          (static_cast<uint8_t>(s[i + 2]) & 0x3Fu);
            cps.push_back(cp);
            i += 3;
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            uint32_t cp = ((c & 0x07u) << 18) |
                          ((static_cast<uint8_t>(s[i + 1]) & 0x3Fu) << 12) |
                          ((static_cast<uint8_t>(s[i + 2]) & 0x3Fu) << 6) |
                          (static_cast<uint8_t>(s[i + 3]) & 0x3Fu);
            cps.push_back(cp);
            i += 4;
        } else {
            cps.push_back(c);
            i += 1;
        }
    }
    return cps;
}

// ============================================================================
// Self-Contained RFC 8259 JSON Parser
// ============================================================================
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::vector<std::pair<std::string, JsonValue>> obj_val;

    const JsonValue* get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : obj_val) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    std::string get_str(const std::string& key, const std::string& def = "") const {
        const JsonValue* v = get(key);
        return (v && v->type == Type::String) ? v->str_val : def;
    }

    int64_t get_int(const std::string& key, int64_t def = 0) const {
        const JsonValue* v = get(key);
        return (v && v->type == Type::Number) ? static_cast<int64_t>(v->num_val) : def;
    }

    double get_double(const std::string& key, double def = 0.0) const {
        const JsonValue* v = get(key);
        return (v && v->type == Type::Number) ? v->num_val : def;
    }

    bool get_bool(const std::string& key, bool def = false) const {
        const JsonValue* v = get(key);
        return (v && v->type == Type::Bool) ? v->bool_val : def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : src_(src), pos_(0) {
        if (src_.size() >= 3 &&
            static_cast<uint8_t>(src_[0]) == 0xEF &&
            static_cast<uint8_t>(src_[1]) == 0xBB &&
            static_cast<uint8_t>(src_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    bool parse(JsonValue& out) {
        skip_ws();
        if (!parse_value(out)) return false;
        skip_ws();
        return pos_ == src_.size();
    }

private:
    const std::string& src_;
    size_t pos_;

    void skip_ws() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool parse_hex4(uint32_t& out) {
        if (pos_ + 4 > src_.size()) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = src_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(10 + (c - 'A'));
            else return false;
        }
        out = v;
        return true;
    }

    bool parse_string(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                char esc = src_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800u && cp <= 0xDBFFu &&
                            pos_ + 6 <= src_.size() &&
                            src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            size_t saved = pos_;
                            pos_ += 2;
                            uint32_t low = 0;
                            if (parse_hex4(low) && low >= 0xDC00u && low <= 0xDFFFu) {
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                            } else {
                                pos_ = saved;
                            }
                        }
                        append_cp_utf8(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_number(JsonValue& out) {
        size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) return false;
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        out.type = JsonValue::Type::Number;
        out.num_val = std::strtod(src_.substr(start, pos_ - start).c_str(), nullptr);
        return true;
    }

    bool parse_value(JsonValue& out) {
        skip_ws();
        if (pos_ >= src_.size()) return false;
        char c = src_[pos_];
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return parse_string(out.str_val);
        }
        if (c == '{') {
            ++pos_;
            out.type = JsonValue::Type::Object;
            out.obj_val.clear();
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            for (;;) {
                skip_ws();
                std::string k;
                if (!parse_string(k)) return false;
                skip_ws();
                if (pos_ >= src_.size() || src_[pos_] != ':') return false;
                ++pos_;
                JsonValue v;
                if (!parse_value(v)) return false;
                out.obj_val.emplace_back(std::move(k), std::move(v));
                skip_ws();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == '}') { ++pos_; return true; }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        if (c == '[') {
            ++pos_;
            out.type = JsonValue::Type::Array;
            out.arr_val.clear();
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            for (;;) {
                JsonValue elem;
                if (!parse_value(elem)) return false;
                out.arr_val.push_back(std::move(elem));
                skip_ws();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == ']') { ++pos_; return true; }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        if (src_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.type = JsonValue::Type::Bool;
            out.bool_val = true;
            return true;
        }
        if (src_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.type = JsonValue::Type::Bool;
            out.bool_val = false;
            return true;
        }
        if (src_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.type = JsonValue::Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number(out);
        }
        return false;
    }
};

inline bool parse_json(const std::string& src, JsonValue& out) {
    JsonParser p(src);
    return p.parse(out);
}

// ============================================================================
// Non-Destructive Chinese Translation Overlay & 2-Byte CP932-Superset Codec
// ============================================================================
enum class LangMode : int {
    Auto = 0,
    Zh = 1,
    Orig = 2
};

struct ImageTextRegion {
    std::string name;
    int erase_x = 0;
    int erase_y = 0;
    int erase_w = 0;
    int erase_h = 0;
    int fill_index = -1;       // 0..255 palette index to fill erase rect; <0 disables erase
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    std::string text;          // Localized UTF-8 text (supports '\n' for multi-line)
    double font_px = 9.0;      // Target logical pixel height (scaled by hd_scale in HD mode)
    int fg_index = -1;         // Live palette index for foreground text color (<0 uses fg_rgb)
    uint32_t fg_rgb = 0xFFFFFFu;
    int outline_index = -1;    // Live palette index for outline stroke (<0 uses outline_rgb if enabled)
    uint32_t outline_rgb = 0x000000u;
    bool has_outline_rgb = false;
    int outline_px = 0;        // 0 = disabled, 1 = 1 logical px outline
    int shadow_index = -1;     // Live palette index for drop shadow (<0 uses shadow_rgb if enabled)
    uint32_t shadow_rgb = 0x000000u;
    bool has_shadow_rgb = false;
    int shadow_dx = 1;
    int shadow_dy = 1;
    int line_gap = 0;          // Extra logical pixels between lines
};

struct ImageOverlay {
    std::string id;
    uint64_t gif_hash = 0;
    int width = 0;
    int height = 0;
    std::vector<ImageTextRegion> regions;
};

inline void apply_image_erase_rects(const ImageOverlay& ov, int img_w, int img_h,
                                    const std::vector<uint8_t>& src_indices,
                                    std::vector<uint8_t>& out_indices,
                                    const std::vector<uint8_t>* enabled_regions = nullptr) {
    out_indices = src_indices;
    if (img_w <= 0 || img_h <= 0) return;
    const size_t expected = static_cast<size_t>(img_w) * static_cast<size_t>(img_h);
    if (out_indices.size() < expected) return;
    for (size_t ri = 0; ri < ov.regions.size(); ++ri) {
        if (enabled_regions && ri < enabled_regions->size() && (*enabled_regions)[ri] == 0) continue;
        const auto& reg = ov.regions[ri];
        if (reg.fill_index < 0 || reg.fill_index > 255) continue;
        if (reg.erase_w <= 0 || reg.erase_h <= 0) continue;
        const int x0 = std::max(0, reg.erase_x);
        const int y0 = std::max(0, reg.erase_y);
        const int x1 = std::min(img_w, reg.erase_x + reg.erase_w);
        const int y1 = std::min(img_h, reg.erase_y + reg.erase_h);
        const uint8_t fill = static_cast<uint8_t>(reg.fill_index);
        for (int y = y0; y < y1; ++y) {
            std::fill_n(out_indices.data() + static_cast<size_t>(y) * static_cast<size_t>(img_w) + x0,
                        x1 - x0, fill);
        }
    }
}

class LocalizationManager {
public:
    void set_lang_mode(LangMode mode) { lang_mode_ = mode; }
    LangMode lang_mode() const { return lang_mode_; }

    bool has_loaded_pack() const { return pack_loaded_; }
    size_t translated_count() const { return translated_count_; }
    size_t image_overlay_count() const { return image_overlays_.size(); }
    size_t image_overlay_region_count() const {
        size_t n = 0;
        for (const auto& kv : image_overlays_) n += kv.second.regions.size();
        return n;
    }
    bool has_any_translations() const { return translated_count_ > 0 || !image_overlays_.empty(); }
    size_t total_translated_count() const { return translated_count_ + image_overlay_region_count(); }
    uint64_t overlay_generation() const { return overlay_gen_; }
    const std::string& loaded_path() const { return loaded_path_; }
    const std::string& configured_path() const { return configured_path_; }

    void set_configured_path(const std::string& path) {
        configured_path_ = path;
    }

    bool is_enabled() const {
        if (lang_mode_ == LangMode::Orig) return false;
        return pack_loaded_ && has_any_translations();
    }

    bool reload() {
        if (configured_path_.empty()) return false;
        return load_json_file(configured_path_);
    }

    void unload() {
        pack_loaded_ = false;
        translated_count_ = 0;
        class_map_.clear();
        stream_overlays_.clear();
        fixed_record_tables_.clear();
        crlf_record_map_.clear();
        stream_overlay_misses_.clear();
        image_overlays_.clear();
        ++overlay_gen_;
        loaded_path_.clear();
        lang_mode_ = LangMode::Orig;
    }

    bool load_json_file(const std::string& path) {
        configured_path_ = path;
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            pack_loaded_ = false;
            translated_count_ = 0;
            class_map_.clear();
            stream_overlays_.clear();
            fixed_record_tables_.clear();
            crlf_record_map_.clear();
            stream_overlay_misses_.clear();
            image_overlays_.clear();
            ++overlay_gen_;
            loaded_path_.clear();
            return false;
        }
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        JsonValue root;
        if (!parse_json(content, root) || root.type != JsonValue::Type::Object) {
            pack_loaded_ = false;
            translated_count_ = 0;
            class_map_.clear();
            stream_overlays_.clear();
            fixed_record_tables_.clear();
            crlf_record_map_.clear();
            stream_overlay_misses_.clear();
            image_overlays_.clear();
            ++overlay_gen_;
            loaded_path_.clear();
            return false;
        }

        // Preserve ext_cp_to_pair_ / ext_pair_to_cp_ across hot-reloads so existing heap byte[] stay valid.
        class_map_.clear();
        stream_overlays_.clear();
        fixed_record_tables_.clear();
        crlf_record_map_.clear();
        stream_overlay_misses_.clear();
        image_overlays_.clear();
        ++overlay_gen_;
        translated_count_ = 0;
        loaded_path_ = path;

        if (const JsonValue* cls_arr = root.get("class_strings");
            cls_arr && cls_arr->type == JsonValue::Type::Array) {
            for (const auto& item : cls_arr->arr_val) {
                if (item.type != JsonValue::Type::Object) continue;
                std::string jp = item.get_str("jp");
                std::string zh = item.get_str("zh");
                if (zh.empty()) continue;
                if (!jp.empty()) {
                    class_map_[jp] = zh;
                }
                ++translated_count_;
            }
        }

        if (const JsonValue* streams_arr = root.get("streams");
            streams_arr && streams_arr->type == JsonValue::Type::Array) {
            for (const auto& st : streams_arr->arr_val) {
                if (st.type != JsonValue::Type::Object) continue;
                compile_stream_overlay(st);
            }
        }

        if (const JsonValue* extra_arr = root.get("extra_records");
            extra_arr && extra_arr->type == JsonValue::Type::Array) {
            for (const auto& rec : extra_arr->arr_val) {
                if (rec.type != JsonValue::Type::Object) continue;
                register_extra_record(rec);
            }
        }

        if (const JsonValue* img_arr = root.get("image_overlays");
            img_arr && img_arr->type == JsonValue::Type::Array) {
            for (const auto& item : img_arr->arr_val) {
                if (item.type != JsonValue::Type::Object) continue;
                register_image_overlay(item);
            }
        }

        // Order fixed-record fallback tables largest record size first (e.g. 90B before 30B/16B)
        // so 3-line dialogue streams never get mis-split as 1-line tables.
        std::sort(fixed_record_tables_.begin(), fixed_record_tables_.end(),
                  [](const FixedRecordTable& a, const FixedRecordTable& b) {
                      const size_t sa = a.line_bytes * a.lpr;
                      const size_t sb = b.line_bytes * b.lpr;
                      if (sa != sb) return sa > sb;
                      return a.line_bytes > b.line_bytes;
                  });

        pack_loaded_ = true;
        return true;
    }

    const std::string& translate_class_string(const std::string& src) const {
        auto it = class_map_.find(src);
        return (it != class_map_.end()) ? it->second : src;
    }

    const std::vector<uint8_t>* find_stream_overlay(uint64_t hash) const {
        auto it = stream_overlays_.find(hash);
        return (it != stream_overlays_.end()) ? &it->second : nullptr;
    }

    const ImageOverlay* find_image_overlay(uint64_t gif_hash) const {
        auto it = image_overlays_.find(gif_hash);
        return (it != image_overlays_.end()) ? &it->second : nullptr;
    }

    // Resolve stream overlay by exact whole-stream FNV-1a hash first, then fall back to
    // record-level CP932 synthesis for modified JP ROM revisions (e.g. TREZ v1.1 JP).
    const std::vector<uint8_t>* resolve_stream_overlay(const uint8_t* data, size_t len) {
        if (!data || len == 0) return nullptr;
        uint64_t h = fnv1a_64(data, len);
        auto it = stream_overlays_.find(h);
        if (it != stream_overlays_.end()) return &it->second;
        if (stream_overlay_misses_.count(h) != 0) return nullptr;

        std::vector<uint8_t> synthesized;
        if (try_synthesize_fixed_stream_overlay(data, len, synthesized) ||
            try_synthesize_crlf_stream_overlay(data, len, synthesized)) {
            auto [ins_it, inserted] = stream_overlays_.emplace(h, std::move(synthesized));
            (void)inserted;
            return &ins_it->second;
        }
        stream_overlay_misses_.insert(h);
        return nullptr;
    }

    std::vector<uint8_t> encode_text_to_bytes(const std::string& utf8, size_t max_bytes = SIZE_MAX, bool* truncated = nullptr) {
        if (truncated) *truncated = false;
        std::vector<uint8_t> out;
        auto cps = utf8_to_codepoints(utf8);
        for (uint32_t cp : cps) {
            if (cp == 0) continue;
            uint8_t b0 = 0, b1 = 0;
            int clen = 0;
            if (!encode_codepoint_superset(cp, b0, b1, clen)) {
                b0 = '?';
                clen = 1;
            }
            if (out.size() + static_cast<size_t>(clen) > max_bytes) {
                if (truncated) *truncated = true;
                break;
            }
            out.push_back(b0);
            if (clen == 2) out.push_back(b1);
        }
        return out;
    }

    template <typename RawCp932Fn>
    std::string decode_bytes_to_utf8(const uint8_t* data, size_t len, RawCp932Fn raw_cp932_fn) const {
        if (!data || len == 0) return "";
        size_t actual_len = 0;
        while (actual_len < len && data[actual_len] != 0) {
            ++actual_len;
        }
        if (actual_len == 0) return "";

        std::string out;
        out.reserve(actual_len * 2);
        size_t i = 0;
        while (i < actual_len) {
            uint8_t b0 = data[i];
            if (is_ext_lead(b0)) {
                if (i + 1 >= actual_len) break;
                uint8_t b1 = data[i + 1];
                uint16_t key = (static_cast<uint16_t>(b0) << 8) | static_cast<uint16_t>(b1);
                auto it = ext_pair_to_cp_.find(key);
                if (it != ext_pair_to_cp_.end()) {
                    append_cp_utf8(out, it->second);
                } else {
                    out += raw_cp932_fn(data + i, 2);
                }
                i += 2;
                continue;
            }

            size_t run_start = i;
            while (i < actual_len) {
                uint8_t c = data[i];
                if (is_ext_lead(c)) break;
                if (is_sjis_lead(c)) {
                    if (i + 1 >= actual_len) {
                        if (i > run_start) {
                            out += raw_cp932_fn(data + run_start, i - run_start);
                        }
                        return out;
                    }
                    i += 2;
                } else {
                    i += 1;
                }
            }
            if (i > run_start) {
                out += raw_cp932_fn(data + run_start, i - run_start);
            }
        }
        return out;
    }

private:
    static constexpr uint8_t kExtLeadBytes[18] = {
        0x80, 0xA0, 0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6,
        0xF7, 0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF
    };

    LangMode lang_mode_ = LangMode::Auto;
    bool pack_loaded_ = false;
    std::string configured_path_;
    std::string loaded_path_;
    size_t translated_count_ = 0;

    struct FixedRecordTable {
        size_t line_bytes = 30;
        size_t lpr = 1;
        std::unordered_map<std::string, std::vector<std::string>> records;
        std::vector<std::unordered_map<std::string, std::vector<std::string>>> stream_tables;
    };

    std::unordered_map<std::string, std::string> class_map_;
    std::unordered_map<uint64_t, std::vector<uint8_t>> stream_overlays_;
    std::vector<FixedRecordTable> fixed_record_tables_;
    std::unordered_map<std::string, std::string> crlf_record_map_;
    std::unordered_set<uint64_t> stream_overlay_misses_;
    std::unordered_map<uint64_t, ImageOverlay> image_overlays_;
    uint64_t overlay_gen_ = 1;

    std::unordered_map<uint32_t, uint32_t> cp932_cache_;
    std::unordered_map<uint32_t, uint16_t> ext_cp_to_pair_;
    std::unordered_map<uint16_t, uint32_t> ext_pair_to_cp_;
    uint32_t next_ext_slot_ = 0;

    static bool is_ext_lead(uint8_t b) {
        return b == 0x80u || b == 0xA0u || b >= 0xF0u;
    }

    static bool is_sjis_lead(uint8_t b) {
        return (b >= 0x81u && b <= 0x9Fu) || (b >= 0xE0u && b <= 0xEFu);
    }

    static uint64_t parse_hex_u64(const std::string& s) {
        if (s.empty()) return 0;
        return static_cast<uint64_t>(std::strtoull(s.c_str(), nullptr, 16));
    }

    static bool parse_hex_rgb(const std::string& s, uint32_t& out) {
        if (s.empty()) return false;
        const char* p = s.c_str();
        if (p[0] == '#') ++p;
        else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
        if (*p == '\0') return false;
        char* endp = nullptr;
        unsigned long v = std::strtoul(p, &endp, 16);
        if (endp == p || *endp != '\0') return false;
        out = static_cast<uint32_t>(v & 0xFFFFFFu);
        return true;
    }

    void register_image_overlay(const JsonValue& item) {
        uint64_t h = parse_hex_u64(item.get_str("gif_fnv1a"));
        if (h == 0) return;
        const JsonValue* regs = item.get("regions");
        if (!regs || regs->type != JsonValue::Type::Array || regs->arr_val.empty()) return;

        ImageOverlay ov{};
        ov.id = item.get_str("id");
        ov.gif_hash = h;
        ov.width = static_cast<int>(item.get_int("width", 0));
        ov.height = static_cast<int>(item.get_int("height", 0));

        for (const auto& rv : regs->arr_val) {
            if (rv.type != JsonValue::Type::Object) continue;
            ImageTextRegion reg{};
            reg.name = rv.get_str("name");
            if (const JsonValue* er = rv.get("erase"); er && er->type == JsonValue::Type::Object) {
                reg.erase_x = static_cast<int>(er->get_int("x", 0));
                reg.erase_y = static_cast<int>(er->get_int("y", 0));
                reg.erase_w = static_cast<int>(er->get_int("w", 0));
                reg.erase_h = static_cast<int>(er->get_int("h", 0));
                reg.fill_index = static_cast<int>(er->get_int("fill_index", -1));
            }
            reg.x = static_cast<int>(rv.get_int("x", reg.erase_x));
            reg.y = static_cast<int>(rv.get_int("y", reg.erase_y));
            reg.w = static_cast<int>(rv.get_int("w", reg.erase_w));
            reg.h = static_cast<int>(rv.get_int("h", reg.erase_h));
            reg.text = rv.get_str("text");
            reg.font_px = rv.get_double("font_px", 9.0);
            reg.fg_index = static_cast<int>(rv.get_int("fg_index", -1));
            parse_hex_rgb(rv.get_str("fg_rgb"), reg.fg_rgb);
            reg.outline_index = static_cast<int>(rv.get_int("outline_index", -1));
            reg.has_outline_rgb = parse_hex_rgb(rv.get_str("outline_rgb"), reg.outline_rgb);
            reg.outline_px = static_cast<int>(rv.get_int("outline_px", (reg.outline_index >= 0 || reg.has_outline_rgb) ? 1 : 0));
            reg.shadow_index = static_cast<int>(rv.get_int("shadow_index", -1));
            reg.has_shadow_rgb = parse_hex_rgb(rv.get_str("shadow_rgb"), reg.shadow_rgb);
            reg.shadow_dx = static_cast<int>(rv.get_int("shadow_dx", 1));
            reg.shadow_dy = static_cast<int>(rv.get_int("shadow_dy", 1));
            reg.line_gap = static_cast<int>(rv.get_int("line_gap", 0));
            if (reg.w > 0 && reg.h > 0 && (!reg.text.empty() || reg.fill_index >= 0)) {
                ov.regions.push_back(std::move(reg));
            }
        }
        if (!ov.regions.empty()) {
            image_overlays_[h] = std::move(ov);
        }
    }

    static bool entry_has_zh(const JsonValue& zh_val) {
        if (zh_val.type == JsonValue::Type::String) {
            return !zh_val.str_val.empty();
        }
        if (zh_val.type == JsonValue::Type::Array) {
            for (const auto& el : zh_val.arr_val) {
                if (el.type == JsonValue::Type::String && !el.str_val.empty()) return true;
            }
        }
        return false;
    }

    static std::string normalize_record_key(const std::vector<std::string>& lines) {
        std::string key;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i > 0) key.push_back('\n');
            for (char ch : lines[i]) {
                if (static_cast<uint8_t>(ch) >= 0x20u) {
                    key.push_back(ch);
                }
            }
        }
        return key;
    }

    static bool has_visible_text(const std::string& s) {
        for (char ch : s) {
            uint8_t c = static_cast<uint8_t>(ch);
            if (c > 0x20u) return true;
        }
        return false;
    }

    static bool has_non_ascii(const std::string& s) {
        for (char ch : s) {
            if (static_cast<uint8_t>(ch) >= 0x80u) return true;
        }
        return false;
    }

    static bool slot_has_post_nul_nonzero(const uint8_t* slot, size_t line_bytes) {
        size_t nul = 0;
        while (nul < line_bytes && slot[nul] != 0) ++nul;
        for (size_t i = nul + 1; i < line_bytes; ++i) {
            if (slot[i] != 0) return true;
        }
        return false;
    }

    FixedRecordTable& get_or_create_fixed_table(size_t line_bytes, size_t lpr) {
        for (auto& tbl : fixed_record_tables_) {
            if (tbl.line_bytes == line_bytes && tbl.lpr == lpr) return tbl;
        }
        fixed_record_tables_.push_back(FixedRecordTable{line_bytes, lpr, {}, {}});
        return fixed_record_tables_.back();
    }

    static std::vector<std::string> extract_lines_from_json(const JsonValue* v, size_t lpr) {
        std::vector<std::string> out;
        if (!v) return out;
        if (lpr == 1) {
            if (v->type == JsonValue::Type::String) {
                out.push_back(v->str_val);
            } else if (v->type == JsonValue::Type::Array && !v->arr_val.empty() &&
                       v->arr_val[0].type == JsonValue::Type::String) {
                out.push_back(v->arr_val[0].str_val);
            } else {
                out.emplace_back();
            }
            return out;
        }
        out.resize(lpr);
        if (v->type == JsonValue::Type::Array) {
            for (size_t i = 0; i < lpr && i < v->arr_val.size(); ++i) {
                if (v->arr_val[i].type == JsonValue::Type::String) {
                    out[i] = v->arr_val[i].str_val;
                }
            }
        } else if (v->type == JsonValue::Type::String) {
            out[0] = v->str_val;
        }
        return out;
    }

    void register_extra_record(const JsonValue& rec) {
        const JsonValue* jv = rec.get("jp");
        const JsonValue* zv = rec.get("zh");
        if (!jv || !zv || !entry_has_zh(*zv)) return;
        size_t line_bytes = static_cast<size_t>(std::max<int64_t>(1, rec.get_int("line_bytes", 30)));
        size_t lpr = static_cast<size_t>(std::max<int64_t>(1, rec.get_int("lines_per_record", 3)));
        auto jp_lines = extract_lines_from_json(jv, lpr);
        auto zh_lines = extract_lines_from_json(zv, lpr);
        std::string key = normalize_record_key(jp_lines);
        if (!has_visible_text(key)) return;

        // Pre-encode at load time so extended codepoint slot assignment is deterministic.
        for (const auto& zline : zh_lines) {
            (void)encode_text_to_bytes(zline, line_bytes);
        }
        auto& tbl = get_or_create_fixed_table(line_bytes, lpr);
        tbl.records[std::move(key)] = std::move(zh_lines);
        ++translated_count_;
    }

    bool try_synthesize_fixed_stream_overlay(const uint8_t* data, size_t len, std::vector<uint8_t>& out) {
        if (!data || len == 0 || fixed_record_tables_.empty()) return false;
        for (const auto& tbl : fixed_record_tables_) {
            if (tbl.records.empty()) continue;
            const size_t rec_bytes = tbl.line_bytes * tbl.lpr;
            if (rec_bytes == 0 || len < rec_bytes || (len % rec_bytes) != 0) continue;
            const size_t num_recs = len / rec_bytes;
            if (num_recs < 2) continue;

            size_t total_slots = num_recs * tbl.lpr;
            size_t dirty_post_nul_slots = 0;
            size_t nonempty_recs = 0;
            size_t matched_recs = 0;
            size_t matched_non_ascii_recs = 0;
            std::vector<std::string> rec_keys(num_recs);
            std::vector<uint8_t> rec_matched(num_recs, 0);
            std::vector<std::string> jp_lines(tbl.lpr);

            for (size_t r = 0; r < num_recs; ++r) {
                const uint8_t* rec_ptr = data + r * rec_bytes;
                for (size_t l = 0; l < tbl.lpr; ++l) {
                    const uint8_t* slot_ptr = rec_ptr + l * tbl.line_bytes;
                    if (slot_has_post_nul_nonzero(slot_ptr, tbl.line_bytes)) {
                        ++dirty_post_nul_slots;
                    }
                    jp_lines[l] = rmexe::cp932::decode_to_utf8(slot_ptr, tbl.line_bytes);
                }
                std::string key = normalize_record_key(jp_lines);
                if (!has_visible_text(key)) continue;
                ++nonempty_recs;
                auto it = tbl.records.find(key);
                if (it != tbl.records.end()) {
                    ++matched_recs;
                    if (has_non_ascii(key)) ++matched_non_ascii_recs;
                    rec_matched[r] = 1;
                    rec_keys[r] = std::move(key);
                }
            }

            if (nonempty_recs == 0 || matched_recs < 2 || matched_non_ascii_recs == 0) continue;
            if (matched_recs * 4 < nonempty_recs) continue;
            if (matched_recs < 3 && matched_recs * 2 < nonempty_recs) continue;
            // Reject binary payloads whose slots contain arbitrary non-NUL bytes after a NUL terminator.
            if (num_recs < 8 && dirty_post_nul_slots > 0) continue;
            if (dirty_post_nul_slots * 10 > total_slots) continue;

            // Pick the best-matching source stream to preserve scene/context-specific translations
            // when identical Japanese lines have different translations in different chapters.
            const std::unordered_map<std::string, std::vector<std::string>>* best_stream = nullptr;
            size_t best_overlap = 0;
            for (const auto& st_map : tbl.stream_tables) {
                if (st_map.empty()) continue;
                size_t overlap = 0;
                for (size_t r = 0; r < num_recs; ++r) {
                    if (rec_matched[r] && st_map.find(rec_keys[r]) != st_map.end()) {
                        ++overlap;
                    }
                }
                if (overlap > best_overlap) {
                    best_overlap = overlap;
                    best_stream = &st_map;
                }
            }

            out.assign(data, data + len);
            for (size_t r = 0; r < num_recs; ++r) {
                if (!rec_matched[r]) continue;
                const std::vector<std::string>* zh_lines_ptr = nullptr;
                if (best_stream) {
                    auto sit = best_stream->find(rec_keys[r]);
                    if (sit != best_stream->end()) zh_lines_ptr = &sit->second;
                }
                if (!zh_lines_ptr) {
                    auto git = tbl.records.find(rec_keys[r]);
                    if (git != tbl.records.end()) zh_lines_ptr = &git->second;
                }
                if (!zh_lines_ptr) continue;

                size_t rec_off = r * rec_bytes;
                std::memset(out.data() + rec_off, 0, rec_bytes);
                const auto& zh_lines = *zh_lines_ptr;
                for (size_t l = 0; l < tbl.lpr && l < zh_lines.size(); ++l) {
                    auto enc = encode_text_to_bytes(zh_lines[l], tbl.line_bytes);
                    if (!enc.empty()) {
                        std::memcpy(out.data() + rec_off + l * tbl.line_bytes, enc.data(), enc.size());
                    }
                }
            }
            return true;
        }
        return false;
    }

    bool try_synthesize_crlf_stream_overlay(const uint8_t* data, size_t len, std::vector<uint8_t>& out) {
        if (!data || len < 4 || crlf_record_map_.empty()) return false;
        if (std::memchr(data, 0, len) != nullptr) return false;
        bool has_crlf = false;
        for (size_t i = 0; i + 1 < len; ++i) {
            if (data[i] == '\r' && data[i + 1] == '\n') {
                has_crlf = true;
                break;
            }
        }
        if (!has_crlf) return false;

        std::vector<std::pair<size_t, size_t>> slices;
        size_t pos = 0;
        bool trailing_crlf = false;
        while (pos < len) {
            size_t nl = pos;
            while (nl + 1 < len && !(data[nl] == '\r' && data[nl + 1] == '\n')) ++nl;
            if (nl + 1 < len && data[nl] == '\r' && data[nl + 1] == '\n') {
                slices.emplace_back(pos, nl - pos);
                pos = nl + 2;
                if (pos == len) trailing_crlf = true;
            } else {
                slices.emplace_back(pos, len - pos);
                pos = len;
            }
        }

        size_t nonempty = 0;
        size_t matched = 0;
        std::vector<const std::string*> mapped(slices.size(), nullptr);
        for (size_t i = 0; i < slices.size(); ++i) {
            if (slices[i].second == 0) continue;
            std::string jp = rmexe::cp932::decode_to_utf8(data + slices[i].first, slices[i].second);
            std::string key = normalize_record_key({jp});
            if (!has_visible_text(key)) continue;
            ++nonempty;
            auto it = crlf_record_map_.find(key);
            if (it != crlf_record_map_.end()) {
                ++matched;
                mapped[i] = &it->second;
            }
        }

        if (nonempty == 0 || matched == 0) return false;
        if (matched * 2 < nonempty || (matched < 3 && matched < nonempty)) return false;

        out.clear();
        out.reserve(len);
        for (size_t i = 0; i < slices.size(); ++i) {
            if (mapped[i]) {
                auto enc = encode_text_to_bytes(*mapped[i]);
                out.insert(out.end(), enc.begin(), enc.end());
            } else if (slices[i].second > 0) {
                out.insert(out.end(), data + slices[i].first, data + slices[i].first + slices[i].second);
            }
            if (i + 1 < slices.size() || trailing_crlf) {
                out.push_back('\r');
                out.push_back('\n');
            }
        }
        return true;
    }

    void compile_stream_overlay(const JsonValue& st) {
        const JsonValue* entries_val = st.get("entries");
        if (!entries_val || entries_val->type != JsonValue::Type::Array || entries_val->arr_val.empty()) {
            return;
        }

        size_t st_zh_count = 0;
        for (const auto& e : entries_val->arr_val) {
            if (e.type != JsonValue::Type::Object) continue;
            if (const JsonValue* zv = e.get("zh"); zv && entry_has_zh(*zv)) {
                ++st_zh_count;
            }
        }
        if (st_zh_count == 0) return;

        std::string fmt = st.get_str("format", "fixed");
        uint64_t jp_hash = parse_hex_u64(st.get_str("jp_fnv1a"));
        size_t orig_len = static_cast<size_t>(std::max<int64_t>(0, st.get_int("orig_len", 0)));

        std::vector<uint8_t> compiled;
        if (fmt == "fixed") {
            size_t line_bytes = static_cast<size_t>(std::max<int64_t>(1, st.get_int("line_bytes", 30)));
            size_t lpr = static_cast<size_t>(std::max<int64_t>(1, st.get_int("lines_per_record", 1)));

            size_t total_lines = 0;
            for (const auto& e : entries_val->arr_val) {
                if (e.type != JsonValue::Type::Object) continue;
                const JsonValue* jv = e.get("jp");
                if (lpr == 1) {
                    total_lines += 1;
                } else if (jv && jv->type == JsonValue::Type::Array && !jv->arr_val.empty()) {
                    total_lines += jv->arr_val.size();
                } else {
                    total_lines += lpr;
                }
            }

            size_t buf_len = std::max(orig_len, total_lines * line_bytes);
            compiled.assign(buf_len, 0);

            auto& rec_tbl = get_or_create_fixed_table(line_bytes, lpr);
            std::unordered_map<std::string, std::vector<std::string>> stream_rec_map;
            size_t line_slot = 0;
            for (const auto& e : entries_val->arr_val) {
                if (e.type != JsonValue::Type::Object) continue;
                const JsonValue* jv = e.get("jp");
                const JsonValue* zv = e.get("zh");
                bool use_zh = (zv && entry_has_zh(*zv));

                if (lpr == 1) {
                    std::string jp_str = (jv && jv->type == JsonValue::Type::String) ? jv->str_val : "";
                    std::string line_str = use_zh
                        ? ((zv->type == JsonValue::Type::String) ? zv->str_val : "")
                        : jp_str;
                    if (use_zh) {
                        std::string key = normalize_record_key({jp_str});
                        if (has_visible_text(key)) {
                            stream_rec_map.try_emplace(key, std::vector<std::string>{line_str});
                            rec_tbl.records.try_emplace(std::move(key), std::vector<std::string>{line_str});
                        }
                    }
                    auto enc = encode_text_to_bytes(line_str, line_bytes);
                    if (!enc.empty() && line_slot * line_bytes + enc.size() <= compiled.size()) {
                        std::memcpy(compiled.data() + line_slot * line_bytes, enc.data(), enc.size());
                    }
                    ++line_slot;
                } else {
                    size_t rec_lines = (jv && jv->type == JsonValue::Type::Array && !jv->arr_val.empty())
                        ? jv->arr_val.size()
                        : lpr;
                    std::vector<std::string> jp_rec;
                    std::vector<std::string> zh_rec;
                    if (use_zh && rec_lines == lpr) {
                        jp_rec.resize(lpr);
                        zh_rec.resize(lpr);
                    }
                    for (size_t l = 0; l < rec_lines; ++l) {
                        std::string jp_line;
                        if (jv && jv->type == JsonValue::Type::Array && l < jv->arr_val.size() &&
                            jv->arr_val[l].type == JsonValue::Type::String) {
                            jp_line = jv->arr_val[l].str_val;
                        }
                        std::string line_str;
                        if (use_zh) {
                            if (zv->type == JsonValue::Type::Array && l < zv->arr_val.size() &&
                                zv->arr_val[l].type == JsonValue::Type::String) {
                                line_str = zv->arr_val[l].str_val;
                            }
                            if (rec_lines == lpr) {
                                jp_rec[l] = jp_line;
                                zh_rec[l] = line_str;
                            }
                        } else {
                            line_str = jp_line;
                        }
                        auto enc = encode_text_to_bytes(line_str, line_bytes);
                        if (!enc.empty() && line_slot * line_bytes + enc.size() <= compiled.size()) {
                            std::memcpy(compiled.data() + line_slot * line_bytes, enc.data(), enc.size());
                        }
                        ++line_slot;
                    }
                    if (use_zh && rec_lines == lpr) {
                        std::string key = normalize_record_key(jp_rec);
                        if (has_visible_text(key)) {
                            stream_rec_map.try_emplace(key, zh_rec);
                            rec_tbl.records.try_emplace(std::move(key), std::move(zh_rec));
                        }
                    }
                }
            }
            if (!stream_rec_map.empty()) {
                rec_tbl.stream_tables.push_back(std::move(stream_rec_map));
            }
        } else if (fmt == "crlf") {
            bool trailing_crlf = st.get_bool("trailing_crlf", false);
            for (size_t i = 0; i < entries_val->arr_val.size(); ++i) {
                const auto& e = entries_val->arr_val[i];
                if (e.type != JsonValue::Type::Object) continue;
                std::string jp = e.get_str("jp");
                std::string zh = e.get_str("zh");
                if (!zh.empty() && !jp.empty()) {
                    std::string key = normalize_record_key({jp});
                    if (has_visible_text(key)) {
                        crlf_record_map_.try_emplace(std::move(key), zh);
                    }
                }
                std::string txt = zh.empty() ? jp : zh;
                auto enc = encode_text_to_bytes(txt);
                compiled.insert(compiled.end(), enc.begin(), enc.end());
                if (i + 1 < entries_val->arr_val.size() || trailing_crlf) {
                    compiled.push_back('\r');
                    compiled.push_back('\n');
                }
            }
        } else {
            return;
        }

        translated_count_ += st_zh_count;
        if (jp_hash != 0) {
            stream_overlays_[jp_hash] = std::move(compiled);
        }
    }

    bool try_cp_to_cp932(uint32_t cp, uint8_t& b0, uint8_t& b1, int& out_len) {
        if (cp < 0x80u) {
            b0 = static_cast<uint8_t>(cp);
            b1 = 0;
            out_len = 1;
            return true;
        }
        if (cp >= 0xFF61u && cp <= 0xFF9Fu) {
            b0 = static_cast<uint8_t>(0xA1u + (cp - 0xFF61u));
            b1 = 0;
            out_len = 1;
            return true;
        }

        auto cit = cp932_cache_.find(cp);
        if (cit != cp932_cache_.end()) {
            uint32_t packed = cit->second;
            if (packed == 0xFFFFFFFFu) return false;
            b0 = static_cast<uint8_t>((packed >> 8) & 0xFFu);
            b1 = static_cast<uint8_t>(packed & 0xFFu);
            out_len = 2;
            return true;
        }

        uint8_t tb0 = 0, tb1 = 0;
        int conv_len = 0;
        // Forbid trail byte 0x81 so adjacent 2-byte characters can never form a
        // cross-character 0x81 0x8F ('￥') sentinel in byte-wise CpCanvas.MesRead(),
        // while keeping genuine '￥' (0x81 0x8F) and '＄' (0x81 0x90) intact.
        if (rmexe::cp932::encode_codepoint(cp, tb0, tb1, conv_len) &&
            conv_len == 2 &&
            is_sjis_lead(tb0) &&
            tb1 >= 0x40u && tb1 != 0x7Fu && tb1 != 0x81u && tb1 <= 0xFCu) {
            b0 = tb0;
            b1 = tb1;
            out_len = 2;
            cp932_cache_[cp] = (static_cast<uint32_t>(b0) << 8) | static_cast<uint32_t>(b1);
            return true;
        }
        cp932_cache_[cp] = 0xFFFFFFFFu;
        return false;
    }

    bool encode_codepoint_superset(uint32_t cp, uint8_t& b0, uint8_t& b1, int& out_len) {
        if (try_cp_to_cp932(cp, b0, b1, out_len)) {
            return true;
        }
        auto it = ext_cp_to_pair_.find(cp);
        if (it != ext_cp_to_pair_.end()) {
            b0 = static_cast<uint8_t>((it->second >> 8) & 0xFFu);
            b1 = static_cast<uint8_t>(it->second & 0xFFu);
            out_len = 2;
            return true;
        }

        // Allocate deterministic slot from 18 extended lead bytes x 189 trail bytes
        // (0x40..0x7E, 0x80, 0x82..0xFE = 3,402 slots, excluding 0x7F and 0x81).
        static constexpr uint32_t kNumTrails = 189;
        static constexpr uint32_t kMaxSlots = 18u * kNumTrails;
        if (next_ext_slot_ >= kMaxSlots) return false;

        uint32_t slot = next_ext_slot_++;
        uint8_t lb = kExtLeadBytes[slot / kNumTrails];
        uint32_t t_idx = slot % kNumTrails;
        uint8_t tb = (t_idx < 63u) ? static_cast<uint8_t>(0x40u + t_idx)
                   : (t_idx == 63u) ? static_cast<uint8_t>(0x80u)
                   : static_cast<uint8_t>(0x82u + (t_idx - 64u));
        uint16_t pair = (static_cast<uint16_t>(lb) << 8) | static_cast<uint16_t>(tb);
        ext_cp_to_pair_[cp] = pair;
        ext_pair_to_cp_[pair] = cp;
        b0 = lb;
        b1 = tb;
        out_len = 2;
        return true;
    }
};

} // namespace rmexe::loc
