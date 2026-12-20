#include "kernel.hpp"
#include "savedata_crypto.hpp"

#include <sys/stat.h>
#ifndef __EMSCRIPTEN__
#include <fcntl.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace pspweb {
namespace {

namespace fs = std::filesystem;

bool sync_path(const fs::path &path, bool directory = false) {
#ifdef __EMSCRIPTEN__
    (void)path; (void)directory;
    return true;
#else
    const int flags = O_RDONLY | O_CLOEXEC | (directory ? O_DIRECTORY : 0);
    const int fd = ::open(path.c_str(), flags);
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0;
    ::close(fd);
    return ok;
#endif
}

constexpr std::uint32_t kCanceled = 1u;
constexpr std::uint32_t kLoadNoData = 0x80110307u;
constexpr std::uint32_t kLoadFileNotFound = 0x80110309u;
constexpr std::uint32_t kRwNoData = 0x80110327u;
constexpr std::uint32_t kRwFileNotFound = 0x80110329u;
constexpr std::uint32_t kSaveAccessError = 0x80110385u;
constexpr std::uint32_t kDeleteNoData = 0x80110347u;
constexpr std::uint32_t kSizesNoData = 0x801103C7u;
constexpr std::uint32_t kSaveParam = 0x80110388u;
constexpr std::uint32_t kLoadParam = 0x80110308u;
constexpr std::uint32_t kRwBroken = 0x80110326u;
constexpr std::uint32_t kRwBadParams = 0x80110328u;
constexpr std::uint32_t kLoadBroken = 0x8011030Au;
// PSP SceUtilitySavedataParam tail layout: utilityData at 0x5D8, key at
// 0x5DC, secureVersion at 0x5EC, multiStatus at 0x5F0, then idList/fileList/
// sizeInfo pointers at 0x5F4/0x5F8/0x5FC. Keep these distinct from the
// adjacent list pointers; the previous offsets read a shifted key and sizeInfo.
constexpr std::uint32_t kSavedataSecureVersion = 0x5ECu;
constexpr std::uint32_t kSavedataKey = 0x5DCu;
constexpr std::uint32_t kSavedataFullParamSize = 1536u;

enum Mode : std::uint32_t {
    kAutoLoad, kAutoSave, kLoad, kSave, kListLoad, kListSave, kListDelete, kListAllDelete, kSizes, kAutoDelete, kDelete, kList, kFiles,
    kMakeDataSecure, kMakeData, kReadDataSecure, kReadData, kWriteDataSecure, kWriteData, kEraseSecure, kErase, kDeleteData, kGetSize
};

enum Field : std::uint32_t {
    kResult = 0x1Cu, kMode = 0x30u, kGameName = 0x3Cu, kSaveName = 0x4Cu, kSaveNameList = 0x60u, kFileName = 0x64u, kDataBuf = 0x74u,
    kDataBufSize = 0x78u, kDataSize = 0x7Cu, kTitle = 0x80u, kSavedataTitle = 0x100u, kDetail = 0x180u, kParental = 0x580u,
    kIcon0 = 0x584u, kFocus = 0x5C8u, kMsFree = 0x5D0u, kMsData = 0x5D4u, kUtilityData = 0x5D8u, kIdList = 0x5F4u, kFileList = 0x5F8u
};

const char *const kSystemFiles[4] = {"ICON0.PNG", "ICON1.PMF", "PIC1.PNG", "SND0.AT3"};

struct Slot {
    std::string name;
    bool exists = false;
    std::string title, savedata_title, detail;
    std::time_t time = 0;
};

std::vector<std::uint8_t> read_all(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool write_all(const fs::path &path, const std::uint8_t *data, std::size_t size) {
    static std::uint64_t serial = 0u;
    fs::path temporary = path;
    temporary += ".tmp." + std::to_string(++serial);
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    if (size != 0u) out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
    out.flush();
    const bool good = static_cast<bool>(out);
    out.close();
    if (!good || !sync_path(temporary)) { std::error_code ignored; fs::remove(temporary, ignored); return false; }
    std::error_code ec;
    fs::rename(temporary, path, ec);
    if (ec) { fs::remove(temporary, ec); return false; }
    return sync_path(path.parent_path(), true);
}

bool safe_component(const std::string &text, std::size_t max) {
    if (text.empty() || text.size() > max || text == "." || text == "..") return false;
    return std::all_of(text.begin(), text.end(), [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

bool safe_file_name(const std::string &text) {
    if (text.empty() || text.size() > 12u || text.front() == '.') return false;
    return std::all_of(text.begin(), text.end(), [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    });
}

std::time_t modified(const fs::path &path) {
    struct stat info {};
    return ::stat(path.c_str(), &info) == 0 ? info.st_mtime : 0;
}

void put16(std::vector<std::uint8_t> &out, std::size_t at, std::uint32_t v) {
    out[at] = static_cast<std::uint8_t>(v);
    out[at + 1u] = static_cast<std::uint8_t>(v >> 8u);
}

void put32(std::vector<std::uint8_t> &out, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
}

std::uint32_t get32(const std::vector<std::uint8_t> &in, std::size_t at) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(in[at + static_cast<std::size_t>(i)]) << (8 * i);
    return v;
}

std::uint16_t get16(const std::vector<std::uint8_t> &in, std::size_t at) {
    return static_cast<std::uint16_t>(in[at] | (static_cast<std::uint16_t>(in[at + 1u]) << 8u));
}

struct SfoValue { std::uint16_t format{}; std::uint32_t maximum{}; std::vector<std::uint8_t> bytes; };

bool parse_sfo_values(const std::vector<std::uint8_t> &in, std::map<std::string, SfoValue> &values) {
    if (in.size() < 20u || get32(in, 0u) != 0x46535000u) return false;
    const std::size_t key_table = get32(in, 8u), data_table = get32(in, 12u);
    const std::size_t count = get32(in, 16u);
    if (count > (in.size() - 20u) / 16u || key_table < 20u + count * 16u ||
        data_table < key_table || data_table > in.size()) return false;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = 20u + i * 16u;
        const std::size_t key_at = key_table + get16(in, at);
        const std::uint16_t format = get16(in, at + 2u);
        const std::size_t length = get32(in, at + 4u), maximum = get32(in, at + 8u);
        const std::size_t value_offset = get32(in, at + 12u);
        if (length > maximum || key_at < key_table || key_at >= data_table || value_offset > in.size() - data_table ||
            length > in.size() - data_table - value_offset) return false;
        const auto key_end = std::find(in.begin() + static_cast<std::ptrdiff_t>(key_at),
                                       in.begin() + static_cast<std::ptrdiff_t>(data_table), 0u);
        if (key_end == in.begin() + static_cast<std::ptrdiff_t>(data_table)) return false;
        std::string key(in.begin() + static_cast<std::ptrdiff_t>(key_at), key_end);
        if (key.empty() || values.contains(key)) return false;
        SfoValue value;
        value.format = format;
        value.maximum = static_cast<std::uint32_t>(maximum);
        value.bytes.assign(in.begin() + static_cast<std::ptrdiff_t>(data_table + value_offset),
                           in.begin() + static_cast<std::ptrdiff_t>(data_table + value_offset + length));
        values.emplace(std::move(key), std::move(value));
    }
    return true;
}

std::vector<std::uint8_t> serialize_sfo_values(const std::map<std::string, SfoValue> &values) {
    if (values.size() > UINT32_MAX / 16u) return {};
    std::vector<std::uint8_t> keys, data, index(values.size() * 16u);
    std::size_t i = 0;
    for (const auto &[key, value] : values) {
        if (key.empty() || key.size() > UINT16_MAX || value.bytes.size() > UINT32_MAX ||
            value.maximum < value.bytes.size() || value.maximum > 16u * 1024u * 1024u) return {};
        const std::size_t key_offset = keys.size();
        if (key_offset > UINT16_MAX) return {};
        keys.insert(keys.end(), key.begin(), key.end()); keys.push_back(0u);
        while ((data.size() & 3u) != 0u) data.push_back(0u);
        const std::size_t value_offset = data.size();
        data.insert(data.end(), value.bytes.begin(), value.bytes.end());
        data.resize(value_offset + value.maximum, 0u);
        const std::size_t at = i++ * 16u;
        put16(index, at, static_cast<std::uint32_t>(key_offset));
        put16(index, at + 2u, value.format);
        put32(index, at + 4u, static_cast<std::uint32_t>(value.bytes.size()));
        put32(index, at + 8u, value.maximum);
        put32(index, at + 12u, static_cast<std::uint32_t>(value_offset));
    }
    while ((keys.size() & 3u) != 0u) keys.push_back(0u);
    const std::size_t key_table = 20u + index.size();
    const std::size_t data_table = key_table + keys.size();
    if (data_table > UINT32_MAX || data.size() > UINT32_MAX - data_table) return {};
    std::vector<std::uint8_t> out(20u);
    put32(out, 0u, 0x46535000u); put32(out, 4u, 0x00000101u);
    put32(out, 8u, static_cast<std::uint32_t>(key_table));
    put32(out, 12u, static_cast<std::uint32_t>(data_table));
    put32(out, 16u, static_cast<std::uint32_t>(values.size()));
    out.insert(out.end(), index.begin(), index.end()); out.insert(out.end(), keys.begin(), keys.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

std::string sfo_text(const SfoValue *value) {
    if (value == nullptr || (value->format != 0x0204u && value->format != 0x0004u)) return {};
    std::string text(value->bytes.begin(), value->bytes.end());
    while (!text.empty() && text.back() == '\0') text.pop_back();
    return text;
}

struct SfoEntry {
    std::string key;
    std::uint16_t format;
    std::string text;
    std::uint32_t number;
    std::uint32_t max;
};

std::vector<std::uint8_t> build_sfo(const std::vector<SfoEntry> &entries) {
    std::vector<std::uint8_t> keys, values, index(entries.size() * 16u);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const SfoEntry &e = entries[i];
        const std::size_t key_offset = keys.size();
        keys.insert(keys.end(), e.key.begin(), e.key.end());
        keys.push_back(0u);
        std::vector<std::uint8_t> bytes;
        std::uint32_t length = 4u, max = 4u;
        if (e.format == 0x0404u) {
            bytes.resize(4u);
            put32(bytes, 0u, e.number);
        } else {
            max = e.max;
            bytes.assign(e.text.begin(), e.text.end());
            if (bytes.size() > max - (e.format == 0x0204u ? 1u : 0u)) bytes.resize(max - (e.format == 0x0204u ? 1u : 0u));
            if (e.format == 0x0204u) bytes.push_back(0u);
            length = e.format == 0x0004u ? max : static_cast<std::uint32_t>(bytes.size());
            bytes.resize(max, 0u);
        }
        put16(index, i * 16u, static_cast<std::uint32_t>(key_offset));
        put16(index, i * 16u + 2u, e.format);
        put32(index, i * 16u + 4u, length);
        put32(index, i * 16u + 8u, max);
        put32(index, i * 16u + 12u, static_cast<std::uint32_t>(values.size()));
        values.insert(values.end(), bytes.begin(), bytes.end());
    }
    while (keys.size() % 4u != 0u) keys.push_back(0u);
    std::vector<std::uint8_t> out(20u);
    const auto key_table = static_cast<std::uint32_t>(20u + index.size());
    put32(out, 0u, 0x46535000u);
    put32(out, 4u, 0x00000101u);
    put32(out, 8u, key_table);
    put32(out, 12u, key_table + static_cast<std::uint32_t>(keys.size()));
    put32(out, 16u, static_cast<std::uint32_t>(entries.size()));
    out.insert(out.end(), index.begin(), index.end());
    out.insert(out.end(), keys.begin(), keys.end());
    out.insert(out.end(), values.begin(), values.end());
    return out;
}

std::map<std::string, std::string> parse_sfo(const std::vector<std::uint8_t> &in, std::uint32_t &parental) {
    std::map<std::string, std::string> out;
    if (in.size() < 20u || get32(in, 0u) != 0x46535000u) return out;
    const std::uint32_t key_table = get32(in, 8u), data_table = get32(in, 12u), count = get32(in, 16u);
    for (std::uint32_t i = 0; i < count && 20u + i * 16u + 16u <= in.size(); ++i) {
        const std::size_t at = 20u + i * 16u;
        const std::size_t key_at = key_table + (in[at] | (in[at + 1u] << 8u));
        const std::uint32_t format = in[at + 2u] | (in[at + 3u] << 8u), length = get32(in, at + 4u);
        const std::size_t data_at = data_table + get32(in, at + 12u);
        if (key_at >= in.size() || data_at + length > in.size()) continue;
        std::string key;
        for (std::size_t k = key_at; k < in.size() && in[k] != 0u; ++k) key.push_back(static_cast<char>(in[k]));
        if (format == 0x0404u && length >= 4u) {
            if (key == "PARENTAL_LEVEL") parental = get32(in, data_at);
            continue;
        }
        std::string text(in.begin() + static_cast<std::ptrdiff_t>(data_at), in.begin() + static_cast<std::ptrdiff_t>(data_at + length));
        while (!text.empty() && text.back() == '\0') text.pop_back();
        out[key] = text;
    }
    return out;
}

bool matches(const std::string &pattern, const std::string &name) {
    if (pattern.empty() || pattern == "<>") return true;
    std::size_t p = 0, n = 0, star = std::string::npos, mark = 0;
    while (n < name.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == name[n])) {
            ++p;
            ++n;
        } else if (p < pattern.size() && (pattern[p] == '*' || pattern.compare(p, 2, "<>") == 0)) {
            p += pattern[p] == '*' ? 1u : 2u;
            star = p;
            mark = n;
        } else if (star != std::string::npos) {
            p = star;
            n = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && (pattern[p] == '*' || pattern.compare(p, 2, "<>") == 0)) p += pattern[p] == '*' ? 1u : 2u;
    return p == pattern.size();
}

std::string json_string(const std::string &s) {
    std::string out = "\"";
    for (const unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c < 0x20u) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out + "\"";
}

class Store {
public:
    Store(psprecomp::GuestMemory &memory, const fs::path &memstick) : m_(memory), memstick_(memstick) {}

    std::string text(std::uint32_t address, std::size_t limit) const {
        std::string out;
        for (std::size_t i = 0; address != 0u && i < limit; ++i) {
            const char c = static_cast<char>(m_.load8(address + static_cast<std::uint32_t>(i)));
            if (c == '\0') break;
            out.push_back(c);
        }
        return out;
    }

    void put_text(std::uint32_t address, std::size_t size, const std::string &value) {
        for (std::size_t i = 0; i < size; ++i)
            m_.store8(address + static_cast<std::uint32_t>(i), i + 1u < size && i < value.size() ? static_cast<std::uint8_t>(value[i]) : 0u);
    }

    fs::path root() const { return memstick_ / "PSP" / "SAVEDATA"; }
    std::string game(std::uint32_t p) const { return text(p + kGameName, 13); }
    fs::path dir(std::uint32_t p, const std::string &name) const {
        const std::string code = game(p);
        return safe_component(code, 12u) && safe_component(name, 20u) ? root() / (code + name) : fs::path{};
    }

    bool recover_directory(const fs::path &d) const {
        if (d.empty()) return false;
        fs::path staged = d; staged += ".txn";
        fs::path backup = d; backup += ".bak";
        std::error_code ec;
        const bool live = fs::exists(d, ec); ec.clear();
        const bool old = fs::exists(backup, ec); ec.clear();
        const bool next = fs::exists(staged, ec); ec.clear();
        if (live) {
            if (old) fs::remove_all(backup, ec);
            ec.clear();
            if (next) fs::remove_all(staged, ec);
            return !ec;
        }
        if (old) {
            fs::rename(backup, d, ec);
            if (ec) return false;
            ec.clear();
            if (next) fs::remove_all(staged, ec);
            return !ec;
        }
        if (next) {
            fs::rename(staged, d, ec);
            return !ec;
        }
        return true;
    }

    Slot slot(const std::string &game, const std::string &name) const {
        Slot s;
        s.name = name;
        if (!safe_component(game, 12u) || !safe_component(name, 20u)) return s;
        const fs::path d = root() / (game + name);
        std::error_code ec;
        s.exists = fs::is_directory(d, ec);
        if (!s.exists) return s;
        std::uint32_t parental = 0;
        auto sfo = parse_sfo(read_all(d / "PARAM.SFO"), parental);
        s.title = sfo["TITLE"];
        s.savedata_title = sfo["SAVEDATA_TITLE"];
        s.detail = sfo["SAVEDATA_DETAIL"];
        for (const auto &file : fs::directory_iterator(d, ec)) s.time = std::max(s.time, modified(file.path()));
        return s;
    }

    std::vector<std::string> saves(const std::string &game, const std::string &pattern) const {
        std::vector<std::string> out;
        if (!safe_component(game, 12u)) return out;
        std::error_code ec;
        if (!fs::is_directory(root(), ec)) return out;
        for (const auto &entry : fs::directory_iterator(root(), ec)) {
            const std::string name = entry.path().filename().string();
            if (name.ends_with(".txn") || name.ends_with(".bak")) continue;
            if (!entry.is_directory(ec) || name.size() < game.size() || name.compare(0, game.size(), game) != 0) continue;
            if (matches(pattern, name.substr(game.size()))) out.push_back(name.substr(game.size()));
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    std::uint32_t load(std::uint32_t p, const std::string &name, bool rw_errors, bool secure_mode) {
        const fs::path d = dir(p, name);
        if (d.empty()) return rw_errors ? kRwNoData : kLoadNoData;
        if (!recover_directory(d)) return rw_errors ? kRwBroken : kLoadBroken;
        std::error_code ec;
        if (!fs::is_directory(d, ec)) return rw_errors ? kRwNoData : kLoadNoData;
        const std::string file = text(p + kFileName, 13);
        if (!file.empty()) {
            if (!safe_file_name(file)) return rw_errors ? kRwFileNotFound : kLoadFileNotFound;
            if (!fs::exists(d / file, ec)) return rw_errors ? kRwFileNotFound : kLoadFileNotFound;
            // PPSSPP's SavedataParam::Load defaults secureMode to true for
            // AUTOLOAD/LOAD as well as READDATA paths.  The SFO flag marks
            // encrypted secure files independently of the utility mode.
            if (secure_mode && is_secure_mode3(d, file)) return load_secure(p, d, file, rw_errors);
            const auto bytes = read_all(d / file);
            const std::uint32_t cap = m_.load32(p + kDataBufSize);
            if (bytes.size() > cap) return rw_errors ? kRwBroken : 0x8011030Au;
            copy_out(bytes, m_.load32(p + kDataBuf), cap, p + kDataSize);
        }
        std::uint32_t parental = 0;
        auto sfo = parse_sfo(read_all(d / "PARAM.SFO"), parental);
        if (!sfo.empty()) {
            put_text(p + kTitle, 0x80u, sfo["TITLE"]);
            put_text(p + kSavedataTitle, 0x80u, sfo["SAVEDATA_TITLE"]);
            put_text(p + kDetail, 0x400u, sfo["SAVEDATA_DETAIL"]);
            m_.store8(p + kParental, static_cast<std::uint8_t>(parental));
        }
        for (std::uint32_t i = 0; i < 4u; ++i) {
            const std::uint32_t data = p + kIcon0 + i * 16u;
            if (m_.load32(data) == 0u || m_.load32(data + 4u) == 0u) continue;
            const auto bytes = read_all(d / kSystemFiles[i]);
            if (!bytes.empty()) copy_out(bytes, m_.load32(data), m_.load32(data + 4u), data + 8u);
        }
        return 0u;
    }

    bool is_secure_mode3(const fs::path &directory, const std::string &filename) const {
        std::map<std::string, SfoValue> values;
        if (!parse_sfo_values(read_all(directory / "PARAM.SFO"), values)) return false;
        const auto params = values.find("SAVEDATA_PARAMS");
        const auto files = values.find("SAVEDATA_FILE_LIST");
        if (params == values.end() || params->second.bytes.size() < 1u || files == values.end() ||
            files->second.bytes.size() % 32u != 0u) return false;
        if (params->second.bytes[0] != 0x21u) return false;
        for (std::size_t at = 0; at + 32u <= files->second.bytes.size(); at += 32u) {
            const auto *entry = files->second.bytes.data() + at;
            const auto end = std::find(entry, entry + 13u, 0u);
            if (end != entry && std::string(reinterpret_cast<const char *>(entry), static_cast<std::size_t>(end - entry)) == filename)
                return true;
        }
        return false;
    }

    std::uint32_t load_secure(std::uint32_t p, const fs::path &directory, const std::string &filename, bool rw_errors) {
        const std::uint32_t request_size = m_.load32(p);
        const std::uint32_t secure_version = request_size >= kSavedataFullParamSize ? m_.load32(p + kSavedataSecureVersion) : 0xFFFFFFFFu;
        const std::uint32_t capacity = m_.load32(p + kDataBufSize);
        const std::uint32_t output_address = m_.load32(p + kDataBuf);
        m_.store32(p + kDataSize, 0u);
        if (request_size < kSavedataFullParamSize || secure_version > 3u) return kLoadParam;
        if (secure_version != 1u && !guest_key_present(p)) return kLoadParam;

        std::map<std::string, SfoValue> values;
        if (!parse_sfo_values(read_all(directory / "PARAM.SFO"), values)) return kLoadBroken;
        const auto params_it = values.find("SAVEDATA_PARAMS");
        const auto files_it = values.find("SAVEDATA_FILE_LIST");
        if (params_it == values.end() || params_it->second.bytes.size() < 128u ||
            params_it->second.bytes[0] != 0x21u || files_it == values.end() ||
            files_it->second.bytes.size() % 32u != 0u) return kLoadBroken;

        pspweb::crypto::savedata::Block expected_hash{};
        bool found_hash = false;
        for (std::size_t at = 0; at + 32u <= files_it->second.bytes.size(); at += 32u) {
            const auto *entry = files_it->second.bytes.data() + at;
            const auto end = std::find(entry, entry + 13u, 0u);
            if (end == entry + 13u) continue;
            const std::string listed(reinterpret_cast<const char *>(entry), static_cast<std::size_t>(end - entry));
            if (listed == filename) {
                std::copy_n(entry + 13u, expected_hash.size(), expected_hash.begin());
                found_hash = true;
                break;
            }
        }
        if (!found_hash) return kLoadBroken;

        const auto encrypted = read_all(directory / filename);
        if (encrypted.size() < 16u) return kLoadBroken;
        const std::size_t plaintext_size = encrypted.size() - 16u;
        if (plaintext_size > capacity || output_address == 0u || plaintext_size > UINT32_MAX)
            return rw_errors ? kRwBadParams : kLoadBroken;
        std::uint8_t *guest_output = m_.raw_pointer(output_address, static_cast<std::uint32_t>(plaintext_size));
        if (guest_output == nullptr && plaintext_size != 0u) return rw_errors ? kRwBadParams : kLoadBroken;

        pspweb::crypto::savedata::Key key{};
        for (std::size_t i = 0; i < key.size(); ++i) key[i] = m_.load8(p + kSavedataKey + static_cast<std::uint32_t>(i));
        std::vector<std::uint8_t> plaintext;
        const auto status = pspweb::crypto::savedata::decrypt_payload(encrypted, key, expected_hash, plaintext_size, plaintext);
        key.fill(0);
        if (status != pspweb::crypto::savedata::Error::None) {
            if (std::getenv("PSPWEB_TRACE_SAVEDATA") != nullptr)
                std::cerr << "[savedata] secure-load file=" << filename << " secure_version=" << secure_version
                          << " sfo_mode=3 payload_size=" << plaintext_size << " key_present=yes crypto_status="
                          << static_cast<unsigned>(status) << " result=0x" << std::hex
                          << (rw_errors ? kRwBroken : kLoadBroken) << std::dec << "\n";
            return rw_errors ? kRwBroken : kLoadBroken;
        }

        // Do not expose bytes to guest memory until the mode-3 MAC has passed.
        if (!plaintext.empty()) std::memcpy(guest_output, plaintext.data(), plaintext.size());
        m_.store32(p + kDataSize, static_cast<std::uint32_t>(plaintext.size()));
        apply_metadata(p, directory, values);
        if (std::getenv("PSPWEB_TRACE_SAVEDATA") != nullptr)
            std::cerr << "[savedata] secure-load file=" << filename << " secure_version=" << secure_version
                      << " sfo_mode=3 payload_size=" << plaintext.size() << " key_present=yes crypto_status=0 result=0\n";
        return 0u;
    }

    bool guest_key_present(std::uint32_t p) const {
        std::uint8_t aggregate = 0u;
        for (std::uint32_t i = 0; i < 16u; ++i) aggregate |= m_.load8(p + kSavedataKey + i);
        return aggregate != 0u;
    }

    void apply_metadata(std::uint32_t p, const fs::path &directory, const std::map<std::string, SfoValue> &values) {
        auto get = [&](const char *key) -> const SfoValue * {
            const auto it = values.find(key);
            return it == values.end() ? nullptr : &it->second;
        };
        const std::string title = sfo_text(get("TITLE"));
        const std::string savedata_title = sfo_text(get("SAVEDATA_TITLE"));
        const std::string detail = sfo_text(get("SAVEDATA_DETAIL"));
        const SfoValue *parental = get("PARENTAL_LEVEL");
        if (!title.empty() || !savedata_title.empty() || !detail.empty()) {
            put_text(p + kTitle, 0x80u, title);
            put_text(p + kSavedataTitle, 0x80u, savedata_title);
            put_text(p + kDetail, 0x400u, detail);
            if (parental != nullptr && parental->bytes.size() >= 4u) {
                const std::uint32_t value = static_cast<std::uint32_t>(parental->bytes[0]) |
                    (static_cast<std::uint32_t>(parental->bytes[1]) << 8u) |
                    (static_cast<std::uint32_t>(parental->bytes[2]) << 16u) |
                    (static_cast<std::uint32_t>(parental->bytes[3]) << 24u);
                m_.store8(p + kParental, static_cast<std::uint8_t>(value));
            }
        }
        for (std::uint32_t i = 0; i < 4u; ++i) {
            const std::uint32_t item = p + kIcon0 + i * 16u;
            const std::uint32_t address = m_.load32(item), capacity = m_.load32(item + 4u);
            if (address == 0u || capacity == 0u) continue;
            const auto bytes = read_all(directory / kSystemFiles[i]);
            if (!bytes.empty()) copy_out(bytes, address, capacity, item + 8u);
        }
    }

    std::uint32_t save(std::uint32_t p, const std::string &name, bool data_only, bool secure_write = false) {
        const fs::path d = dir(p, name);
        if (d.empty()) return kSaveAccessError;
        std::error_code ec;
        if (!recover_directory(d)) return kSaveAccessError;
        fs::create_directories(d.parent_path(), ec);
        if (ec) return kSaveAccessError;
        const std::string file = text(p + kFileName, 13);
        const std::uint32_t buf = m_.load32(p + kDataBuf), size = m_.load32(p + kDataSize);
        if (size > m_.load32(p + kDataBufSize)) return kRwBadParams;
        if (secure_write) return save_secure(p, d, file, buf, size, data_only);
        fs::create_directories(d, ec);
        if (ec) return kSaveAccessError;
        // Never replace an authenticated mode-3 payload through a plaintext path.
        if (!file.empty() && is_secure_mode3(d, file)) return kSaveParam;
        if (!file.empty() && buf != 0u) {
            if (!safe_file_name(file)) return kSaveAccessError;
            const std::uint8_t *data = m_.raw_pointer(buf, size);
            if ((data == nullptr && size != 0u) || !write_all(d / file, data, size)) return kSaveAccessError;
        }
        if (!data_only || !fs::exists(d / "PARAM.SFO", ec)) {
            const std::vector<SfoEntry> sfo = {
                {"CATEGORY", 0x0204u, "MS", 0u, 4u},
                {"PARENTAL_LEVEL", 0x0404u, {}, m_.load8(p + kParental), 4u},
                {"SAVEDATA_DETAIL", 0x0204u, text(p + kDetail, 0x400u), 0u, 0x400u},
                {"SAVEDATA_DIRECTORY", 0x0204u, game(p) + name, 0u, 0x40u},
                {"SAVEDATA_FILE_LIST", 0x0004u, {}, 0u, 0xC60u},
                {"SAVEDATA_PARAMS", 0x0004u, {}, 0u, 0x80u},
                {"SAVEDATA_TITLE", 0x0204u, text(p + kSavedataTitle, 0x80u), 0u, 0x80u},
                {"TITLE", 0x0204u, text(p + kTitle, 0x80u), 0u, 0x80u},
            };
            const auto bytes = build_sfo(sfo);
            if (!write_all(d / "PARAM.SFO", bytes.data(), bytes.size())) return kSaveAccessError;
        }
        for (std::uint32_t i = 0; i < 4u && !data_only; ++i) {
            const std::uint32_t data = p + kIcon0 + i * 16u, address = m_.load32(data), length = m_.load32(data + 8u);
            if (address == 0u || length == 0u) continue;
            if (const std::uint8_t *bytes = m_.raw_pointer(address, length)) write_all(d / kSystemFiles[i], bytes, length);
        }
        return 0u;
    }

    std::uint32_t save_secure(std::uint32_t p, const fs::path &d, const std::string &file,
                              std::uint32_t buffer, std::uint32_t size, bool data_only) {
        const std::uint32_t secure_version = m_.load32(p + kSavedataSecureVersion);
        // PSP secureVersion 2 selects crypt mode 3 for all SDKs. Resistance's
        // verified UCES01184 profile uses version 0 with SAVEDATA_PARAMS=0x21
        // (mode 3); versions 1/3 are unkeyed mode 1 and modern version 0 may
        // select mode 5, which this backend intentionally does not implement.
        if (m_.load32(p) < kSavedataFullParamSize || (secure_version != 0u && secure_version != 2u) ||
            !guest_key_present(p) || !safe_file_name(file)) return kSaveParam;
        if (size > m_.load32(p + kDataBufSize)) return kRwBadParams;
        const std::uint8_t *plain = m_.raw_pointer(buffer, size);
        if (plain == nullptr && size != 0u) return kRwBadParams;
        pspweb::crypto::savedata::Key key{};
        for (std::size_t i = 0; i < key.size(); ++i) key[i] = m_.load8(p + kSavedataKey + static_cast<std::uint32_t>(i));
        std::vector<std::uint8_t> encrypted;
        pspweb::crypto::savedata::Block mac{};
        const auto crypto_status = pspweb::crypto::savedata::encrypt_payload(
            std::span<const std::uint8_t>(plain, size), key, encrypted, mac);
        if (crypto_status != pspweb::crypto::savedata::Error::None) { key.fill(0); return kSaveParam; }
        std::vector<std::uint8_t> verify;
        const auto verify_status = pspweb::crypto::savedata::decrypt_payload(encrypted, key, mac, size, verify);
        if (verify_status != pspweb::crypto::savedata::Error::None || verify.size() != size ||
            !std::equal(verify.begin(), verify.end(), plain)) { key.fill(0); return kSaveParam; }
        key.fill(0);

        std::map<std::string, SfoValue> values;
        const auto existing_sfo = read_all(d / "PARAM.SFO");
        if (!existing_sfo.empty()) {
            if (!parse_sfo_values(existing_sfo, values)) return kSaveParam;
        } else {
            const std::vector<SfoEntry> defaults = {
                {"CATEGORY", 0x0204u, "MS", 0u, 4u},
                {"PARENTAL_LEVEL", 0x0404u, {}, m_.load8(p + kParental), 4u},
                {"SAVEDATA_DETAIL", 0x0204u, text(p + kDetail, 0x400u), 0u, 0x400u},
                {"SAVEDATA_DIRECTORY", 0x0204u, game(p) + d.filename().string().substr(game(p).size()), 0u, 0x40u},
                {"SAVEDATA_FILE_LIST", 0x0004u, {}, 0u, 0xC60u},
                {"SAVEDATA_PARAMS", 0x0004u, {}, 0u, 0x80u},
                {"SAVEDATA_TITLE", 0x0204u, text(p + kSavedataTitle, 0x80u), 0u, 0x80u},
                {"TITLE", 0x0204u, text(p + kTitle, 0x80u), 0u, 0x80u},
            };
            if (!parse_sfo_values(build_sfo(defaults), values)) return kSaveParam;
        }
        auto params = values.find("SAVEDATA_PARAMS");
        auto files = values.find("SAVEDATA_FILE_LIST");
        if (params == values.end() || params->second.bytes.size() < 128u || files == values.end() ||
            files->second.bytes.size() % 32u != 0u) return kSaveParam;
        if (!data_only) {
            auto replace_text = [&](const char *name, const std::string &text) {
                auto it = values.find(name);
                if (it == values.end() || (it->second.format != 0x0204u && it->second.format != 0x0004u)) return;
                auto &value = it->second;
                const std::size_t capacity = value.maximum;
                if (capacity == 0u) return;
                value.bytes.assign(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(std::min(text.size(), capacity - 1u)));
                value.bytes.push_back(0u);
                if (value.format == 0x0004u) value.bytes.resize(capacity, 0u);
            };
            replace_text("TITLE", text(p + kTitle, 0x80u));
            replace_text("SAVEDATA_TITLE", text(p + kSavedataTitle, 0x80u));
            replace_text("SAVEDATA_DETAIL", text(p + kDetail, 0x400u));
            replace_text("SAVEDATA_DIRECTORY", game(p) + d.filename().string().substr(game(p).size()));
            auto parental = values.find("PARENTAL_LEVEL");
            if (parental != values.end() && parental->second.format == 0x0404u && parental->second.maximum >= 4u) {
                parental->second.bytes.resize(4u);
                put32(parental->second.bytes, 0u, m_.load8(p + kParental));
            }
        }
        params->second.bytes[0] = 0x21u;
        std::size_t slot = files->second.bytes.size();
        for (std::size_t at = 0; at + 32u <= files->second.bytes.size(); at += 32u) {
            const auto *entry = files->second.bytes.data() + at;
            const auto end = std::find(entry, entry + 13u, 0u);
            if (end == entry && slot == files->second.bytes.size()) slot = at;
            if (end != entry && std::string(reinterpret_cast<const char *>(entry), static_cast<std::size_t>(end - entry)) == file) {
                slot = at; break;
            }
        }
        if (slot == files->second.bytes.size()) return kSaveParam;
        auto *entry = files->second.bytes.data() + slot;
        std::fill_n(entry, 32u, 0u);
        std::copy(file.begin(), file.end(), entry);
        std::copy(mac.begin(), mac.end(), entry + 13u);
        const auto sfo_bytes = serialize_sfo_values(values);
        if (sfo_bytes.empty()) return kSaveParam;

        fs::path staged = d; staged += ".txn";
        fs::path backup = d; backup += ".bak";
        std::error_code ec;
        fs::remove_all(staged, ec); ec.clear();
        if (fs::exists(d, ec)) {
            fs::copy(d, staged, fs::copy_options::recursive, ec);
            if (ec) return kSaveAccessError;
        } else if (!fs::create_directory(staged, ec) || ec) return kSaveAccessError;
        if (!write_all(staged / file, encrypted.data(), encrypted.size()) ||
            !write_all(staged / "PARAM.SFO", sfo_bytes.data(), sfo_bytes.size())) {
            fs::remove_all(staged, ec); return kSaveAccessError;
        }
        if (!sync_path(staged, true)) { fs::remove_all(staged, ec); return kSaveAccessError; }
        // Validate the staged image using the same read authenticator before it can replace a profile.
        const auto staged_bytes = read_all(staged / file);
        std::vector<std::uint8_t> staged_plain;
        if (pspweb::crypto::savedata::decrypt_payload(staged_bytes, key_from_guest(p), mac, size, staged_plain) !=
                pspweb::crypto::savedata::Error::None || staged_plain.size() != size ||
            !std::equal(staged_plain.begin(), staged_plain.end(), plain)) {
            fs::remove_all(staged, ec); return kSaveParam;
        }
        fs::remove_all(backup, ec); ec.clear();
        if (fs::exists(d, ec)) {
            fs::rename(d, backup, ec);
            if (ec) { fs::remove_all(staged, ec); return kSaveAccessError; }
            if (!sync_path(d.parent_path(), true)) return kSaveAccessError;
        }
        fs::rename(staged, d, ec);
        if (ec) {
            std::error_code restore;
            if (fs::exists(backup, restore)) fs::rename(backup, d, restore);
            return kSaveAccessError;
        }
        if (!sync_path(d.parent_path(), true)) return kSaveAccessError;
        fs::remove_all(backup, ec);
        m_.store32(p + kDataSize, size);
        return 0u;
    }

    pspweb::crypto::savedata::Key key_from_guest(std::uint32_t p) const {
        pspweb::crypto::savedata::Key key{};
        for (std::size_t i = 0; i < key.size(); ++i) key[i] = m_.load8(p + kSavedataKey + static_cast<std::uint32_t>(i));
        return key;
    }

    std::uint32_t remove(std::uint32_t p, const std::string &name) {
        const fs::path d = dir(p, name);
        if (d.empty()) return kDeleteNoData;
        std::error_code ec;
        if (!fs::is_directory(d, ec)) return kDeleteNoData;
        fs::remove_all(d, ec);
        return 0u;
    }

    std::uint32_t erase(std::uint32_t p, const std::string &name) {
        const fs::path d = dir(p, name);
        if (d.empty()) return kRwNoData;
        std::error_code ec;
        if (!fs::is_directory(d, ec)) return kRwNoData;
        const std::string file = text(p + kFileName, 13);
        if (!safe_file_name(file) || !fs::remove(d / file, ec)) return kRwFileNotFound;
        return 0u;
    }

    std::uint32_t sizes(std::uint32_t p) {
        std::uint32_t result = 0u;
        if (const std::uint32_t free = m_.load32(p + kMsFree)) {
            m_.store32(free, 0x8000u);
            m_.store32(free + 4u, 0x8000u);
            m_.store32(free + 8u, 0x100000u);
            put_text(free + 12u, 8u, "1 GB");
        }
        if (const std::uint32_t data = m_.load32(p + kMsData)) {
            const std::string game_code = text(data, 13), save_name = text(data + 16u, 20);
            const fs::path d = safe_component(game_code, 12u) && safe_component(save_name, 20u)
                                   ? root() / (game_code + save_name) : fs::path{};
            std::error_code ec;
            if (fs::is_directory(d, ec)) {
                std::uint64_t bytes = 0u;
                for (const auto &file : fs::directory_iterator(d, ec)) bytes += file.is_regular_file(ec) ? file.file_size(ec) : 0u;
                usage(data + 36u, bytes);
            } else {
                usage(data + 36u, 0u);
                result = kSizesNoData;
            }
        }
        if (const std::uint32_t needed = m_.load32(p + kUtilityData)) {
            std::uint64_t bytes = m_.load32(p + kDataSize) + 0x1330u;
            for (std::uint32_t i = 0; i < 4u; ++i) bytes += m_.load32(p + kIcon0 + i * 16u + 8u);
            usage(needed, bytes);
        }
        return result;
    }

    std::uint32_t list(std::uint32_t p) {
        const std::uint32_t ids = m_.load32(p + kIdList);
        if (ids == 0u) return 0u;
        const std::uint32_t max = m_.load32(ids), entries = m_.load32(ids + 8u);
        const std::string game_code = game(p), pattern = text(p + kSaveName, 20);
        const auto names = saves(game_code, pattern);
        std::uint32_t count = 0;
        for (const auto &name : names) {
            if (count >= max || entries == 0u) break;
            const std::uint32_t e = entries + count * 72u;
            const std::time_t when = slot(game(p), name).time;
            m_.store32(e, 0x11FFu);
            for (std::uint32_t t = 0; t < 3u; ++t) date(e + 4u + t * 16u, when);
            put_text(e + 52u, 20u, name);
            ++count;
        }
        m_.store32(ids + 4u, count);
        if (std::getenv("PSPWEB_TRACE_SAVEDATA") != nullptr) {
            std::cerr << "[savedata] list game_id=" << game_code << " pattern=" << pattern
                      << " found=" << names.size() << " returned=" << count << " max=" << max;
            for (const auto &name : names) std::cerr << " save_dir=" << name;
            std::cerr << "\n";
        }
        return 0u;
    }

    std::uint32_t files(std::uint32_t p) {
        const std::uint32_t list = m_.load32(p + kFileList);
        const fs::path d = dir(p, text(p + kSaveName, 20));
        std::error_code ec;
        if (!fs::is_directory(d, ec)) return kRwNoData;
        if (list == 0u) return 0u;
        std::uint32_t counts[3] = {}, written[3] = {};
        for (const auto &file : fs::directory_iterator(d, ec)) {
            if (!file.is_regular_file(ec)) continue;
            const std::string name = file.path().filename().string();
            const bool system = name == "PARAM.SFO" ||
                                std::any_of(std::begin(kSystemFiles), std::end(kSystemFiles), [&](const char *s) { return name == s; });
            const int kind = system ? 2 : 1;
            ++counts[kind];
            const std::uint32_t max = m_.load32(list + static_cast<std::uint32_t>(kind) * 4u);
            const std::uint32_t entries = m_.load32(list + 24u + static_cast<std::uint32_t>(kind) * 4u);
            if (entries == 0u || written[kind] >= max) continue;
            const std::uint32_t e = entries + written[kind]++ * 80u;
            const std::uint64_t size = file.file_size(ec);
            m_.store32(e, 0x21FFu);
            m_.store32(e + 4u, 0u);
            m_.store32(e + 8u, static_cast<std::uint32_t>(size));
            m_.store32(e + 12u, static_cast<std::uint32_t>(size >> 32u));
            for (std::uint32_t t = 0; t < 3u; ++t) date(e + 16u + t * 16u, modified(file.path()));
            put_text(e + 64u, 16u, name);
        }
        for (int kind = 0; kind < 3; ++kind) m_.store32(list + 12u + static_cast<std::uint32_t>(kind) * 4u, written[kind]);
        return 0u;
    }

private:
    void copy_out(const std::vector<std::uint8_t> &bytes, std::uint32_t address, std::uint32_t capacity, std::uint32_t size_field) {
        const auto length = static_cast<std::uint32_t>(std::min<std::size_t>(bytes.size(), capacity));
        if (address != 0u && length != 0u)
            if (std::uint8_t *out = m_.raw_pointer(address, length)) std::memcpy(out, bytes.data(), length);
        m_.store32(size_field, length);
    }

    void usage(std::uint32_t at, std::uint64_t bytes) {
        const auto clusters = static_cast<std::uint32_t>((bytes + 0x7FFFu) / 0x8000u);
        const std::uint32_t kb = clusters * 32u;
        char label[8];
        std::snprintf(label, sizeof label, "%u KB", kb);
        m_.store32(at, clusters);
        m_.store32(at + 4u, kb);
        put_text(at + 8u, 8u, label);
        m_.store32(at + 16u, kb);
        put_text(at + 20u, 8u, label);
    }

    void date(std::uint32_t at, std::time_t when) {
        std::tm t{};
        localtime_r(&when, &t);
        m_.store16(at, static_cast<std::uint16_t>(t.tm_year + 1900));
        m_.store16(at + 2u, static_cast<std::uint16_t>(t.tm_mon + 1));
        m_.store16(at + 4u, static_cast<std::uint16_t>(t.tm_mday));
        m_.store16(at + 6u, static_cast<std::uint16_t>(t.tm_hour));
        m_.store16(at + 8u, static_cast<std::uint16_t>(t.tm_min));
        m_.store16(at + 10u, static_cast<std::uint16_t>(t.tm_sec));
        m_.store32(at + 12u, 0u);
    }

    psprecomp::GuestMemory &m_;
    fs::path memstick_;
};

struct Savedata {
    std::uint32_t status = 0, params = 0, mode = 0;
    bool waiting = false;
    std::vector<Slot> slots;
    std::unique_ptr<Store> store;
};

Savedata &state(std::shared_ptr<void> &slot) {
    if (!slot) slot = std::make_shared<Savedata>();
    return *static_cast<Savedata *>(slot.get());
}

void saves_changed() {
#ifdef __EMSCRIPTEN__
    EM_ASM({ if (Module.pspSavesChanged) Module.pspSavesChanged(); });
#endif
}

int initial_choice(const std::vector<Slot> &slots, std::uint32_t focus, const std::string &current) {
    const auto n = static_cast<int>(slots.size());
    auto pick = [&](bool newest) {
        int best = -1;
        for (int i = 0; i < n; ++i)
            if (slots[static_cast<std::size_t>(i)].exists &&
                (best < 0 || (newest ? slots[static_cast<std::size_t>(i)].time > slots[static_cast<std::size_t>(best)].time
                                     : slots[static_cast<std::size_t>(i)].time < slots[static_cast<std::size_t>(best)].time)))
                best = i;
        return best;
    };
    auto empty = [&](bool first) {
        for (int k = 0; k < n; ++k) {
            const int i = first ? k : n - 1 - k;
            if (!slots[static_cast<std::size_t>(i)].exists) return i;
        }
        return -1;
    };
    int choice = -1;
    switch (focus) {
    case 1: choice = 0; break;
    case 2: choice = n - 1; break;
    case 3: choice = pick(true); break;
    case 4: choice = pick(false); break;
    case 7: choice = empty(true); break;
    case 8: choice = empty(false); break;
    default:
        for (int i = 0; i < n; ++i)
            if (slots[static_cast<std::size_t>(i)].name == current) choice = i;
        break;
    }
    return std::clamp(choice, 0, n - 1);
}

} // namespace

bool savedata_persistence_selftest(const std::filesystem::path &directory) {
    const fs::path test_root = directory / "M14-SAVEDATA-SELFTEST";
    std::error_code ec;
    fs::remove_all(test_root, ec);
    if (ec) return false;
    constexpr std::uint32_t params = 0x08801000u, buffer = 0x08802000u;
    const std::string payload = "Resistance savedata restart test: UCES01184 elevator checkpoint marker";
    {
        psprecomp::GuestMemory memory;
        Store store(memory, test_root);
        store.put_text(params + kGameName, 13u, "UCES01184");
        store.put_text(params + kSaveName, 20u, "DEVTEST0");
        store.put_text(params + kFileName, 13u, "STATE.BIN");
        store.put_text(params + kTitle, 0x80u, "Resistance: Retribution");
        store.put_text(params + kSavedataTitle, 0x80u, "M14 persistence test");
        store.put_text(params + kDetail, 0x400u, "isolated save/load round trip");
        memory.store32(params + kDataBuf, buffer);
        memory.store32(params + kDataBufSize, 256u);
        memory.store32(params + kDataSize, static_cast<std::uint32_t>(payload.size()));
        for (std::size_t i = 0; i < payload.size(); ++i) memory.store8(buffer + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(payload[i]));
        if (store.save(params, "DEVTEST0", false) != 0u) return false;
    }
    // A fresh guest memory and Store represent a new application process.
    {
        psprecomp::GuestMemory memory;
        Store store(memory, test_root);
        store.put_text(params + kGameName, 13u, "UCES01184");
        store.put_text(params + kSaveName, 20u, "DEVTEST0");
        store.put_text(params + kFileName, 13u, "STATE.BIN");
        memory.store32(params + kDataBuf, buffer);
        memory.store32(params + kDataBufSize, 256u);
        if (!store.slot("UCES01184", "DEVTEST0").exists || store.load(params, "DEVTEST0", false, true) != 0u ||
            memory.load32(params + kDataSize) != payload.size()) return false;
        for (std::size_t i = 0; i < payload.size(); ++i)
            if (memory.load8(buffer + static_cast<std::uint32_t>(i)) != static_cast<std::uint8_t>(payload[i])) return false;
        if (!store.slot("UCES01184", "DEVTEST0").title.starts_with("Resistance")) return false;
        if (store.save(params, "../ESCAPE", false) != kSaveAccessError) return false;
    }
    fs::remove_all(test_root, ec);
    return !ec;
}

bool savedata_secure_read_selftest(const std::filesystem::path &save_directory) {
    if (!fs::is_directory(save_directory)) return false;
    constexpr std::uint32_t params = 0x08801000u, buffer = 0x08802000u;
    psprecomp::GuestMemory memory;
    Store store(memory, save_directory.parent_path().parent_path().parent_path());
    store.put_text(params + kGameName, 13u, "UCES01184");
    store.put_text(params + kSaveName, 20u, "0000");
    store.put_text(params + kFileName, 13u, "DATA.BIN");
    memory.store32(params, kSavedataFullParamSize);
    memory.store32(params + kDataBuf, buffer);
    memory.store32(params + kDataBufSize, 0x10000u);
    memory.store32(params + kDataSize, 0xFFFFFFFFu);
    memory.store32(params + kSavedataSecureVersion, 0u);
    std::fill_n(memory.raw_pointer(buffer, 64u), 64u, 0xA5u);

    // Metadata and file list are recognized, but without the runtime key this
    // request must fail closed and leave the guest's output region untouched.
    const std::uint32_t no_key = store.load(params, "0000", false, true);
    if (no_key != kLoadParam || memory.load32(params + kDataSize) != 0u) return false;
    for (std::uint32_t i = 0; i < 64u; ++i) if (memory.load8(buffer + i) != 0xA5u) return false;

    // A wrong key exercises the actual fixture's authentication hash and must
    // reject ciphertext without publishing any plaintext.
    pspweb::crypto::savedata::Key wrong_key{};
    wrong_key.fill(0xA5u);
    for (std::uint32_t i = 0; i < wrong_key.size(); ++i) memory.store8(params + kSavedataKey + i, wrong_key[i]);
    const std::uint32_t wrong_key_result = store.load(params, "0000", false, true);
    wrong_key.fill(0u);
    if (wrong_key_result != kLoadBroken || memory.load32(params + kDataSize) != 0u) return false;
    for (std::uint32_t i = 0; i < 64u; ++i) if (memory.load8(buffer + i) != 0xA5u) return false;

    // Alter one ciphertext byte in an isolated temporary copy while preserving
    // its SFO hash. This also must fail authentication and keep the guest buffer.
    const fs::path temp = fs::temp_directory_path() / "pspweb-secure-save-hle-selftest";
    std::error_code ec;
    fs::remove_all(temp, ec);
    fs::create_directories(temp, ec);
    if (ec) return false;
    fs::copy(save_directory, temp / "UCES011840000", fs::copy_options::recursive, ec);
    if (ec) { fs::remove_all(temp, ec); return false; }
    const fs::path altered_file = temp / "UCES011840000" / "DATA.BIN";
    auto altered = read_all(altered_file);
    if (altered.size() < 17u) { fs::remove_all(temp, ec); return false; }
    altered[16] ^= 1u;
    if (!write_all(altered_file, altered.data(), altered.size())) { fs::remove_all(temp, ec); return false; }
    Store altered_store(memory, temp.parent_path());
    const std::uint32_t altered_result = altered_store.load_secure(params, temp / "UCES011840000", "DATA.BIN", true);
    const bool untouched = altered_result == kRwBroken && memory.load32(params + kDataSize) == 0u &&
        std::all_of(memory.raw_pointer(buffer, 64u), memory.raw_pointer(buffer, 64u) + 64u,
                    [](std::uint8_t byte) { return byte == 0xA5u; });
    fs::remove_all(temp, ec);
    return untouched && !ec;
}

bool savedata_secure_write_selftest(const std::filesystem::path &directory) {
    const fs::path test_root = directory / "M14-SECURE-WRITE-SELFTEST";
    std::error_code ec;
    fs::remove_all(test_root, ec);
    if (ec) return false;
    constexpr std::uint32_t params = 0x08801000u, buffer = 0x08802000u, output = 0x08803000u;
    const std::string first = "fresh mode-3 Resistance profile payload";
    const std::string second = "updated mode-3 payload survives process restart";
    const fs::path save_dir = test_root / "PSP" / "SAVEDATA" / "UCES01184DEVTEST0";
    bool ok = false;
    const char *failed_at = "setup";
    {
        psprecomp::GuestMemory memory;
        Store store(memory, test_root);
        store.put_text(params + kGameName, 13u, "UCES01184");
        store.put_text(params + kSaveName, 20u, "DEVTEST0");
        store.put_text(params + kFileName, 13u, "STATE.BIN");
        store.put_text(params + kTitle, 0x80u, "Resistance secure write test");
        store.put_text(params + kSavedataTitle, 0x80u, "Disposable test profile");
        store.put_text(params + kDetail, 0x400u, "mode 3 authenticated persistence");
        memory.store32(params, kSavedataFullParamSize);
        memory.store32(params + kSavedataSecureVersion, 0u);
        memory.store32(params + kDataBuf, buffer);
        memory.store32(params + kDataBufSize, 512u);
        for (std::uint32_t i = 0; i < 16u; ++i) memory.store8(params + kSavedataKey + i, static_cast<std::uint8_t>(0x41u + i));
        auto set_payload = [&](const std::string &payload) {
            memory.store32(params + kDataSize, static_cast<std::uint32_t>(payload.size()));
            for (std::size_t i = 0; i < payload.size(); ++i) memory.store8(buffer + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(payload[i]));
        };
        failed_at = "create encrypted profile";
        set_payload(first);
        if (store.save(params, "DEVTEST0", false, true) != 0u || memory.load32(params + kDataSize) != first.size()) goto done;
        {
            const auto cipher = read_all(save_dir / "STATE.BIN");
            std::map<std::string, SfoValue> values;
            if (cipher.size() != 16u + first.size() || parse_sfo_values(read_all(save_dir / "PARAM.SFO"), values) == false ||
                values["SAVEDATA_PARAMS"].bytes[0] != 0x21u || !store.is_secure_mode3(save_dir, "STATE.BIN")) goto done;
            memory.store32(params + kSavedataSecureVersion, 3u);
            if (store.save(params, "DEVTEST0", true, true) != kSaveParam || read_all(save_dir / "STATE.BIN") != cipher) goto done;
            memory.store32(params + kSavedataSecureVersion, 2u);
            store.put_text(params + kFileName, 13u, "AUX.BIN");
            const std::string version_two = "secureVersion 2 also selects mode 3";
            memory.store32(params + kDataSize, static_cast<std::uint32_t>(version_two.size()));
            for (std::size_t i = 0; i < version_two.size(); ++i) memory.store8(buffer + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(version_two[i]));
            if (store.save(params, "DEVTEST0", true, true) != 0u || !store.is_secure_mode3(save_dir, "AUX.BIN")) goto done;
            memory.store32(params + kSavedataSecureVersion, 0u);
            store.put_text(params + kFileName, 13u, "STATE.BIN");
            SfoValue custom{0x0204u, 8u, {'K','E','E','P','M','E',0u,0u}};
            values["VENDOR_TAG"] = custom;
            const auto custom_sfo = serialize_sfo_values(values);
            if (custom_sfo.empty() || !write_all(save_dir / "PARAM.SFO", custom_sfo.data(), custom_sfo.size())) goto done;
            const std::array<std::uint8_t, 5> unrelated{1u, 7u, 9u, 3u, 2u};
            if (!write_all(save_dir / "UNRELATED.BIN", unrelated.data(), unrelated.size())) goto done;
        }
        failed_at = "preserving unrelated metadata and updating profile";
        set_payload(second);
        if (store.save(params, "DEVTEST0", true, true) != 0u) goto done;
        {
            std::map<std::string, SfoValue> values;
            const auto sfo = read_all(save_dir / "PARAM.SFO");
            const auto file = read_all(save_dir / "STATE.BIN");
            if (!parse_sfo_values(sfo, values) || values["VENDOR_TAG"].bytes.size() != 8u ||
                !std::equal(values["VENDOR_TAG"].bytes.begin(), values["VENDOR_TAG"].bytes.begin() + 6, "KEEPME") ||
                read_all(save_dir / "UNRELATED.BIN") != std::vector<std::uint8_t>({1u,7u,9u,3u,2u}) ||
                file.size() != 16u + second.size()) goto done;
        }
        failed_at = "authenticated read-back";
        store.put_text(params + kFileName, 13u, "STATE.BIN");
        memory.store32(params + kDataBuf, output);
        memory.store32(params + kDataBufSize, 512u);
        if (store.load(params, "DEVTEST0", true, true) != 0u || memory.load32(params + kDataSize) != second.size()) goto done;
        for (std::size_t i = 0; i < second.size(); ++i) if (memory.load8(output + static_cast<std::uint32_t>(i)) != static_cast<std::uint8_t>(second[i])) goto done;

        // Restart-style recovery: the old live directory is in .bak and an incomplete stage exists.
        failed_at = "interrupted transaction recovery";
        fs::path backup = save_dir; backup += ".bak";
        fs::path staged = save_dir; staged += ".txn";
        fs::rename(save_dir, backup, ec);
        if (ec) goto done;
        fs::create_directory(staged, ec);
        if (ec) goto done;
        const std::array<std::uint8_t, 3> incomplete{0xFFu, 0u, 0xFFu};
        if (!write_all(staged / "STATE.BIN", incomplete.data(), incomplete.size())) goto done;
        if (store.load(params, "DEVTEST0", true, true) != 0u || fs::exists(backup) || fs::exists(staged) ||
            memory.load32(params + kDataSize) != second.size()) goto done;
        for (std::size_t i = 0; i < second.size(); ++i) if (memory.load8(output + static_cast<std::uint32_t>(i)) != static_cast<std::uint8_t>(second[i])) goto done;

        // Wrong key must fail before publishing output bytes.
        failed_at = "wrong-key rejection";
        for (std::uint32_t i = 0; i < 16u; ++i) memory.store8(params + kSavedataKey + i, static_cast<std::uint8_t>(0xA0u + i));
        std::fill_n(memory.raw_pointer(output, 512u), 512u, 0xA5u);
        if (store.load(params, "DEVTEST0", true, true) != kRwBroken || memory.load32(params + kDataSize) != 0u ||
            !std::all_of(memory.raw_pointer(output, 512u), memory.raw_pointer(output, 512u) + 512u,
                         [](std::uint8_t byte) { return byte == 0xA5u; })) goto done;

        // Tampering with ciphertext while preserving SFO authentication metadata must reject.
        failed_at = "tampered-payload rejection";
        fs::path tampered_root = test_root / "tampered";
        fs::create_directories(tampered_root, ec);
        if (ec) goto done;
        fs::copy(test_root / "PSP", tampered_root / "PSP", fs::copy_options::recursive, ec);
        if (ec) goto done;
        auto tampered = read_all(tampered_root / "PSP" / "SAVEDATA" / "UCES01184DEVTEST0" / "STATE.BIN");
        if (tampered.size() < 17u) goto done;
        tampered[16] ^= 0x80u;
        if (!write_all(tampered_root / "PSP" / "SAVEDATA" / "UCES01184DEVTEST0" / "STATE.BIN", tampered.data(), tampered.size())) goto done;
        Store tampered_store(memory, tampered_root);
        for (std::uint32_t i = 0; i < 16u; ++i) memory.store8(params + kSavedataKey + i, static_cast<std::uint8_t>(0x41u + i));
        if (tampered_store.load(params, "DEVTEST0", true, true) != kRwBroken) goto done;
        ok = true;
    }
done:
    if (!ok) std::cerr << "[savedata-secure-write-selftest] failure stage=" << failed_at << "\n";
    fs::remove_all(test_root, ec);
    return ok && !ec;
}

void Kernel::install_savedata() {
    Savedata &sd = state(savedata_);
    sd.store = std::make_unique<Store>(rt_.memory(), memstick_root_);
    auto add = [this](std::uint32_t nid, const char *name, std::function<std::uint32_t(Ctx &)> body) {
        rt_.register_hle("sceUtility", nid, [body](psprecomp::Runtime &, Ctx &ctx) { finish(ctx, body(ctx)); });
        rt_.nids().add("sceUtility", nid, name);
        char key[40];
        std::snprintf(key, sizeof key, "sceUtility:0x%08X", nid);
        registered_.insert(key);
    };

    add(0x50C4CD57u, "sceUtilitySavedataInitStart", [&sd, this](Ctx &ctx) {
        Store &s = *sd.store;
        auto &m = rt_.memory();
        const std::uint32_t p = ctx.gpr[4], mode = m.load32(p + kMode);
        const std::string name = s.text(p + kSaveName, 20);
        static constexpr const char *mode_names[] = {"AUTOLOAD", "AUTOSAVE", "LOAD", "SAVE", "LISTLOAD", "LISTSAVE", "LISTDELETE", "LISTALLDELETE", "SIZES", "AUTODELETE", "DELETE", "LIST", "FILES", "MAKEDATASECURE", "MAKEDATA", "READDATASECURE", "READDATA", "WRITEDATASECURE", "WRITEDATA", "ERASESECURE", "ERASE", "DELETEDATA", "GETSIZE"};
        const char *mode_name = mode < std::size(mode_names) ? mode_names[mode] : "UNKNOWN";
        const std::uint32_t struct_size = m.load32(p);
        const std::uint32_t secure_version = struct_size >= kSavedataFullParamSize ? m.load32(p + kSavedataSecureVersion) : 0u;
        bool key_present = false;
        if (struct_size >= kSavedataFullParamSize) {
            for (std::uint32_t i = 0; i < 16u; ++i) key_present |= m.load8(p + kSavedataKey + i) != 0u;
        }
        std::cerr << "[savedata] enter operation=" << mode_name << " mode=" << mode << " struct_size=" << struct_size
                  << " game_id=" << s.game(p) << " save_dir=" << name << " filename=" << s.text(p + kFileName, 13)
                  << " secure_version=" << secure_version << " key_present=" << (key_present ? "yes" : "no")
                  << " memstick=" << s.root().string() << "\n";
        sd = Savedata{1u, p, mode, false, {}, std::move(sd.store)};
        std::uint32_t result = 0u;
        bool changed = false;
        switch (mode) {
        case kAutoLoad: case kLoad: result = s.load(p, name, false, true); break;
        case kReadData: result = s.load(p, name, true, true); break;
        case kReadDataSecure: result = s.load(p, name, true, true); break;
        case kAutoSave: case kSave: case kMakeData:
            result = s.save(p, name, false, struct_size >= kSavedataFullParamSize && secure_version <= 3u && key_present);
            changed = true;
            break;
        case kMakeDataSecure:
            result = s.save(p, name, false, true);
            changed = true;
            break;
        case kWriteDataSecure:
            result = s.save(p, name, true, true);
            changed = true;
            break;
        case kWriteData:
            result = s.save(p, name, true);
            changed = true;
            break;
        case kAutoDelete: case kDelete: case kDeleteData:
            result = s.remove(p, name);
            changed = true;
            break;
        case kErase: case kEraseSecure:
            result = s.erase(p, name);
            changed = true;
            break;
        case kSizes: case kGetSize: result = s.sizes(p); break;
        case kList: result = s.list(p); break;
        case kFiles: result = s.files(p); break;
        case kListAllDelete: {
            const auto names = s.saves(s.game(p), s.text(p + kSaveName, 20));
            if (names.empty()) result = kDeleteNoData;
            else {
                for (const auto &save_name : names) {
                    const std::uint32_t removed = s.remove(p, save_name);
                    if (removed != 0u) { result = removed; break; }
                }
                changed = true;
            }
            break;
        }
        case kListLoad: case kListSave: case kListDelete: {
            std::vector<std::string> names;
            if (const std::uint32_t list = m.load32(p + kSaveNameList); list != 0u)
                for (std::uint32_t i = 0; i < 256u; ++i) {
                    const std::string n = s.text(list + i * 20u, 20);
                    if (n.empty()) break;
                    names.push_back(n);
                }
            if (names.empty()) names = mode == kListSave ? std::vector<std::string>{name} : s.saves(s.game(p), "");
            for (const auto &n : names) {
                Slot slot = s.slot(s.game(p), n);
                if (mode == kListSave || slot.exists) sd.slots.push_back(std::move(slot));
            }
            if (sd.slots.empty()) {
                result = mode == kListLoad ? kLoadNoData : kDeleteNoData;
                break;
            }
            const int focus = initial_choice(sd.slots, m.load32(p + kFocus), name);
            sd.waiting = true;
#ifdef __EMSCRIPTEN__
            std::string json = std::string("{\"mode\":\"") + (mode == kListLoad ? "load" : mode == kListSave ? "save" : "delete") +
                               "\",\"focus\":" + std::to_string(focus) + ",\"root\":" + json_string(s.root().string()) + ",\"game\":" +
                               json_string(s.game(p)) + ",\"slots\":[";
            for (std::size_t i = 0; i < sd.slots.size(); ++i) {
                const Slot &slot = sd.slots[i];
                json += std::string(i ? "," : "") + "{\"name\":" + json_string(slot.name) + ",\"exists\":" + (slot.exists ? "true" : "false") +
                        ",\"title\":" + json_string(slot.title) + ",\"subtitle\":" + json_string(slot.savedata_title) +
                        ",\"detail\":" + json_string(slot.detail) + ",\"time\":" + std::to_string(static_cast<long long>(slot.time)) + "}";
            }
            json += "]}";
            if (EM_ASM_INT({ return Module.pspSaveDialog ? (Module.pspSaveDialog(JSON.parse(UTF8ToString($0))), 1) : 0; }, json.c_str()))
                return 0u;
            savedata_choose(focus);
#else
            const char *forced = std::getenv("PSPWEB_SAVE_CHOICE");
            savedata_choose(forced != nullptr ? std::atoi(forced) : focus);
#endif
            return 0u;
        }
        default:
            std::cerr << "[savedata] unsupported mode " << mode << "\n";
            break;
        }
        m.store32(p + kResult, result);
        std::cerr << "[savedata] request operation=" << mode_name
                  << " struct_size=" << struct_size
                  << " game_id=" << s.game(p)
                  << " save_dir=" << name
                  << " filename=" << s.text(p + kFileName, 13)
                  << " secure_version=" << secure_version
                  << " key_present=" << (key_present ? "yes" : "no")
                  << " data_buffer_size=" << m.load32(p + kDataBufSize)
                  << " result=0x" << std::hex << result << std::dec << "\n";
        if (changed && result == 0u) saves_changed();
        return 0u;
    });
    add(0x8874DBE0u, "sceUtilitySavedataGetStatus", [&sd](Ctx &) {
        if (std::getenv("PSPWEB_TRACE_SAVEDATA") != nullptr)
            std::cerr << "[savedata] get-status current=" << sd.status << " waiting=" << (sd.waiting ? "yes" : "no") << "\n";
        const std::uint32_t status = sd.status;
        if (sd.status == 1u) sd.status = 2u;
        else if (sd.status == 2u && !sd.waiting) sd.status = 3u;
        else if (sd.status == 4u) sd.status = 0u;
        return status;
    });
    add(0xD4B95FFBu, "sceUtilitySavedataUpdate", [](Ctx &) {
        if (std::getenv("PSPWEB_TRACE_SAVEDATA") != nullptr) std::cerr << "[savedata] update\n";
        return 0u;
    });
    add(0x9790B33Cu, "sceUtilitySavedataShutdownStart", [&sd](Ctx &) {
        if (std::getenv("PSPWEB_TRACE_SAVEDATA") != nullptr)
            std::cerr << "[savedata] shutdown mode=" << sd.mode << " params=0x" << std::hex << sd.params << std::dec << "\n";
        sd.status = 4u;
        return 0u;
    });
}

void Kernel::savedata_choose(int index) {
    Savedata &sd = state(savedata_);
    if (!sd.waiting) return;
    sd.waiting = false;
    Store &s = *sd.store;
    const std::uint32_t p = sd.params;
    std::uint32_t result = kCanceled;
    if (index >= 0 && static_cast<std::size_t>(index) < sd.slots.size()) {
        const std::string name = sd.slots[static_cast<std::size_t>(index)].name;
        s.put_text(p + kSaveName, 20u, name);
        if (sd.mode == kListLoad) {
            result = s.load(p, name, false, true);
        } else if (sd.mode == kListSave) {
            result = s.save(p, name, false);
        } else {
            result = s.remove(p, name);
        }
        std::cerr << "[savedata] chose " << name << " -> 0x" << std::hex << result << std::dec << "\n";
        if (sd.mode != kListLoad && result == 0u) saves_changed();
    }
    rt_.memory().store32(p + kResult, result);
}

} // namespace pspweb
