#pragma once

#include <cstdint>
#include <cstddef>
#include <span>
#include <vector>

namespace pspweb::crypto::kirk {

enum class Command : std::uint32_t { EncryptCbcIvZero = 4, DecryptCbcIvZero = 7 };
enum class Error { None, UnsupportedCommand, UnsupportedKey, InvalidLength, TooLarge, CryptoFailure };

// Emulates KIRK commands 4 and 7 for the public key slots needed by savedata
// mode 3. KIRK command buffers use a zero IV and no padding.
[[nodiscard]] Error execute(Command command, std::uint32_t key_slot,
                            std::span<const std::uint8_t> input,
                            std::vector<std::uint8_t> &output);

// KIRK command 14's required mode-3 role is secure IV material generation.
[[nodiscard]] Error random_bytes(std::size_t length, std::vector<std::uint8_t> &output);

// NIST AES-CBC command-vector check plus parameter/error-path checks.
[[nodiscard]] bool selftest();

} // namespace pspweb::crypto::kirk
