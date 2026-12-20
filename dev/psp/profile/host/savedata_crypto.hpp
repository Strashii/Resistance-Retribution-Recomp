#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace pspweb::crypto::savedata {

enum class Error { None, InvalidMode, InvalidKey, InvalidLength, TooLarge, InvalidState, CryptoFailure, AuthenticationFailed };
using Key = std::array<std::uint8_t, 16>;
using Block = std::array<std::uint8_t, 16>;

// Stateful subset corresponding to sceSdSetIndex/RemoveValue/GetLastIndex.
class MacContext {
public:
    [[nodiscard]] Error set_index(std::uint32_t mode);
    [[nodiscard]] Error remove_value(std::span<const std::uint8_t> bytes);
    [[nodiscard]] Error get_last_index(const Key *guest_key, Block &out);
    void clean() noexcept;
private:
    std::uint32_t mode_{};
    Block result_{};
    Block pending_{};
    std::size_t pending_size_{};
    bool active_{};
};

// Stateful subset corresponding to sceSdCreateList/SetMember/CleanList.
class CipherContext {
public:
    // Generates command-14 material internally. A caller can supply the raw
    // 16-byte command-14 result to make externally sourced vectors repeatable.
    [[nodiscard]] Error create_list(const Key *guest_key, Block *published_iv = nullptr,
                                    const Block *reference_random = nullptr);
    [[nodiscard]] Error create_list_from_iv(const Block &published_iv, const Key *guest_key);
    [[nodiscard]] Error set_member(std::span<const std::uint8_t> bytes,
                                   std::vector<std::uint8_t> &transformed);
    void clean() noexcept;
private:
    [[nodiscard]] Error initialize(const Block &seed, const Key *guest_key);
    Block seed_{};
    std::uint32_t next_counter_{1};
    bool active_{};
};

[[nodiscard]] Error encrypt_payload(std::span<const std::uint8_t> plaintext, const Key &guest_key,
                                    std::vector<std::uint8_t> &ciphertext, Block &mac);
[[nodiscard]] Error decrypt_payload(std::span<const std::uint8_t> ciphertext, const Key &guest_key,
                                    const Block &expected_mac, std::size_t plaintext_size,
                                    std::vector<std::uint8_t> &plaintext);

// Independent PSP-compatible mode-3 known-answer fixture and tamper tests.
[[nodiscard]] bool selftest();

} // namespace pspweb::crypto::savedata
