#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace pspweb::crypto {

// AES-128 CBC with an explicit IV and no padding. Input must be block aligned.
[[nodiscard]] bool aes128_cbc_encrypt(std::span<const std::uint8_t, 16> key,
                                      std::span<const std::uint8_t, 16> iv,
                                      std::span<const std::uint8_t> input,
                                      std::vector<std::uint8_t> &output);
[[nodiscard]] bool aes128_cbc_decrypt(std::span<const std::uint8_t, 16> key,
                                      std::span<const std::uint8_t, 16> iv,
                                      std::span<const std::uint8_t> input,
                                      std::vector<std::uint8_t> &output);

// NIST SP 800-38A AES-128-CBC known-answer vector.
[[nodiscard]] bool aes128_cbc_selftest();

} // namespace pspweb::crypto
