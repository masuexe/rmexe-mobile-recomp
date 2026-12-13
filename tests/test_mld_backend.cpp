#include <mld_player.hpp>
#include "mld_audio_playback.hpp"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void append_text(std::vector<uint8_t>& out, const char* text) {
    while (*text) out.push_back(static_cast<uint8_t>(*text++));
}

void append_be16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

void append_be32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value >> 24));
    out.push_back(static_cast<uint8_t>(value >> 16));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

std::vector<uint8_t> make_mld(bool infinite_loop = true, bool extended_delta = false) {
    std::vector<uint8_t> info;
    append_text(info, "note");
    append_be16(info, 2);
    append_be16(info, 1);
    append_text(info, "titl");
    append_be16(info, 4);
    append_text(info, "Test");

    std::vector<uint8_t> track{
        0, 0xff, 0xdd, 0,
        0, 0xff, 0xc3, 120,
        0, 0xff, 0xba, 0,
        0, 0xff, 0xe1, 0,
        0, 0xff, 0xe0, 0,
        0, 12, 48, 0xfc
    };
    if (extended_delta) {
        track.insert(track.end(), {0, 0xff, 0xdc, 1, 0, 12, 48, 0xfc});
    }
    track.insert(track.end(), {
        12, 0xff, 0xdd, static_cast<uint8_t>(infinite_loop ? 1 : 5),
        0, 0xff, 0xdf, 0
    });

    std::vector<uint8_t> file;
    append_text(file, "melo");
    append_be32(file, 0);
    append_be16(file, static_cast<uint16_t>(3 + info.size()));
    append_be16(file, 0x0101);
    file.push_back(1);
    file.insert(file.end(), info.begin(), info.end());
    append_text(file, "trac");
    append_be32(file, static_cast<uint32_t>(track.size()));
    file.insert(file.end(), track.begin(), track.end());
    const auto declared_size = static_cast<uint32_t>(file.size() - 8);
    file[4] = static_cast<uint8_t>(declared_size >> 24);
    file[5] = static_cast<uint8_t>(declared_size >> 16);
    file[6] = static_cast<uint8_t>(declared_size >> 8);
    file[7] = static_cast<uint8_t>(declared_size);
    return file;
}

} // namespace

int main() {
    require(mld_audio::should_loop_on_port(0, true), "BGM loop was disabled on port 0");
    require(mld_audio::should_loop_on_port(1, true), "BGM loop was disabled on port 1");
    require(mld_audio::should_loop_on_port(3, true), "BGM loop was disabled on port 3");
    require(!mld_audio::should_loop_on_port(1, false), "finite audio was classified as looping");
    require(!mld_audio::should_loop_on_port(4, true), "invalid audio port was accepted");

    const auto song = mld::parse(make_mld());
    require(song.notes.size() == 1, "MLD note was not parsed");
    require(song.loopsForeverFromStart, "BGM loop marker was not parsed");

    const auto extended_delta_song = mld::parse(make_mld(true, true));
    require(extended_delta_song.notes.size() == 2, "note after extended delta was not parsed");
    require(extended_delta_song.notes[1].startSeconds > 2.6 &&
                extended_delta_song.notes[1].startSeconds < 2.7,
            "extended MFi delta time was not applied to subsequent notes");

    const auto first = mld::render(song, true);
    const auto second = mld::render(song, true);
    require(first.sampleRate == 22050, "unexpected MLDPlayer sample rate");
    require(first.stereoSamples.size() == 2 * 2756, "loop PCM length is incorrect");
    require(std::any_of(first.stereoSamples.begin(), first.stereoSamples.end(),
                        [](int16_t sample) { return sample != 0; }),
            "MLDPlayer rendered silence");
    require(first.stereoSamples == second.stereoSamples,
            "MLDPlayer rendering is not deterministic");

    const auto effect = mld::parse(make_mld(false));
    require(!effect.loopsForeverFromStart, "finite effect was classified as looping BGM");
    const auto effect_wave = mld::render(effect);
    require(!effect_wave.stereoSamples.empty(), "finite effect rendered no PCM");

    bool rejected_finite_loop = false;
    try {
        mld::render(effect, true);
    } catch (const std::runtime_error&) {
        rejected_finite_loop = true;
    }
    require(rejected_finite_loop, "finite effect accepted loop rendering");

    bool rejected_invalid_mld = false;
    try {
        mld::parse({0, 1, 2});
    } catch (const std::runtime_error&) {
        rejected_invalid_mld = true;
    }
    require(rejected_invalid_mld, "invalid MLD input was accepted");
}
