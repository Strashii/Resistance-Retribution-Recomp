#include "aes_cbc.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <utility>

namespace pspweb::crypto {
namespace {

bool transform(bool encrypt, std::span<const std::uint8_t, 16> key,
               std::span<const std::uint8_t, 16> iv,
               std::span<const std::uint8_t> input,
               std::vector<std::uint8_t> &output) {
    if ((input.size() % 16u) != 0u || input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return false;

    using Ctx = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
    Ctx ctx(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    if (!ctx) return false;

    const EVP_CIPHER *cipher = EVP_aes_128_cbc();
    if (cipher == nullptr || EVP_CipherInit_ex(ctx.get(), cipher, nullptr, key.data(), iv.data(), encrypt ? 1 : 0) != 1 ||
        EVP_CIPHER_CTX_set_padding(ctx.get(), 0) != 1)
        return false;

    std::vector<std::uint8_t> result(input.size() + 16u);
    int produced = 0;
    int final_size = 0;
    const auto *src = input.empty() ? nullptr : input.data();
    if (EVP_CipherUpdate(ctx.get(), result.data(), &produced, src, static_cast<int>(input.size())) != 1 ||
        EVP_CipherFinal_ex(ctx.get(), result.data() + produced, &final_size) != 1)
        return false;
    result.resize(static_cast<std::size_t>(produced + final_size));
    if (result.size() != input.size()) return false;
    output = std::move(result);
    return true;
}

template <std::size_t N>
constexpr std::array<std::uint8_t, N> bytes(const char (&hex)[N * 2 + 1]) {
    auto digit = [](char c) constexpr -> std::uint8_t { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    std::array<std::uint8_t, N> out{};
    for (std::size_t i = 0; i < N; ++i) out[i] = static_cast<std::uint8_t>((digit(hex[2 * i]) << 4) | digit(hex[2 * i + 1]));
    return out;
}

} // namespace

bool aes128_cbc_encrypt(std::span<const std::uint8_t, 16> key, std::span<const std::uint8_t, 16> iv,
                        std::span<const std::uint8_t> input, std::vector<std::uint8_t> &output) {
    return transform(true, key, iv, input, output);
}

bool aes128_cbc_decrypt(std::span<const std::uint8_t, 16> key, std::span<const std::uint8_t, 16> iv,
                        std::span<const std::uint8_t> input, std::vector<std::uint8_t> &output) {
    return transform(false, key, iv, input, output);
}

bool aes128_cbc_selftest() {
    // NIST SP 800-38A, section F.2.1 (AES-128 CBC).
    constexpr auto key = bytes<16>("2b7e151628aed2a6abf7158809cf4f3c");
    constexpr auto iv = bytes<16>("000102030405060708090a0b0c0d0e0f");
    constexpr auto plain = bytes<64>("6bc1bee22e409f96e93d7e117393172a"
                                    "ae2d8a571e03ac9c9eb76fac45af8e51"
                                    "30c81c46a35ce411e5fbc1191a0a52ef"
                                    "f69f2445df4f9b17ad2b417be66c3710");
    constexpr auto expected = bytes<64>("7649abac8119b246cee98e9b12e9197d"
                                        "5086cb9b507219ee95db113a917678b2"
                                        "73bed6b8e3c1743b7116e69e22229516"
                                        "3ff1caa1681fac09120eca307586e1a7");
    std::vector<std::uint8_t> encrypted, decrypted;
    return aes128_cbc_encrypt(key, iv, plain, encrypted) &&
           std::equal(encrypted.begin(), encrypted.end(), expected.begin(), expected.end()) &&
           aes128_cbc_decrypt(key, iv, expected, decrypted) &&
           std::equal(decrypted.begin(), decrypted.end(), plain.begin(), plain.end());
}

} // namespace pspweb::crypto
