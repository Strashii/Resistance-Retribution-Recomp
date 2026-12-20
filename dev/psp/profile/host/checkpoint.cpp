#include "checkpoint.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <string>
#include <vector>

namespace pspweb {
namespace {
constexpr std::array<char, 8> kMagic{{'P','S','P','R','P','L','Y','\0'}};
constexpr std::uint32_t kVersion = 1u;
constexpr std::uint32_t kHeaderSize = 40u;
constexpr std::uint32_t kRecordSize = 8u;

void put32(std::ostream &out, std::uint32_t n) {
    for (int i = 0; i < 4; ++i) out.put(static_cast<char>(n >> (i * 8)));
}
bool get32(std::istream &in, std::uint32_t &n) {
    n = 0;
    for (int i = 0; i < 4; ++i) {
        const int c = in.get();
        if (c == std::char_traits<char>::eof()) return false;
        n |= static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << (i * 8);
    }
    return true;
}
std::uint32_t checksum(const std::vector<std::uint8_t> &bytes) {
    std::uint32_t h = 2166136261u;
    for (const auto b : bytes) { h ^= b; h *= 16777619u; }
    return h;
}
std::string read_sfo_disc_id(const std::filesystem::path &path) {
    std::ifstream in(path / "PSP_GAME" / "PARAM.SFO", std::ios::binary);
    std::vector<std::uint8_t> b{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    auto u16 = [&](std::size_t p) -> std::uint16_t { return p + 2 <= b.size() ? std::uint16_t(b[p] | (std::uint16_t(b[p + 1]) << 8u)) : 0; };
    auto u32 = [&](std::size_t p) -> std::uint32_t { return p + 4 <= b.size() ? std::uint32_t(b[p]) | (std::uint32_t(b[p+1])<<8u) | (std::uint32_t(b[p+2])<<16u) | (std::uint32_t(b[p+3])<<24u) : 0; };
    if (b.size() < 20 || u32(0) != 0x46535000u) return {};
    const auto keys = u32(8), data = u32(12), count = u32(16);
    for (std::uint32_t i=0; i<count && 20u + std::size_t(i)*16u + 16u <= b.size(); ++i) {
        const std::size_t at = 20u + std::size_t(i)*16u;
        const std::size_t key = keys + u16(at), value = data + u32(at+12);
        const auto length = u32(at+4);
        if (key >= b.size() || value + length > b.size()) continue;
        std::string name;
        for (std::size_t j=key; j<b.size() && b[j]; ++j) name.push_back(static_cast<char>(b[j]));
        if (name == "DISC_ID") {
            std::string id;
            for (std::size_t j=value; j<value+length && b[j]; ++j) id.push_back(static_cast<char>(b[j]));
            return id;
        }
    }
    return {};
}
}

std::string psp_disc_id(const std::filesystem::path &disc_root) { return read_sfo_disc_id(disc_root); }

bool write_replay_checkpoint(const std::filesystem::path &path, const std::string &disc_id,
                             std::span<const ReplayInputFrame> frames, std::string &error) {
    if (disc_id.empty() || disc_id.size() > 12u || frames.size() > 10'000'000u) {
        error = "invalid disc identity or replay length";
        return false;
    }
    std::vector<std::uint8_t> records;
    records.reserve(frames.size() * kRecordSize);
    for (const auto &frame : frames) {
        for (int i = 0; i < 4; ++i) records.push_back(static_cast<std::uint8_t>(frame.buttons >> (i * 8)));
        records.push_back(frame.lx); records.push_back(frame.ly); records.push_back(0u); records.push_back(0u);
    }
    static std::atomic<std::uint64_t> serial{0u};
    auto temp = path; temp += ".tmp." + std::to_string(++serial);
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) { error = "cannot open checkpoint for writing"; return false; }
    out.write(kMagic.data(), static_cast<std::streamsize>(kMagic.size()));
    put32(out, kVersion); put32(out, kHeaderSize); put32(out, kRecordSize);
    put32(out, static_cast<std::uint32_t>(frames.size())); put32(out, checksum(records));
    std::array<char, 12> id{};
    std::copy(disc_id.begin(), disc_id.end(), id.begin());
    out.write(id.data(), static_cast<std::streamsize>(id.size()));
    if (!records.empty()) out.write(reinterpret_cast<const char *>(records.data()), static_cast<std::streamsize>(records.size()));
    out.flush();
    const bool good = static_cast<bool>(out);
    out.close();
    if (!good) { std::error_code ec; std::filesystem::remove(temp, ec); error = "checkpoint write failed"; return false; }
    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) { std::filesystem::remove(temp, ec); error = "checkpoint replace failed"; return false; }
    return true;
}

bool read_replay_checkpoint(const std::filesystem::path &path, const std::string &expected_disc_id,
                            std::vector<ReplayInputFrame> &frames, std::string &error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "checkpoint not found: " + path.string(); return false; }
    std::array<char, 8> magic{}; in.read(magic.data(), static_cast<std::streamsize>(magic.size()));
    std::uint32_t version{}, header{}, record{}, count{}, sum{};
    std::array<char, 12> id{};
    if (!in || magic != kMagic || !get32(in, version) || !get32(in, header) || !get32(in, record) ||
        !get32(in, count) || !get32(in, sum)) { error = "invalid checkpoint header"; return false; }
    in.read(id.data(), static_cast<std::streamsize>(id.size()));
    if (!in || version != kVersion || header != kHeaderSize || record != kRecordSize) {
        error = "incompatible checkpoint format";
        return false;
    }
    const auto id_end = std::find(id.begin(), id.end(), '\0');
    const std::string disc_id(id.begin(), id_end);
    if (disc_id != expected_disc_id) { error = "checkpoint game identity mismatch (" + disc_id + ")"; return false; }
    if (count > 10'000'000u) { error = "checkpoint replay length exceeds safety limit"; return false; }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count) * record);
    if (!bytes.empty()) in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in || in.peek() != std::char_traits<char>::eof() || checksum(bytes) != sum) {
        error = "checkpoint is truncated, has trailing data, or failed checksum";
        return false;
    }
    std::vector<ReplayInputFrame> parsed;
    parsed.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto at = static_cast<std::size_t>(i) * record;
        const std::uint32_t buttons = bytes[at] | (std::uint32_t(bytes[at + 1u]) << 8u) |
                                      (std::uint32_t(bytes[at + 2u]) << 16u) | (std::uint32_t(bytes[at + 3u]) << 24u);
        parsed.push_back({buttons, bytes[at + 4u], bytes[at + 5u]});
    }
    frames = std::move(parsed);
    return true;
}

bool checkpoint_roundtrip_selftest(const std::filesystem::path &path, bool write_phase, std::string &error) {
    constexpr char game[] = "UCES01184";
    if (write_phase) {
        const std::vector<ReplayInputFrame> expected{{0x12345678u, 7u, 251u}, {0u, 128u, 128u}, {0x40u, 2u, 90u}};
        return write_replay_checkpoint(path, game, expected, error);
    }
    std::vector<ReplayInputFrame> actual;
    if (!read_replay_checkpoint(path, game, actual, error)) return false;
    if (actual.size() != 3u || actual[0].buttons != 0x12345678u || actual[0].lx != 7u || actual[0].ly != 251u ||
        actual[1].buttons != 0u || actual[2].buttons != 0x40u) { error = "replay records did not round trip"; return false; }
    std::vector<ReplayInputFrame> wrong_game;
    if (read_replay_checkpoint(path, "ULUS00000", wrong_game, error)) { error = "wrong game identity was accepted"; return false; }
    error.clear();
    return true;
}
}
