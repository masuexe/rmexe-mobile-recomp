#include "localization.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace loc = rmexe::loc;

namespace {

int g_failures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    } else {
        std::cout << "[PASS] " << msg << "\n";
    }
}

void write_fixed_slot(std::vector<uint8_t>& buf, size_t offset, size_t line_bytes, const std::string& utf8, uint8_t trailing_ctrl = 0) {
    auto enc = rmexe::cp932::encode_from_utf8(utf8);
    size_t n = std::min(enc.size(), line_bytes);
    if (n > 0) {
        std::memcpy(buf.data() + offset, enc.data(), n);
    }
    if (trailing_ctrl != 0 && n < line_bytes) {
        buf[offset + n] = trailing_ctrl;
    }
}

std::string decode_slot(const loc::LocalizationManager& mgr, const std::vector<uint8_t>& buf, size_t offset, size_t line_bytes) {
    return mgr.decode_bytes_to_utf8(
        buf.data() + offset,
        line_bytes,
        [](const uint8_t* p, size_t l) { return rmexe::cp932::decode_to_utf8(p, l); }
    );
}

std::string hex_u64(uint64_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), "0x%016llx", static_cast<unsigned long long>(v));
    return std::string(b);
}

} // namespace

int main() {
    std::error_code ec;
    fs::path tmp_path = fs::temp_directory_path(ec) / "rmexe_test_localization_pack.json";

    // Build a synthetic vanilla fixed(30, 3) stream of 3 records (270 bytes)
    std::vector<uint8_t> vanilla_sp11(270, 0);
    write_fixed_slot(vanilla_sp11, 0 * 90 + 0, 30, "熱斗くん、メールが届いたよ！");
    write_fixed_slot(vanilla_sp11, 1 * 90 + 0, 30, "ダウンロード可能なシナリオが");
    write_fixed_slot(vanilla_sp11, 1 * 90 + 30, 30, "配信されています。");
    write_fixed_slot(vanilla_sp11, 2 * 90 + 0, 30, "セーブしますか？");
    write_fixed_slot(vanilla_sp11, 2 * 90 + 60, 30, "　はい　　　　いいえ");
    std::string vanilla_hash = hex_u64(loc::fnv1a_64(vanilla_sp11.data(), vanilla_sp11.size()));

    // Build a second vanilla stream with a context-specific duplicate ("シェリスは？")
    std::vector<uint8_t> ch5_stream(270, 0);
    write_fixed_slot(ch5_stream, 0 * 90 + 0, 30, "第5章の会話です。");
    write_fixed_slot(ch5_stream, 1 * 90 + 0, 30, "シェリスは？");
    write_fixed_slot(ch5_stream, 2 * 90 + 0, 30, "a");
    std::string ch5_hash = hex_u64(loc::fnv1a_64(ch5_stream.data(), ch5_stream.size()));

    std::vector<uint8_t> ch7_stream(270, 0);
    write_fixed_slot(ch7_stream, 0 * 90 + 0, 30, "第7章の会話です。");
    write_fixed_slot(ch7_stream, 1 * 90 + 0, 30, "シェリスは？");
    write_fixed_slot(ch7_stream, 2 * 90 + 0, 30, "無事だったのか！");
    std::string ch7_hash = hex_u64(loc::fnv1a_64(ch7_stream.data(), ch7_stream.size()));

    // Build a synthetic vanilla CRLF stream
    std::string vanilla_crlf_str = "秋原町\r\n科学省\r\nアットエリア\r\n";
    auto vanilla_crlf = rmexe::cp932::encode_from_utf8(vanilla_crlf_str);
    std::string vanilla_crlf_hash = hex_u64(loc::fnv1a_64(vanilla_crlf.data(), vanilla_crlf.size()));

    std::string pack_json = R"({
  "schema_version": 1,
  "game": "pon",
  "class_strings": [
    { "id": "app.CpCanvas#248", "jp": "サウンド　：　", "zh": "音效　：　" },
    { "id": "v11:app.CpCanvas#248", "jp": "サウンド　　　　　 ：　", "zh": "音效　　　　　 ：　" },
    { "id": "v11:app.CpCanvas#376", "jp": "バスターMAXモード　：　", "zh": "洛克炮MAX模式　：　" }
  ],
  "streams": [
    {
      "id": "sp:11",
      "format": "fixed",
      "line_bytes": 30,
      "lines_per_record": 3,
      "orig_len": 270,
      "jp_fnv1a": ")" + vanilla_hash + R"(",
      "entries": [
        { "index": 0, "jp": ["熱斗くん、メールが届いたよ！", "", ""], "zh": ["热斗，有新邮件哦！", "", ""] },
        { "index": 1, "jp": ["ダウンロード可能なシナリオが", "配信されています。", ""], "zh": ["有可下载的新剧情", "正在配信中。", ""] },
        { "index": 2, "jp": ["セーブしますか？", "", "　はい　　　　いいえ"], "zh": ["要存档吗？", "", "　是　　　　　否"] }
      ]
    },
    {
      "id": "jar:data/scenario/5/s.dat#0",
      "format": "fixed",
      "line_bytes": 30,
      "lines_per_record": 3,
      "orig_len": 270,
      "jp_fnv1a": ")" + ch5_hash + R"(",
      "entries": [
        { "index": 0, "jp": ["第5章の会話です。", "", ""], "zh": ["这是第5章的对话。", "", ""] },
        { "index": 1, "jp": ["シェリスは？", "", ""], "zh": ["雪莉丝觉得呢？", "", ""] },
        { "index": 2, "jp": ["a", "", ""], "zh": ["a", "", ""] }
      ]
    },
    {
      "id": "jar:data/scenario/7/s.dat#3",
      "format": "fixed",
      "line_bytes": 30,
      "lines_per_record": 3,
      "orig_len": 270,
      "jp_fnv1a": ")" + ch7_hash + R"(",
      "entries": [
        { "index": 0, "jp": ["第7章の会話です。", "", ""], "zh": ["这是第7章的对话。", "", ""] },
        { "index": 1, "jp": ["シェリスは？", "", ""], "zh": ["雪莉丝呢？", "", ""] },
        { "index": 2, "jp": ["無事だったのか！", "", ""], "zh": ["你平安无事啊！", "", ""] }
      ]
    },
    {
      "id": "sp:37",
      "format": "crlf",
      "trailing_crlf": true,
      "orig_len": )" + std::to_string(vanilla_crlf.size()) + R"(,
      "jp_fnv1a": ")" + vanilla_crlf_hash + R"(",
      "entries": [
        { "index": 0, "jp": "秋原町", "zh": "秋原町" },
        { "index": 1, "jp": "科学省", "zh": "科学省" },
        { "index": 2, "jp": "アットエリア", "zh": "艾特区域" }
      ]
    }
  ],
  "extra_records": [
    {
      "id": "v11:sp:11#194",
      "line_bytes": 30,
      "lines_per_record": 3,
      "jp": ["ロックバスターの攻撃力", "強化モード。（ランキング戦で", "は自動的にOFFになります。）"],
      "zh": ["洛克炮攻击力强化模式。", "（在排名战中会自动OFF。）", ""]
    }
  ],
  "image_overlays": [
    {
      "id": "sp:2[2]",
      "gif_fnv1a": "0xbbef154f5348c62d",
      "width": 16,
      "height": 16,
      "regions": [
        {
          "name": "tab_folder",
          "erase": { "x": 2, "y": 4, "w": 6, "h": 4, "fill_index": 29 },
          "text": "文件夹",
          "x": 2, "y": 3, "w": 6, "h": 6,
          "font_px": 8.5,
          "fg_index": 83,
          "fg_rgb": "#ffffff",
          "outline_index": 90,
          "outline_rgb": "#000000",
          "outline_px": 1
        }
      ]
    }
  ]
})";

    {
        std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
        ofs << pack_json;
    }

    loc::LocalizationManager mgr;
    check(mgr.load_json_file(tmp_path.string()), "load synthetic translation pack");
    check(mgr.is_enabled(), "localization manager is enabled");

    // 1. Class strings (vanilla + v1.1 re-spaced / new Option labels)
    check(mgr.translate_class_string("サウンド　：　") == "音效　：　", "vanilla class string translates");
    check(mgr.translate_class_string("サウンド　　　　　 ：　") == "音效　　　　　 ：　", "v1.1 re-spaced class string translates");
    check(mgr.translate_class_string("バスターMAXモード　：　") == "洛克炮MAX模式　：　", "v1.1 Buster MAX class string translates");

    // 2. Exact whole-stream hash match (vanilla JP)
    const auto* exact_ov = mgr.resolve_stream_overlay(vanilla_sp11.data(), vanilla_sp11.size());
    check(exact_ov != nullptr && exact_ov->size() == 270, "vanilla stream matches exact overlay");
    if (exact_ov) {
        check(decode_slot(mgr, *exact_ov, 0, 30) == "热斗，有新邮件哦！", "vanilla sp:11[0] decoded to ZH");
    }

    // 3. Modified v1.1 fixed stream: reordered + stray control byte + extra_records + unknown record
    std::vector<uint8_t> v11_sp11(5 * 90, 0);
    // [0]: mail message (exact vanilla text in modified stream)
    write_fixed_slot(v11_sp11, 0 * 90 + 0, 30, "熱斗くん、メールが届いたよ！");
    // [1]: stray 0x04 in line 2 (exact TREZ v1.1 PoN sp:11[46] pattern)
    write_fixed_slot(v11_sp11, 1 * 90 + 0, 30, "ダウンロード可能なシナリオが");
    write_fixed_slot(v11_sp11, 1 * 90 + 30, 30, "配信されています。");
    write_fixed_slot(v11_sp11, 1 * 90 + 60, 30, "", 0x04);
    // [2]: reordered vanilla record
    write_fixed_slot(v11_sp11, 2 * 90 + 0, 30, "セーブしますか？");
    write_fixed_slot(v11_sp11, 2 * 90 + 60, 30, "　はい　　　　いいえ");
    // [3]: brand-new v1.1 extra_record (Buster MAX help)
    write_fixed_slot(v11_sp11, 3 * 90 + 0, 30, "ロックバスターの攻撃力");
    write_fixed_slot(v11_sp11, 3 * 90 + 30, 30, "強化モード。（ランキング戦で");
    write_fixed_slot(v11_sp11, 3 * 90 + 60, 30, "は自動的にOFFになります。）");
    // [4]: unknown record preserved verbatim
    write_fixed_slot(v11_sp11, 4 * 90 + 0, 30, "テスト未翻訳行");

    uint64_t v11_hash = loc::fnv1a_64(v11_sp11.data(), v11_sp11.size());
    check(mgr.find_stream_overlay(v11_hash) == nullptr, "v1.1 stream initially misses whole-stream hash");

    const auto* v11_ov = mgr.resolve_stream_overlay(v11_sp11.data(), v11_sp11.size());
    check(v11_ov != nullptr && v11_ov->size() == v11_sp11.size(), "v1.1 stream synthesizes record-level overlay");
    if (v11_ov) {
        check(decode_slot(mgr, *v11_ov, 0 * 90, 30) == "热斗，有新邮件哦！", "v1.1 mail message translated to ZH");
        check(decode_slot(mgr, *v11_ov, 1 * 90, 30) == "有可下载的新剧情", "v1.1 stray-ctrl record L0 translated to ZH");
        check(decode_slot(mgr, *v11_ov, 1 * 90 + 60, 30).empty(), "v1.1 stray-ctrl record L2 cleaned");
        check(decode_slot(mgr, *v11_ov, 2 * 90, 30) == "要存档吗？", "v1.1 reordered record translated to ZH");
        check(decode_slot(mgr, *v11_ov, 3 * 90, 30) == "洛克炮攻击力强化模式。", "v1.1 extra_record L0 translated to ZH");
        check(decode_slot(mgr, *v11_ov, 3 * 90 + 30, 30) == "（在排名战中会自动OFF。）", "v1.1 extra_record L1 translated to ZH");
        check(decode_slot(mgr, *v11_ov, 4 * 90, 30) == "テスト未翻訳行", "unmatched record preserved verbatim");

        // Second lookup must return cached pointer without re-synthesizing
        const auto* v11_ov2 = mgr.resolve_stream_overlay(v11_sp11.data(), v11_sp11.size());
        check(v11_ov2 == v11_ov, "synthesized overlay is cached by stream hash");
    }

    // 4. Anti-false-positive binary guards (multiple of 90 bytes, including "a\0<binary>" 1-record payload)
    std::vector<uint8_t> binary_blob(270);
    for (size_t i = 0; i < binary_blob.size(); ++i) {
        binary_blob[i] = static_cast<uint8_t>((i * 37u + 13u) & 0xFFu);
    }
    check(mgr.resolve_stream_overlay(binary_blob.data(), binary_blob.size()) == nullptr,
          "binary stream divisible by 90B is rejected");

    std::vector<uint8_t> a_nul_binary(90, 0);
    a_nul_binary[0] = 'a';
    a_nul_binary[1] = 0;
    for (size_t i = 2; i < 30; ++i) a_nul_binary[i] = static_cast<uint8_t>(0x40 + i);
    check(mgr.resolve_stream_overlay(a_nul_binary.data(), a_nul_binary.size()) == nullptr,
          "90B binary payload starting with 'a\\0<garbage>' is rejected");

    // 4b. Context-aware duplicate record disambiguation (Chapter 7 vs Chapter 5 "シェリスは？")
    std::vector<uint8_t> v11_ch7(4 * 90, 0);
    write_fixed_slot(v11_ch7, 0 * 90 + 0, 30, "第7章の会話です。");
    write_fixed_slot(v11_ch7, 1 * 90 + 0, 30, "シェリスは？");
    write_fixed_slot(v11_ch7, 2 * 90 + 0, 30, "無事だったのか！");
    write_fixed_slot(v11_ch7, 3 * 90 + 0, 30, "ロックバスターの攻撃力");
    write_fixed_slot(v11_ch7, 3 * 90 + 30, 30, "強化モード。（ランキング戦で");
    write_fixed_slot(v11_ch7, 3 * 90 + 60, 30, "は自動的にOFFになります。）");
    const auto* ch7_ov = mgr.resolve_stream_overlay(v11_ch7.data(), v11_ch7.size());
    check(ch7_ov != nullptr, "modified ch7 stream synthesizes overlay");
    if (ch7_ov) {
        check(decode_slot(mgr, *ch7_ov, 1 * 90, 30) == "雪莉丝呢？",
              "duplicate JP line preserves chapter 7 context translation instead of chapter 5");
        check(decode_slot(mgr, *ch7_ov, 3 * 90, 30) == "洛克炮攻击力强化模式。",
              "chapter 7 stream still falls back to extra_records for new v1.1 line");
    }

    // 5. Modified CRLF stream fallback
    auto mod_crlf = rmexe::cp932::encode_from_utf8("秋原町\r\n科学省\r\nアットエリア\r\n新エリア\r\n");
    const auto* crlf_ov = mgr.resolve_stream_overlay(mod_crlf.data(), mod_crlf.size());
    check(crlf_ov != nullptr, "modified CRLF stream synthesizes overlay");
    if (crlf_ov) {
        std::string decoded = mgr.decode_bytes_to_utf8(
            crlf_ov->data(), crlf_ov->size(),
            [](const uint8_t* p, size_t l) { return rmexe::cp932::decode_to_utf8(p, l); }
        );
        check(decoded.find("艾特区域") != std::string::npos, "modified CRLF stream translates known lines");
        check(decoded.find("新エリア") != std::string::npos, "modified CRLF stream preserves unknown lines");
    }

    // 6. Image text overlays & non-destructive erase-rect indexing
    check(mgr.image_overlay_count() == 1, "image_overlays array parsed");
    check(mgr.image_overlay_region_count() == 1, "image_overlay_region_count reports 1 region");
    check(mgr.has_any_translations() && mgr.total_translated_count() == mgr.translated_count() + 1,
          "has_any_translations and total_translated_count include image overlay regions");
    const auto* img_ov = mgr.find_image_overlay(0xbbef154f5348c62dULL);
    check(img_ov != nullptr, "image overlay found by GIF FNV-1a hash");
    check(mgr.find_image_overlay(0x1111222233334444ULL) == nullptr, "unknown GIF hash returns nullptr");
    if (img_ov) {
        check(img_ov->regions.size() == 1, "image overlay contains 1 region");
        const auto& reg = img_ov->regions[0];
        check(reg.text == "文件夹", "image overlay region text preserved");
        check(reg.fill_index == 29 && reg.fg_index == 83 && reg.outline_index == 90 && reg.outline_px == 1,
              "image overlay palette indices and outline parsed");
        std::vector<uint8_t> src_idx(16 * 16, 7u);
        std::vector<uint8_t> erased_idx;
        loc::apply_image_erase_rects(*img_ov, 16, 16, src_idx, erased_idx);
        check(erased_idx.size() == src_idx.size(), "erase rects preserve pixel buffer size");
        check(erased_idx[4 * 16 + 2] == 29u && erased_idx[7 * 16 + 7] == 29u,
              "pixels inside erase rect filled with fill_index");
        check(erased_idx[3 * 16 + 2] == 7u && erased_idx[4 * 16 + 1] == 7u && erased_idx[8 * 16 + 7] == 7u,
              "pixels outside erase rect remain untouched");

        std::vector<uint8_t> disabled_mask = {0u};
        std::vector<uint8_t> kept_idx;
        loc::apply_image_erase_rects(*img_ov, 16, 16, src_idx, kept_idx, &disabled_mask);
        check(kept_idx == src_idx, "disabled region mask preserves original pixels");
    }

    const uint64_t gen_before_unload = mgr.overlay_generation();
    mgr.unload();
    check(mgr.image_overlay_count() == 0 && mgr.overlay_generation() > gen_before_unload,
          "unload clears image overlays and increments overlay generation");

    fs::remove(tmp_path, ec);
    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed.\n";
        return 1;
    }
    std::cout << "All localization unit tests passed.\n";
    return 0;
}
