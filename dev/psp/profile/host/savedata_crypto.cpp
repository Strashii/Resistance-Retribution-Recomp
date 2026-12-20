#include "savedata_crypto.hpp"

#include "kirk_crypto.hpp"

#include <openssl/crypto.h>

#include <algorithm>
#include <array>
#include <limits>
#include <iostream>
#include <utility>

namespace pspweb::crypto::savedata {
namespace {

// PSPDeveloper Wiki's CHNNLSV SaveData Keys table publishes these exact
// transformation constants (sdHashKey2..7). They are constants/data, not
// copied implementation code. See:
// https://www.psdevwiki.com/ps3/index.php?section=172&title=Keys
constexpr Block kHash198c{0xFA,0xAA,0x50,0xEC,0x2F,0xDE,0x54,0x93,0xAD,0x14,0xB2,0xCE,0xA5,0x30,0x05,0xDF}; // sdHashKey2
constexpr Block kKey199c{0x36,0xA5,0x3E,0xAC,0xC5,0x26,0x9E,0xA3,0x83,0xD9,0xEC,0x25,0x6C,0x48,0x48,0x72}; // sdHashKey3
constexpr Block kKey19ac{0xD8,0xC0,0xB0,0xF3,0x3E,0x6B,0x76,0x85,0xFD,0xFB,0x4D,0x7D,0x45,0x1E,0x92,0x03}; // sdHashKey4
constexpr std::size_t kMaximumPayload = 16u * 1024u * 1024u;

void xor_block(Block &a, const Block &b) {
    for (std::size_t i = 0; i < a.size(); ++i) a[i] ^= b[i];
}

Block doubled(Block value) {
    const bool carry = (value[0] & 0x80u) != 0u;
    for (std::size_t i = 0; i + 1 < value.size(); ++i)
        value[i] = static_cast<std::uint8_t>((value[i] << 1) | (value[i + 1] >> 7));
    value.back() = static_cast<std::uint8_t>((value.back() << 1) ^ (carry ? 0x87u : 0u));
    return value;
}

Error kirk_block(kirk::Command command, std::uint32_t slot, const Block &input, Block &output) {
    std::vector<std::uint8_t> result;
    const auto status = kirk::execute(command, slot, input, result);
    if (status != kirk::Error::None) return Error::CryptoFailure;
    std::copy(result.begin(), result.end(), output.begin());
    return Error::None;
}

// A streaming CBC-MAC step: KIRK CMD4/CBC chains the blocks internally, and
// prior context.result is XORed into the first block as the continued state.
Error mac_process_blocks(Block &state, std::span<const std::uint8_t> blocks) {
    if (blocks.empty()) return Error::None;
    if ((blocks.size() & 15u) != 0u) return Error::InvalidLength;
    std::vector<std::uint8_t> input(blocks.begin(), blocks.end());
    for (std::size_t i = 0; i < 16; ++i) input[i] ^= state[i];
    std::vector<std::uint8_t> output;
    if (kirk::execute(kirk::Command::EncryptCbcIvZero, 0x0C, input, output) != kirk::Error::None)
        return Error::CryptoFailure;
    std::copy_n(output.end() - 16, 16, state.begin());
    return Error::None;
}

Error mac_one_shot(std::span<const std::uint8_t> message, const Key *guest_key, Block &out) {
    MacContext context;
    Error e = context.set_index(3);
    if (e == Error::None) e = context.remove_value(message);
    if (e == Error::None) e = context.get_last_index(guest_key, out);
    return e;
}

template <std::size_t N>
constexpr std::array<std::uint8_t, N> hex(const char (&s)[N * 2 + 1]) {
    const auto digit = [](char c) constexpr -> std::uint8_t { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; };
    std::array<std::uint8_t, N> out{};
    for (std::size_t i = 0; i < N; ++i) out[i] = static_cast<std::uint8_t>((digit(s[2*i]) << 4) | digit(s[2*i+1]));
    return out;
}

} // namespace

Error MacContext::set_index(std::uint32_t mode) {
    clean();
    if (mode != 3u) return Error::InvalidMode;
    mode_ = mode;
    active_ = true;
    return Error::None;
}

Error MacContext::remove_value(std::span<const std::uint8_t> bytes) {
    if (!active_) return Error::InvalidState;
    if (bytes.size() > kMaximumPayload) return Error::TooLarge;
    const std::size_t total = pending_size_ + bytes.size();
    std::vector<std::uint8_t> joined;
    joined.reserve(total);
    joined.insert(joined.end(), pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(pending_size_));
    joined.insert(joined.end(), bytes.begin(), bytes.end());

    // Preserve the last block (including a complete block) for CMAC finalization.
    const std::size_t process_size = total == 0u ? 0u : ((total - 1u) / 16u) * 16u;
    const Error status = mac_process_blocks(result_, std::span<const std::uint8_t>(joined).first(process_size));
    if (status != Error::None) return status;
    pending_.fill(0);
    pending_size_ = total - process_size;
    std::copy(joined.begin() + static_cast<std::ptrdiff_t>(process_size), joined.end(), pending_.begin());
    return Error::None;
}

Error MacContext::get_last_index(const Key *guest_key, Block &out) {
    if (!active_) return Error::InvalidState;
    Block zero{}, l{};
    Error e = kirk_block(kirk::Command::EncryptCbcIvZero, 0x0C, zero, l);
    if (e != Error::None) return e;
    Block subkey = doubled(l);
    Block last = pending_;
    if (pending_size_ < 16u) {
        subkey = doubled(subkey);
        last[pending_size_] = 0x80u;
        std::fill(last.begin() + static_cast<std::ptrdiff_t>(pending_size_ + 1u), last.end(), 0u);
    }
    xor_block(last, subkey);
    e = mac_process_blocks(result_, last);
    if (e != Error::None) return e;
    xor_block(result_, kHash198c);
    if (guest_key != nullptr) {
        xor_block(result_, *guest_key);
        Block keyed{};
        e = kirk_block(kirk::Command::EncryptCbcIvZero, 0x0C, result_, keyed);
        if (e != Error::None) return e;
        result_ = keyed;
    }
    out = result_;
    clean();
    return Error::None;
}

void MacContext::clean() noexcept {
    mode_ = 0;
    result_.fill(0);
    pending_.fill(0);
    pending_size_ = 0;
    active_ = false;
}

Error CipherContext::initialize(const Block &seed, const Key *guest_key) {
    clean();
    seed_ = seed;
    if (guest_key != nullptr) xor_block(seed_, *guest_key);
    next_counter_ = 1u;
    active_ = true;
    return Error::None;
}

Error CipherContext::create_list(const Key *guest_key, Block *published_iv, const Block *reference_random) {
    Block raw{};
    if (reference_random != nullptr) {
        raw = *reference_random;
    } else {
        std::vector<std::uint8_t> bytes;
        if (kirk::random_bytes(16, bytes) != kirk::Error::None) return Error::CryptoFailure;
        std::copy(bytes.begin(), bytes.end(), raw.begin());
    }
    xor_block(raw, kKey199c);
    Block iv{};
    const Error e = kirk_block(kirk::Command::EncryptCbcIvZero, 0x0E, raw, iv);
    if (e != Error::None) return e;
    xor_block(iv, kKey19ac);
    if (published_iv != nullptr) *published_iv = iv;
    return initialize(iv, guest_key);
}

Error CipherContext::create_list_from_iv(const Block &published_iv, const Key *guest_key) {
    return initialize(published_iv, guest_key);
}

Error CipherContext::set_member(std::span<const std::uint8_t> bytes, std::vector<std::uint8_t> &transformed) {
    if (!active_) return Error::InvalidState;
    if (bytes.size() > kMaximumPayload) return Error::TooLarge;
    if ((bytes.size() & 15u) != 0u) return Error::InvalidLength;

    Block key_input = seed_;
    xor_block(key_input, kKey19ac);
    Block counter_base{};
    Error e = kirk_block(kirk::Command::DecryptCbcIvZero, 0x0E, key_input, counter_base);
    if (e != Error::None) return e;
    xor_block(counter_base, kKey199c);

    const std::size_t blocks = bytes.size() / 16u;
    std::vector<std::uint8_t> counters(bytes.size());
    for (std::size_t block = 0; block < blocks; ++block) {
        Block counter = counter_base;
        const std::uint32_t index = next_counter_ + static_cast<std::uint32_t>(block);
        if (index < next_counter_) return Error::TooLarge;
        for (unsigned i = 0; i < 4; ++i)
            counter[12u + i] = static_cast<std::uint8_t>(index >> (i * 8u));
        std::copy(counter.begin(), counter.end(), counters.begin() + static_cast<std::ptrdiff_t>(block * 16u));
    }
    std::vector<std::uint8_t> stream;
    if (!counters.empty() && kirk::execute(kirk::Command::DecryptCbcIvZero, 0x57, counters, stream) != kirk::Error::None)
        return Error::CryptoFailure;
    if (!stream.empty()) {
        Block previous{};
        if (next_counter_ > 1u) {
            previous = counter_base;
            const std::uint32_t prior = next_counter_ - 1u;
            for (unsigned i = 0; i < 4; ++i) previous[12u + i] = static_cast<std::uint8_t>(prior >> (i * 8u));
        }
        for (std::size_t i = 0; i < 16u; ++i) stream[i] ^= previous[i];
    }
    std::vector<std::uint8_t> result(bytes.begin(), bytes.end());
    for (std::size_t i = 0; i < result.size(); ++i) result[i] ^= stream[i];
    if (blocks != 0u) {
        if (blocks > std::numeric_limits<std::uint32_t>::max() - next_counter_)
            return Error::TooLarge;
        next_counter_ += static_cast<std::uint32_t>(blocks);
    }
    transformed = std::move(result);
    return Error::None;
}

void CipherContext::clean() noexcept {
    seed_.fill(0);
    next_counter_ = 1u;
    active_ = false;
}

Error encrypt_payload(std::span<const std::uint8_t> plaintext, const Key &guest_key,
                      std::vector<std::uint8_t> &ciphertext, Block &mac) {
    if (plaintext.size() > kMaximumPayload) return Error::TooLarge;
    const std::size_t aligned = (plaintext.size() + 15u) & ~std::size_t(15u);
    std::vector<std::uint8_t> padded(aligned, 0u);
    std::copy(plaintext.begin(), plaintext.end(), padded.begin());

    CipherContext cipher;
    Block iv{};
    Error e = cipher.create_list(&guest_key, &iv);
    if (e != Error::None) return e;
    std::vector<std::uint8_t> encrypted_data;
    e = cipher.set_member(padded, encrypted_data);
    cipher.clean();
    if (e != Error::None) return e;

    // sceUtilitySavedata encrypts a padded block, then clears the padding tail
    // before hashing/writing. The physical DATA.BIN length remains IV+dataSize.
    std::fill(encrypted_data.begin() + static_cast<std::ptrdiff_t>(plaintext.size()), encrypted_data.end(), 0u);
    std::vector<std::uint8_t> mac_input(iv.begin(), iv.end());
    mac_input.insert(mac_input.end(), encrypted_data.begin(), encrypted_data.end());
    Block tag{};
    e = mac_one_shot(mac_input, &guest_key, tag);
    if (e != Error::None) return e;
    std::vector<std::uint8_t> result(iv.begin(), iv.end());
    result.insert(result.end(), encrypted_data.begin(), encrypted_data.begin() + static_cast<std::ptrdiff_t>(plaintext.size()));
    ciphertext = std::move(result);
    mac = tag;
    return Error::None;
}

Error decrypt_payload(std::span<const std::uint8_t> ciphertext, const Key &guest_key,
                      const Block &expected_mac, std::size_t plaintext_size, std::vector<std::uint8_t> &plaintext) {
    if (ciphertext.size() < 16u || plaintext_size > kMaximumPayload || ciphertext.size() != 16u + plaintext_size)
        return Error::InvalidLength;
    if (ciphertext.size() > kMaximumPayload + 16u) return Error::TooLarge;
    const std::size_t aligned_size = (plaintext_size + 15u) & ~std::size_t(15u);
    std::vector<std::uint8_t> authenticated(ciphertext.begin(), ciphertext.end());
    authenticated.resize(16u + aligned_size, 0u);
    Block actual{};
    const Error mac_status = mac_one_shot(authenticated, &guest_key, actual);
    if (mac_status != Error::None) return mac_status;
    if (CRYPTO_memcmp(actual.data(), expected_mac.data(), actual.size()) != 0) return Error::AuthenticationFailed;

    Block iv{};
    std::copy_n(ciphertext.begin(), 16, iv.begin());
    CipherContext cipher;
    Error e = cipher.create_list_from_iv(iv, &guest_key);
    if (e != Error::None) return e;
    std::vector<std::uint8_t> result;
    e = cipher.set_member(std::span<const std::uint8_t>(authenticated).subspan(16), result);
    cipher.clean();
    if (e != Error::None) return e;
    result.resize(plaintext_size);
    plaintext = std::move(result);
    return Error::None;
}

bool selftest() {
    // Fixture generated with the independently maintained PSP-compatible
    // psp-save tool (vita8328/psp-save), then checked against PSP SDK mode-3
    // sample API semantics. It is a fixed-IV fixture so its ciphertext and
    // keyed MAC are stable across hosts. Oracle source is used only to create
    // this data; no oracle source/library is included or linked here. Oracle
    // revision: vita8328/psp-save 8c8ca412e4e43a1c530364ab78807e62a32e95b4.
    constexpr Key game_key = hex<16>("0123456789abcdeffacade00deadbeef");
    constexpr std::size_t original_size = 33u;
    constexpr std::array<std::uint8_t, 48> plain = hex<48>("505350207361766564617461206d6f646533207265666572656e63652074657374"
                                                            "000000000000000000000000000000");
    constexpr Block expected_iv = hex<16>("3b6dafecfabfed9faa0e5c94aa27636f");
    constexpr std::array<std::uint8_t, 48> expected_cipher = hex<48>("7638a02fafc1fb1b6e967431261d94a6"
                                                                       "7d9dc4ef9179171f78b1d8fefbd06fea"
                                                                       "26000000000000000000000000000000");
    constexpr Block expected_mac = hex<16>("038cc878a186b9f2448054b48bad146a");
    std::vector<std::uint8_t> encrypted;
    encrypted.insert(encrypted.end(), expected_iv.begin(), expected_iv.end());
    encrypted.insert(encrypted.end(), expected_cipher.begin(), expected_cipher.begin() + static_cast<std::ptrdiff_t>(original_size));

    CipherContext cipher;
    std::vector<std::uint8_t> generated;
    if (cipher.create_list_from_iv(expected_iv, &game_key) != Error::None ||
        cipher.set_member(plain, generated) != Error::None || generated.size() != expected_cipher.size()) { std::cerr << "cipher execution fail\n"; return false; }
    std::fill(generated.begin() + static_cast<std::ptrdiff_t>(original_size), generated.end(), 0u);
    if (!std::equal(generated.begin(), generated.end(), expected_cipher.begin(), expected_cipher.end())) { std::cerr << "cipher vector fail\n"; return false; }
    cipher.clean();
    std::vector<std::uint8_t> padded_encrypted(expected_iv.begin(), expected_iv.end());
    padded_encrypted.insert(padded_encrypted.end(), expected_cipher.begin(), expected_cipher.end());
    MacContext mac_ctx;
    Block generated_mac{};
    if (mac_ctx.set_index(3) != Error::None ||
        mac_ctx.remove_value(std::span<const std::uint8_t>(padded_encrypted).first(7)) != Error::None ||
        mac_ctx.remove_value(std::span<const std::uint8_t>(padded_encrypted).subspan(7)) != Error::None ||
        mac_ctx.get_last_index(&game_key, generated_mac) != Error::None || generated_mac != expected_mac) { std::cerr << "MAC fixture fail\n"; return false; }

    std::vector<std::uint8_t> recovered;
    const Error decrypt_status = decrypt_payload(encrypted, game_key, expected_mac, original_size, recovered);
    if (decrypt_status != Error::None || recovered.size() != original_size ||
        !std::equal(recovered.begin(), recovered.end(), plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(original_size))) { std::cerr << "authenticated decrypt fail status=" << static_cast<int>(decrypt_status) << " size=" << recovered.size() << '\n'; return false; }
    Key wrong_key = game_key;
    wrong_key[0] ^= 1u;
    if (decrypt_payload(encrypted, wrong_key, expected_mac, original_size, recovered) != Error::AuthenticationFailed) return false;
    encrypted.back() ^= 1u;
    if (decrypt_payload(encrypted, game_key, expected_mac, original_size, recovered) != Error::AuthenticationFailed) return false;

    // Exercise the random-IV entry point too. This supplements, rather than
    // replaces, the fixed external reference fixture above.
    std::vector<std::uint8_t> fresh_ciphertext, fresh_plaintext;
    Block fresh_mac{};
    if (encrypt_payload(std::span<const std::uint8_t>(plain).first(original_size), game_key,
                        fresh_ciphertext, fresh_mac) != Error::None ||
        decrypt_payload(fresh_ciphertext, game_key, fresh_mac, original_size, fresh_plaintext) != Error::None ||
        !std::equal(fresh_plaintext.begin(), fresh_plaintext.end(), plain.begin(),
                    plain.begin() + static_cast<std::ptrdiff_t>(original_size))) return false;
    return true;
}

} // namespace pspweb::crypto::savedata
