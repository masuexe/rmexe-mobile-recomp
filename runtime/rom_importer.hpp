#pragma once

// ============================================================================
// runtime/rom_importer.hpp
// Cross-platform ROM auto-classifier & importer (.zip / .jar / .sp / folder)
// Shared by Android (SAF), iOS (UIDocumentPicker), and Desktop (drag & drop /
// native file picker). Depends only on C++20 STL + zlib.
// ============================================================================

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace rmexe::rom_import {

enum class RomSlot : int {
    Auto = -1,
    PoN_JP = 0, // assets/PoN_jp/bin/PoN.jar & assets/PoN_jp/sp/PoN.sp
    PoN_EN = 1, // assets/PoN/bin/PoN.jar    & assets/PoN/sp/PoN.sp
    LoN_JP = 2, // assets/LoN_jp/bin/LoN.jar & assets/LoN_jp/sp/LoN.sp
    LoN_EN = 3, // assets/LoN/bin/LoN.jar    & assets/LoN/sp/LoN.sp
};

struct SlotMeta {
    RomSlot slot;
    const char* label;
    const char* jar_rel;
    const char* sp_rel;
    const char* jar_name;
    const char* sp_name;
    bool is_lon;
    bool is_en;
};

inline const SlotMeta& slot_meta(RomSlot slot) {
    static const SlotMeta kSlots[4] = {
        {RomSlot::PoN_JP, "PON JP", "assets/PoN_jp/bin/PoN.jar", "assets/PoN_jp/sp/PoN.sp", "PON.JAR", "PON.SP", false, false},
        {RomSlot::PoN_EN, "PON EN", "assets/PoN/bin/PoN.jar",    "assets/PoN/sp/PoN.sp",    "PON.JAR", "PON.SP", false, true},
        {RomSlot::LoN_JP, "LON JP", "assets/LoN_jp/bin/LoN.jar", "assets/LoN_jp/sp/LoN.sp", "LON.JAR", "LON.SP", true,  false},
        {RomSlot::LoN_EN, "LON EN", "assets/LoN/bin/LoN.jar",    "assets/LoN/sp/LoN.sp",    "LON.JAR", "LON.SP", true,  true},
    };
    int idx = static_cast<int>(slot);
    if (idx < 0 || idx > 3) idx = 0;
    return kSlots[idx];
}

inline RomSlot make_slot(bool is_lon, bool is_en) {
    if (!is_lon && !is_en) return RomSlot::PoN_JP;
    if (!is_lon && is_en) return RomSlot::PoN_EN;
    if (is_lon && !is_en) return RomSlot::LoN_JP;
    return RomSlot::LoN_EN;
}

struct ImportResult {
    int imported_jars = 0;
    int imported_sps = 0;
    int ignored_files = 0;
    int errors = 0;
    bool slot_jar_imported[4] = {false, false, false, false};
    bool slot_sp_imported[4] = {false, false, false, false};
    std::string summary;
};

namespace detail {

constexpr size_t kMaxSingleRomBytes = 32u * 1024u * 1024u;
constexpr size_t kMinSpBytes = 410629u;
constexpr size_t kMaxSpBytes = 4u * 1024u * 1024u;

inline std::string to_lower(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

inline bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline bool read_file_bytes(const std::filesystem::path& path, std::vector<uint8_t>& out, size_t max_bytes = 64u * 1024u * 1024u) {
    std::error_code ec;
    auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz == 0 || sz > max_bytes) return false;
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.resize(static_cast<size_t>(sz));
    f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
    return f.good() || static_cast<size_t>(f.gcount()) == static_cast<size_t>(sz);
}

inline bool write_file_bytes_atomic(const std::filesystem::path& dst, const uint8_t* data, size_t size) {
    std::error_code ec;
    std::filesystem::create_directories(dst.parent_path(), ec);
    std::filesystem::path tmp = dst;
    tmp += ".rmexe_tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        f.flush();
        if (!f.good()) {
            f.close();
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, dst, ec);
    if (ec) {
        // On Windows rename may fail if destination exists; remove and retry.
        std::error_code ec2;
        std::filesystem::remove(dst, ec2);
        ec.clear();
        std::filesystem::rename(tmp, dst, ec);
        if (ec) {
            std::filesystem::copy_file(tmp, dst, std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(tmp, ec2);
            return !ec;
        }
    }
    return true;
}

struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint32_t comp_size = 0;
    uint32_t uncomp_size = 0;
    uint32_t local_header_offset = 0;
};

inline bool parse_zip_directory(const std::vector<uint8_t>& buf, std::vector<ZipEntry>& entries) {
    entries.clear();
    if (buf.size() < 22) return false;

    // 1. Locate End of Central Directory (EOCD: PK\x05\x06) scanning from the end.
    size_t min_pos = (buf.size() > 65557u) ? (buf.size() - 65557u) : 0u;
    size_t eocd = std::string::npos;
    for (size_t pos = buf.size() - 22; ; --pos) {
        if (buf[pos] == 'P' && buf[pos + 1] == 'K' && buf[pos + 2] == 0x05 && buf[pos + 3] == 0x06) {
            uint16_t comment_len = rd16(buf.data() + pos + 20);
            if (pos + 22u + comment_len <= buf.size()) {
                eocd = pos;
                break;
            }
        }
        if (pos == min_pos) break;
    }

    if (eocd != std::string::npos) {
        uint16_t total_entries = rd16(buf.data() + eocd + 10);
        uint32_t cd_size = rd32(buf.data() + eocd + 12);
        uint32_t cd_offset = rd32(buf.data() + eocd + 16);
        if (static_cast<uint64_t>(cd_offset) + cd_size <= buf.size()) {
            size_t pos = cd_offset;
            size_t end = cd_offset + cd_size;
            for (uint16_t i = 0; i < total_entries && pos + 46 <= end; ++i) {
                if (buf[pos] != 'P' || buf[pos + 1] != 'K' || buf[pos + 2] != 0x01 || buf[pos + 3] != 0x02) {
                    break;
                }
                uint16_t method = rd16(buf.data() + pos + 10);
                uint32_t comp_size = rd32(buf.data() + pos + 20);
                uint32_t uncomp_size = rd32(buf.data() + pos + 24);
                uint16_t name_len = rd16(buf.data() + pos + 28);
                uint16_t extra_len = rd16(buf.data() + pos + 30);
                uint16_t comment_len = rd16(buf.data() + pos + 32);
                uint32_t local_off = rd32(buf.data() + pos + 42);
                if (pos + 46u + name_len + extra_len + comment_len > end) break;
                ZipEntry e;
                e.name.assign(reinterpret_cast<const char*>(buf.data() + pos + 46), name_len);
                e.method = method;
                e.comp_size = comp_size;
                e.uncomp_size = uncomp_size;
                e.local_header_offset = local_off;
                entries.push_back(std::move(e));
                pos += 46u + name_len + extra_len + comment_len;
            }
            if (!entries.empty()) return true;
        }
    }

    // 2. Fallback: scan local file headers (PK\x03\x04) when no EOCD is present.
    size_t pos = 0;
    while (pos + 30 <= buf.size()) {
        if (buf[pos] != 'P' || buf[pos + 1] != 'K' || buf[pos + 2] != 0x03 || buf[pos + 3] != 0x04) {
            break;
        }
        uint16_t flags = rd16(buf.data() + pos + 6);
        uint16_t method = rd16(buf.data() + pos + 8);
        uint32_t comp_size = rd32(buf.data() + pos + 18);
        uint32_t uncomp_size = rd32(buf.data() + pos + 22);
        uint16_t name_len = rd16(buf.data() + pos + 26);
        uint16_t extra_len = rd16(buf.data() + pos + 28);
        if ((flags & 0x08u) != 0 && comp_size == 0) break;
        size_t data_off = pos + 30u + name_len + extra_len;
        if (data_off + comp_size > buf.size()) break;
        ZipEntry e;
        e.name.assign(reinterpret_cast<const char*>(buf.data() + pos + 30), name_len);
        e.method = method;
        e.comp_size = comp_size;
        e.uncomp_size = uncomp_size;
        e.local_header_offset = static_cast<uint32_t>(pos);
        entries.push_back(std::move(e));
        pos = data_off + comp_size;
    }
    return !entries.empty();
}

inline bool extract_zip_entry(const std::vector<uint8_t>& buf, const ZipEntry& e, std::vector<uint8_t>& out) {
    out.clear();
    if (e.uncomp_size > kMaxSingleRomBytes) return false;
    if (static_cast<uint64_t>(e.local_header_offset) + 30u > buf.size()) return false;
    size_t lh = e.local_header_offset;
    if (buf[lh] != 'P' || buf[lh + 1] != 'K' || buf[lh + 2] != 0x03 || buf[lh + 3] != 0x04) {
        return false;
    }
    uint16_t name_len = rd16(buf.data() + lh + 26);
    uint16_t extra_len = rd16(buf.data() + lh + 28);
    size_t data_off = lh + 30u + name_len + extra_len;
    if (data_off + e.comp_size > buf.size()) return false;

    if (e.method == 0) {
        out.assign(buf.begin() + static_cast<std::ptrdiff_t>(data_off),
                   buf.begin() + static_cast<std::ptrdiff_t>(data_off + e.comp_size));
        return true;
    }
    if (e.method != 8) return false;

    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(buf.data() + data_off);
    zs.avail_in = static_cast<uInt>(e.comp_size);

    out.reserve(std::min<size_t>(e.uncomp_size > 0 ? e.uncomp_size : 65536u, kMaxSingleRomBytes));
    uint8_t chunk[32768];
    int ret = Z_OK;
    while (ret == Z_OK) {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        ret = inflate(&zs, Z_NO_FLUSH);
        size_t produced = sizeof(chunk) - zs.avail_out;
        if (out.size() + produced > kMaxSingleRomBytes) {
            inflateEnd(&zs);
            out.clear();
            return false;
        }
        out.insert(out.end(), chunk, chunk + produced);
    }
    inflateEnd(&zs);
    return ret == Z_STREAM_END;
}

inline bool is_ignored_path(const std::string& raw_path) {
    std::string low = to_lower(raw_path);
    std::replace(low.begin(), low.end(), '\\', '/');
    if (low.empty() || low.back() == '/') return true;
    if (low.find("__macosx/") != std::string::npos) return true;
    size_t slash = low.find_last_of('/');
    std::string fname = (slash == std::string::npos) ? low : low.substr(slash + 1);
    if (fname.empty() || fname[0] == '.') return true;
    if (ends_with(fname, ".orig.sp")) return true;
    return false;
}

enum class LangHint {
    Unknown,
    JP,
    EN,
    CanonicalBareEN, // e.g. .../PoN/sp/PoN.sp without explicit _en/_jp tag
};

inline LangHint detect_lang_from_path(const std::string& raw_path) {
    std::string low = to_lower(raw_path);
    std::replace(low.begin(), low.end(), '\\', '/');

    std::vector<std::string> segs;
    size_t start = 0;
    while (start <= low.size()) {
        size_t pos = low.find('/', start);
        if (pos == std::string::npos) {
            if (start < low.size()) segs.push_back(low.substr(start));
            break;
        }
        if (pos > start) segs.push_back(low.substr(start, pos - start));
        start = pos + 1;
    }

    for (const std::string& seg : segs) {
        if (seg == "pon_jp" || seg == "lon_jp" || seg == "jp" || seg == "ja" || seg == "japanese" ||
            seg.find("_jp") != std::string::npos || seg.find("-jp") != std::string::npos ||
            seg.find("(jp)") != std::string::npos || seg.find("jpn") != std::string::npos) {
            return LangHint::JP;
        }
        if (seg == "pon_en" || seg == "lon_en" || seg == "en" || seg == "eng" || seg == "english" ||
            seg.find("_en") != std::string::npos || seg.find("-en") != std::string::npos ||
            seg.find("(en)") != std::string::npos) {
            return LangHint::EN;
        }
    }

    // Canonical EN folder structure: .../PoN/bin/PoN.jar, .../PoN/sp/PoN.sp, .../LoN/bin/..., .../LoN/sp/...
    if (segs.size() >= 3) {
        const std::string& parent = segs[segs.size() - 2];
        const std::string& grand = segs[segs.size() - 3];
        if ((parent == "bin" || parent == "sp") && (grand == "pon" || grand == "lon")) {
            return LangHint::CanonicalBareEN;
        }
    }
    return LangHint::Unknown;
}

inline int detect_game_from_path(const std::string& raw_path) {
    // Returns 0 for PoN, 1 for LoN, -1 for unknown.
    std::string low = to_lower(raw_path);
    std::replace(low.begin(), low.end(), '\\', '/');
    bool has_pon = (low.find("pon") != std::string::npos || low.find("phantom") != std::string::npos);
    bool has_lon = (low.find("lon") != std::string::npos || low.find("legend") != std::string::npos);
    if (has_pon && !has_lon) return 0;
    if (has_lon && !has_pon) return 1;
    return -1;
}

struct ClassifiedJar {
    bool valid = false;
    bool is_lon = false;
    bool is_en = false;
    bool lang_confident = false;
};

inline ClassifiedJar classify_jar_bytes(const std::vector<uint8_t>& buf,
                                        const std::string& hint_path,
                                        RomSlot preferred_slot) {
    ClassifiedJar out;
    std::vector<ZipEntry> entries;
    if (!parse_zip_directory(buf, entries)) return out;

    bool has_appmain = false;
    bool has_mail = false;
    const ZipEntry* sys_mes2 = nullptr;

    for (const auto& e : entries) {
        std::string low = to_lower(e.name);
        if (low == "app/appmain.class") has_appmain = true;
        else if (low == "app/mail.class") has_mail = true;
        else if (low == "data/new/sys_mes2.dat") sys_mes2 = &e;
    }

    if (!has_appmain && !sys_mes2) return out;
    out.valid = true;

    if (has_mail) {
        out.is_lon = false;
    } else if (has_appmain) {
        out.is_lon = true;
    } else {
        int pg = detect_game_from_path(hint_path);
        if (pg >= 0) out.is_lon = (pg == 1);
        else if (preferred_slot != RomSlot::Auto) out.is_lon = slot_meta(preferred_slot).is_lon;
    }

    // Exact same JP vs EN check as DojaRuntime::init (data/new/sys_mes2.dat).
    if (sys_mes2) {
        std::vector<uint8_t> sm2;
        if (extract_zip_entry(buf, *sys_mes2, sm2) && !sm2.empty()) {
            size_t check_n = std::min<size_t>(sm2.size(), 90);
            bool has_non_ascii = false;
            bool has_ascii_alpha = false;
            for (size_t i = 0; i < check_n; ++i) {
                uint8_t b = sm2[i];
                if (b >= 0x80u) {
                    has_non_ascii = true;
                    break;
                }
                if ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z')) {
                    has_ascii_alpha = true;
                }
            }
            if (has_non_ascii) {
                out.is_en = false;
                out.lang_confident = true;
            } else if (has_ascii_alpha) {
                out.is_en = true;
                out.lang_confident = true;
            }
        }
    }

    if (!out.lang_confident) {
        LangHint lh = detect_lang_from_path(hint_path);
        if (lh == LangHint::JP) {
            out.is_en = false;
            out.lang_confident = true;
        } else if (lh == LangHint::EN || lh == LangHint::CanonicalBareEN) {
            out.is_en = true;
            out.lang_confident = true;
        } else if (preferred_slot != RomSlot::Auto && slot_meta(preferred_slot).is_lon == out.is_lon) {
            out.is_en = slot_meta(preferred_slot).is_en;
        } else {
            out.is_en = false;
        }
    }
    return out;
}

struct ClassifiedSp {
    bool valid = false;
    bool is_lon = false;
    bool is_en = false;
    bool lang_confident = false;
};

inline ClassifiedSp classify_sp_bytes(const std::vector<uint8_t>& buf,
                                      const std::string& hint_path,
                                      RomSlot preferred_slot,
                                      int sibling_jar_lang_for_game /* -1=none, 0=JP, 1=EN */) {
    ClassifiedSp out;
    if (buf.size() < kMinSpBytes || buf.size() > kMaxSpBytes) return out;

    size_t off = (buf.size() % 100u == 64u) ? 64u : 0u;
    if (off + 410624u + 5u > buf.size()) return out;

    std::string ver(reinterpret_cast<const char*>(buf.data() + off + 410624u), 5);
    if (ver == "10000") {
        out.valid = true;
        out.is_lon = false;
    } else if (ver == "10001") {
        out.valid = true;
        out.is_lon = true;
    } else {
        return out;
    }

    // 1. Explicit unambiguous path hint (_jp / _en / japanese / english).
    LangHint lh = detect_lang_from_path(hint_path);
    if (lh == LangHint::JP) {
        out.is_en = false;
        out.lang_confident = true;
        return out;
    }
    if (lh == LangHint::EN) {
        out.is_en = true;
        out.lang_confident = true;
        return out;
    }

    // 2. Content heuristic: count 4+ consecutive ASCII letters in the 410,624-byte ScratchPad body.
    //    Measured on real ROMs: PoN_jp=662, LoN_jp=558 vs PoN_en=1486, LoN_en=1484.
    //    Checked BEFORE bare folder name PoN/sp/ so a JP ROM placed in PoN/sp/ is still classified JP.
    size_t words4 = 0;
    size_t run = 0;
    for (size_t i = off; i < off + 410624u; ++i) {
        uint8_t c = buf[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            ++run;
        } else {
            if (run >= 4) ++words4;
            run = 0;
        }
    }
    if (run >= 4) ++words4;

    if (words4 >= 1050u) {
        out.is_en = true;
        out.lang_confident = true;
        return out;
    }
    if (words4 >= 200u && words4 <= 900u) {
        out.is_en = false;
        out.lang_confident = true;
        return out;
    }

    // 3. Canonical bare folder structure (assets/PoN/sp/PoN.sp) when content is sparse/synthetic.
    if (lh == LangHint::CanonicalBareEN) {
        out.is_en = true;
        out.lang_confident = true;
        return out;
    }

    // 4. Sibling JAR in the same batch/zip for this game.
    if (sibling_jar_lang_for_game == 0 || sibling_jar_lang_for_game == 1) {
        out.is_en = (sibling_jar_lang_for_game == 1);
        out.lang_confident = true;
        return out;
    }

    // 5. Preferred slot fallback (when tapping a specific card).
    if (preferred_slot != RomSlot::Auto && slot_meta(preferred_slot).is_lon == out.is_lon) {
        out.is_en = slot_meta(preferred_slot).is_en;
        return out;
    }

    out.is_en = false;
    return out;
}

struct PendingSp {
    std::string hint_path;
    std::vector<uint8_t> bytes;
};

struct ImportState {
    std::filesystem::path dest_root;
    RomSlot preferred_slot = RomSlot::Auto;
    ImportResult result;
    // Track JAR languages imported per game (0=PoN, 1=LoN): -1=none, 0=JP, 1=EN, 2=both
    int batch_jar_lang[2] = {-1, -1};
    std::vector<PendingSp> pending_sps;

    void record_jar_lang(bool is_lon, bool is_en) {
        int g = is_lon ? 1 : 0;
        int l = is_en ? 1 : 0;
        if (batch_jar_lang[g] == -1) batch_jar_lang[g] = l;
        else if (batch_jar_lang[g] != l) batch_jar_lang[g] = 2;
    }

    void import_jar_buffer(const std::vector<uint8_t>& buf, const std::string& hint_path) {
        ClassifiedJar cj = classify_jar_bytes(buf, hint_path, preferred_slot);
        if (!cj.valid) {
            ++result.ignored_files;
            return;
        }
        RomSlot slot = make_slot(cj.is_lon, cj.is_en);
        const SlotMeta& meta = slot_meta(slot);
        std::filesystem::path dst = dest_root / meta.jar_rel;
        if (write_file_bytes_atomic(dst, buf.data(), buf.size())) {
            ++result.imported_jars;
            result.slot_jar_imported[static_cast<int>(slot)] = true;
            record_jar_lang(cj.is_lon, cj.is_en);
        } else {
            ++result.errors;
        }
    }

    void process_buffer(std::vector<uint8_t>&& buf, const std::string& hint_path, int depth) {
        if (is_ignored_path(hint_path) || buf.empty()) {
            ++result.ignored_files;
            return;
        }

        // Check if ZIP magic (PK\x03\x04): could be either a game .jar or an outer .zip archive!
        bool is_zip_magic = (buf.size() >= 4 && buf[0] == 'P' && buf[1] == 'K' && buf[2] == 0x03 && buf[3] == 0x04);
        if (is_zip_magic) {
            ClassifiedJar as_jar = classify_jar_bytes(buf, hint_path, preferred_slot);
            if (as_jar.valid) {
                import_jar_buffer(buf, hint_path);
                return;
            }
            if (depth >= 2) {
                ++result.ignored_files;
                return;
            }
            std::vector<ZipEntry> entries;
            if (!parse_zip_directory(buf, entries)) {
                ++result.ignored_files;
                return;
            }
            bool any_relevant = false;
            for (const auto& e : entries) {
                if (is_ignored_path(e.name)) continue;
                std::string low = to_lower(e.name);
                if (!ends_with(low, ".jar") && !ends_with(low, ".sp") && !ends_with(low, ".zip")) {
                    continue;
                }
                any_relevant = true;
                std::vector<uint8_t> inner;
                if (extract_zip_entry(buf, e, inner)) {
                    process_buffer(std::move(inner), e.name, depth + 1);
                } else {
                    ++result.errors;
                }
            }
            if (!any_relevant) {
                ++result.ignored_files;
            }
            return;
        }

        // Otherwise check if it's a valid ScratchPad (.sp).
        if (buf.size() >= kMinSpBytes && buf.size() <= kMaxSpBytes) {
            size_t off = (buf.size() % 100u == 64u) ? 64u : 0u;
            if (off + 410624u + 5u <= buf.size()) {
                std::string ver(reinterpret_cast<const char*>(buf.data() + off + 410624u), 5);
                if (ver == "10000" || ver == "10001") {
                    pending_sps.push_back(PendingSp{hint_path, std::move(buf)});
                    return;
                }
            }
        }

        ++result.ignored_files;
    }

    void process_path(const std::filesystem::path& p, int depth) {
        std::error_code ec;
        if (std::filesystem::is_directory(p, ec)) {
            if (depth > 4) return;
            for (const auto& entry : std::filesystem::directory_iterator(p, ec)) {
                if (ec) break;
                process_path(entry.path(), depth + 1);
            }
            return;
        }
        if (!std::filesystem::is_regular_file(p, ec)) {
            ++result.ignored_files;
            return;
        }
        std::string hint = p.generic_string();
        if (is_ignored_path(hint)) {
            ++result.ignored_files;
            return;
        }
        std::vector<uint8_t> buf;
        if (!read_file_bytes(p, buf)) {
            ++result.ignored_files;
            return;
        }
        process_buffer(std::move(buf), hint, 0);
    }

    void flush_pending_sps() {
        for (const auto& item : pending_sps) {
            size_t off = (item.bytes.size() % 100u == 64u) ? 64u : 0u;
            std::string ver(reinterpret_cast<const char*>(item.bytes.data() + off + 410624u), 5);
            int g = (ver == "10001") ? 1 : 0;
            int sibling_lang = (batch_jar_lang[g] == 0 || batch_jar_lang[g] == 1) ? batch_jar_lang[g] : -1;

            ClassifiedSp cs = classify_sp_bytes(item.bytes, item.hint_path, preferred_slot, sibling_lang);
            if (!cs.valid) {
                ++result.ignored_files;
                continue;
            }
            RomSlot slot = make_slot(cs.is_lon, cs.is_en);
            const SlotMeta& meta = slot_meta(slot);
            std::filesystem::path dst = dest_root / meta.sp_rel;
            if (write_file_bytes_atomic(dst, item.bytes.data(), item.bytes.size())) {
                ++result.imported_sps;
                result.slot_sp_imported[static_cast<int>(slot)] = true;
            } else {
                ++result.errors;
            }
        }
        pending_sps.clear();
    }

    void build_summary() {
        int total = result.imported_jars + result.imported_sps;
        if (total == 0) {
            if (result.errors > 0) {
                result.summary = "IMPORT FAILED (WRITE OR ZIP ERROR)";
            } else {
                result.summary = "NO VALID PON/LON .JAR/.SP/.ZIP FOUND";
            }
            return;
        }

        std::vector<int> touched;
        for (int s = 0; s < 4; ++s) {
            if (result.slot_jar_imported[s] || result.slot_sp_imported[s]) {
                touched.push_back(s);
            }
        }

        if (touched.size() == 1) {
            int s = touched[0];
            const SlotMeta& m = slot_meta(static_cast<RomSlot>(s));
            std::error_code ec;
            bool has_jar = std::filesystem::is_regular_file(dest_root / m.jar_rel, ec);
            bool has_sp = std::filesystem::is_regular_file(dest_root / m.sp_rel, ec);
            if (has_jar && has_sp) {
                result.summary = std::string("IMPORTED ") + m.label + " (READY TO PLAY!)";
            } else if (has_jar && !has_sp) {
                result.summary = std::string("IMPORTED ") + m.label + " JAR - NOW SELECT " + m.sp_name;
            } else if (!has_jar && has_sp) {
                result.summary = std::string("IMPORTED ") + m.label + " SP - NOW SELECT " + m.jar_name;
            } else {
                result.summary = std::string("IMPORTED ") + m.label;
            }
            return;
        }

        result.summary = "IMPORTED " + std::to_string(result.imported_jars) + " JAR + " +
                         std::to_string(result.imported_sps) + " SP";
        int ready_cnt = 0;
        std::error_code ec;
        for (int s : touched) {
            const SlotMeta& m = slot_meta(static_cast<RomSlot>(s));
            if (std::filesystem::is_regular_file(dest_root / m.jar_rel, ec) &&
                std::filesystem::is_regular_file(dest_root / m.sp_rel, ec)) {
                ++ready_cnt;
            }
        }
        if (ready_cnt > 0) {
            result.summary += " (" + std::to_string(ready_cnt) + " READY!)";
        }
    }
};

} // namespace detail

