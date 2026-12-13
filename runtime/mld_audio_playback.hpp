#pragma once

namespace mld_audio {

inline constexpr int kNumPorts = 4;

constexpr bool should_loop_on_port(int port, bool has_loop) {
    return port >= 0 && port < kNumPorts && has_loop;
}

} // namespace mld_audio
