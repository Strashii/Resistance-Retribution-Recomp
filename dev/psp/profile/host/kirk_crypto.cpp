#include "kirk_crypto.hpp"

#include "aes_cbc.hpp"
#include <openssl/rand.h>

#include <array>
#include <algorithm>
#include <limits>

namespace pspweb::crypto::kirk {
namespace {

using Key = std::array<std::uint8_t, 16>;
constexpr Key kZeroIv{};

// Key-slot values are the published PSP KIRK command 4/7 AES key table. The
// slot numbers used by sceChnnlsv's mode-3 flow are 0x0C, 0x0E and 0x57.
// Source: PSP Developer Wiki, “Keys / PSP Kirk commands 4/7 AES128CBC Keys”
// (https://www.psdevwiki.com/psp/index.php?section=51&title=Keys).
constexpr Key kSlot0c{0x84,0x85,0xC8,0x48,0x75,0x08,0x43,0xBC,0x9B,0x9A,0xEC,0xA7,0x9C,0x7F,0x60,0x18};
constexpr Key kSlot0e{0xC8,0x71,0xFD,0xB3,0xBC,0xC5,0xD2,0xF2,0xE2,0xD7,0x72,0x9D,0xDF,0x82,0x68,0x82};
constexpr Key kSlot57{0x1C,0x9B,0xC4,0x90,0xE3,0x06,0x64,0x81,0xFA,0x59,0xFD,0xB6,0x00,0xBB,0x28,0x70};

const Key *key_for_slot(std::uint32_t slot) {
    switch (slot) {
    case 0x0C: return &kSlot0c;
    case 0x0E: return &kSlot0e;
    case 0x57: return &kSlot57;
    default: return nullptr;
    }
}

template <std::size_t N>
constexpr std::array<std::uint8_t, N> hex(const char (&s)[N * 2 + 1]) {
    const auto digit = [](char c) constexpr -> std::uint8_t { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    std::array<std::uint8_t, N> out{};
    for (std::size_t i = 0; i < N; ++i) out[i] = static_cast<std::uint8_t>((digit(s[2*i]) << 4) | digit(s[2*i+1]));
    return out;
}

} // namespace

Error execute(Command command, std::uint32_t key_slot, std::span<const std::uint8_t> input,
              std::vector<std::uint8_t> &output) {
    if (command != Command::EncryptCbcIvZero && command != Command::DecryptCbcIvZero)
        return Error::UnsupportedCommand;
    const Key *key = key_for_slot(key_slot);
    if (key == nullptr) return Error::UnsupportedKey;
    if (input.empty() || (input.size() % 16u) != 0u) return Error::InvalidLength;
    if (input.size() > 16u * 1024u * 1024u || input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return Error::TooLarge;

    std::vector<std::uint8_t> result;
    const bool ok = command == Command::EncryptCbcIvZero
        ? aes128_cbc_encrypt(*key, kZeroIv, input, result)
        : aes128_cbc_decrypt(*key, kZeroIv, input, result);
    if (!ok || result.size() != input.size()) return Error::CryptoFailure;
    output = std::move(result);
    return Error::None;
}

Error random_bytes(std::size_t length, std::vector<std::uint8_t> &output) {
    if (length == 0u) return Error::InvalidLength;
    if (length > 16u * 1024u * 1024u || length > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return Error::TooLarge;
    std::vector<std::uint8_t> result(length);
    if (RAND_bytes(result.data(), static_cast<int>(result.size())) != 1) return Error::CryptoFailure;
    output = std::move(result);
    return Error::None;
}

bool selftest() {
    // PSP KIRK slot 0x0C and command 4/7 semantics are documented by the PSP
    // Developer Wiki. Ciphertext is an independent CLI reference result:
    // printf <plaintext> | xxd -r -p | openssl enc -aes-128-cbc -K
    // 8485c848750843bc9b9aeca79c7f6018 -iv 00000000000000000000000000000000 -nopad
    constexpr auto plain = hex<16>("6bc1bee22e409f96e93d7e117393172a");
    constexpr auto expected = hex<16>("77faa89894c76001d31f88e0c951c8cf");
    std::vector<std::uint8_t> encrypted, decrypted;
    if (execute(Command::EncryptCbcIvZero, 0x0C, plain, encrypted) != Error::None ||
        !std::equal(encrypted.begin(), encrypted.end(), expected.begin(), expected.end()) ||
        execute(Command::DecryptCbcIvZero, 0x0C, encrypted, decrypted) != Error::None || decrypted.size() != plain.size() ||
        !std::equal(decrypted.begin(), decrypted.end(), plain.begin(), plain.end())) return false;

    std::vector<std::uint8_t> sentinel{0xA5};
    if (execute(static_cast<Command>(5), 0x0C, plain, sentinel) != Error::UnsupportedCommand || sentinel != std::vector<std::uint8_t>{0xA5}) return false;
    if (execute(Command::EncryptCbcIvZero, 0x03, plain, sentinel) != Error::UnsupportedKey || sentinel != std::vector<std::uint8_t>{0xA5}) return false;
    if (execute(Command::EncryptCbcIvZero, 0x0C, std::span<const std::uint8_t>(plain).first(15), sentinel) != Error::InvalidLength || sentinel != std::vector<std::uint8_t>{0xA5}) return false;
    if (execute(Command::EncryptCbcIvZero, 0x0C, {}, sentinel) != Error::InvalidLength || sentinel != std::vector<std::uint8_t>{0xA5}) return false;
    std::vector<std::uint8_t> random;
    if (random_bytes(16, random) != Error::None || random.size() != 16u) return false;
    if (random_bytes(0, sentinel) != Error::InvalidLength || sentinel != std::vector<std::uint8_t>{0xA5}) return false;
    return true;
}

} // namespace pspweb::crypto::kirk
