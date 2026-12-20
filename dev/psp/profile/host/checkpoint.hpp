#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace pspweb {

struct ReplayInputFrame {
    std::uint32_t buttons{};
    std::uint8_t lx{128u}, ly{128u};
};

// Replays sampled controller input from boot; this is not an execution-state save.
[[nodiscard]] std::string psp_disc_id(const std::filesystem::path &disc_root);
[[nodiscard]] bool write_replay_checkpoint(const std::filesystem::path &path, const std::string &disc_id,
                                           std::span<const ReplayInputFrame> frames, std::string &error);
[[nodiscard]] bool read_replay_checkpoint(const std::filesystem::path &path, const std::string &expected_disc_id,
                                          std::vector<ReplayInputFrame> &frames, std::string &error);
[[nodiscard]] bool checkpoint_roundtrip_selftest(const std::filesystem::path &path, bool write_phase, std::string &error);

} // namespace pspweb