inline ImportResult import_rom_paths(const std::vector<std::string>& input_paths,
                                     const std::string& dest_root,
                                     RomSlot preferred_slot = RomSlot::Auto) {
    detail::ImportState st;
    st.dest_root = dest_root.empty() ? std::filesystem::current_path() : std::filesystem::path(dest_root);
    st.preferred_slot = preferred_slot;

    for (const std::string& raw : input_paths) {
        if (raw.empty()) continue;
        st.process_path(std::filesystem::path(raw), 0);
    }
    st.flush_pending_sps();
    st.build_summary();
    return st.result;
}

// Detect whether a PoN/LoN .jar has the TREZ upgrade patch applied (EN or JP v1.1+):
// LoN adds data/new/haikei.dat; both PoN and LoN add field "bas_max_flg" to app/CpCanvas.class.
inline bool jar_bytes_have_trez_upgrade_patch(const std::vector<uint8_t>& buf) {
    std::vector<detail::ZipEntry> entries;
    if (!detail::parse_zip_directory(buf, entries)) return false;

    const detail::ZipEntry* cp_canvas = nullptr;
    for (const auto& e : entries) {
        std::string low = detail::to_lower(e.name);
        if (low == "data/new/haikei.dat") return true;
        if (low == "app/cpcanvas.class") cp_canvas = &e;
    }
    if (!cp_canvas) return false;

    std::vector<uint8_t> cls_bytes;
    if (!detail::extract_zip_entry(buf, *cp_canvas, cls_bytes)) return false;
    static constexpr char kMarker[] = "bas_max_flg";
    const auto* beg = cls_bytes.data();
    const auto* end = beg + cls_bytes.size();
    return std::search(beg, end,
                       reinterpret_cast<const uint8_t*>(kMarker),
                       reinterpret_cast<const uint8_t*>(kMarker) + (sizeof(kMarker) - 1)) != end;
}

inline bool jar_has_trez_upgrade_patch(const std::filesystem::path& jar_path) {
    std::vector<uint8_t> buf;
    if (!detail::read_file_bytes(jar_path, buf, detail::kMaxSingleRomBytes)) return false;
    return jar_bytes_have_trez_upgrade_patch(buf);
}

} // namespace rmexe::rom_import
