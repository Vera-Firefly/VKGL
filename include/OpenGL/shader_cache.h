#ifndef VKGL_SHADER_CACHE_H
#define VKGL_SHADER_CACHE_H

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

namespace OpenGL { namespace ShaderCache {

constexpr size_t max_record_size = 64 * 1024 * 1024;

inline uint64_t checksum(const std::string& bytes, uint64_t seed = 14695981039346656037ull) {
    for (unsigned char c : bytes) { seed ^= c; seed *= 1099511628211ull; }
    return seed;
}

struct Writer {
    std::string bytes;
    template<class T, typename std::enable_if<std::is_arithmetic<T>::value || std::is_enum<T>::value, int>::type = 0>
    void operator()(const T& value) { bytes.append(reinterpret_cast<const char*>(&value), sizeof(value)); }
    void operator()(const std::string& value) {
        (*this)(static_cast<uint32_t>(value.size())); bytes.append(value);
    }
    template<class T> void operator()(const std::vector<T>& values) {
        (*this)(static_cast<uint32_t>(values.size()));
        for (const auto& value : values) (*this)(value);
    }
};

struct Reader {
    const std::string& bytes;
    size_t offset = 0;
    bool valid = true;
    template<class T, typename std::enable_if<std::is_arithmetic<T>::value || std::is_enum<T>::value, int>::type = 0>
    void operator()(T& value) {
        if (!valid || sizeof(value) > bytes.size() - offset) { valid = false; return; }
        if constexpr (std::is_same<T, bool>::value) {
            const auto byte = static_cast<unsigned char>(bytes[offset]);
            if (byte > 1) { valid = false; return; }
            value = byte != 0;
        } else { std::memcpy(&value, bytes.data() + offset, sizeof(value)); }
        offset += sizeof(value);
    }
    void operator()(std::string& value) {
        uint32_t count = 0; (*this)(count);
        if (!valid || count > bytes.size() - offset) { valid = false; return; }
        value.assign(bytes.data() + offset, count); offset += count;
    }
    template<class T> void operator()(std::vector<T>& values) {
        uint32_t count = 0; (*this)(count);
        if (!valid || count > (bytes.size() - offset) / sizeof(T)) { valid = false; return; }
        values.resize(count);
        for (auto& value : values) (*this)(value);
    }
    bool finished() const { return valid && offset == bytes.size(); }
};

inline bool prepare_directory(const std::filesystem::path& path) {
    if (path.empty() || !path.is_absolute()) return false;
    std::error_code error;
    std::filesystem::create_directories(path, error);
    if (error || !std::filesystem::is_directory(path, error)) return false;
    static std::atomic<uint64_t> sequence{0};
    const auto probe = path / (".write-" + std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()) + "-" + std::to_string(sequence++));
    std::ofstream file(probe, std::ios::binary);
    if (!file || !file.put('0') || !file.flush()) { file.close(); std::filesystem::remove(probe, error); return false; }
    file.close();
    std::filesystem::remove(probe, error);
    return true;
}

inline std::filesystem::path resolve_directory() {
    const char* path = std::getenv("VKGL_SHADER_CACHE_DIR");
    if (path && *path && prepare_directory(path)) return path;
    path = std::getenv("TMPDIR");
    if (path && *path) {
        const auto fallback = std::filesystem::path(path) / "vkgl-shaders";
        if (prepare_directory(fallback)) return fallback;
    }
    path = std::getenv("XDG_CACHE_HOME");
    if (path && *path) {
        const auto fallback = std::filesystem::path(path) / "vkgl-shaders";
        if (prepare_directory(fallback)) return fallback;
    }
    std::error_code error;
    const auto fallback = std::filesystem::temp_directory_path(error) / "vkgl-shaders";
    if (!error && prepare_directory(fallback)) return fallback;
    return {};
}

inline const std::filesystem::path& directory() {
    static const auto path = resolve_directory();
    return path;
}

inline std::string filename(const std::string& key) {
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx%016llx.bin",
                  static_cast<unsigned long long>(checksum(key)),
                  static_cast<unsigned long long>(checksum(key, 7809847782465536322ull)));
    return name;
}

inline bool load(const std::string& key, std::string& payload) {
    const auto dir = directory();
    if (dir.empty()) return false;
    std::ifstream file(dir / filename(key), std::ios::binary | std::ios::ate);
    if (!file) return false;
    const auto size = file.tellg();
    if (size < 0 || static_cast<uint64_t>(size) > max_record_size) return false;
    std::string bytes(static_cast<size_t>(size), '\0');
    file.seekg(0);
    if (!file.read(bytes.data(), bytes.size())) return false;
    Reader reader{bytes};
    uint32_t magic = 0; uint64_t digest = 0;
    std::string stored_key, result;
    reader(magic); reader(digest); reader(stored_key); reader(result);
    if (!reader.finished() || magic != 0x564b4301 || stored_key != key || digest != checksum(result)) return false;
    payload = std::move(result);
    std::error_code error;
    std::filesystem::last_write_time(dir / filename(key), std::filesystem::file_time_type::clock::now(), error);
    return true;
}

inline void store(const std::string& key, const std::string& payload) {
    static std::mutex mutex;
    const std::lock_guard<std::mutex> lock(mutex);
    const auto dir = directory();
    if (dir.empty() || key.size() + payload.size() + 20 > max_record_size) return;
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error) return;
    struct Entry { std::filesystem::path path; std::filesystem::file_time_type time; uintmax_t size; };
    std::vector<Entry> entries;
    uintmax_t total = 0;
    std::filesystem::directory_iterator iterator(dir, error), end;
    while (!error && iterator != end) {
        const auto entry = *iterator;
        if (entry.path().extension() == ".bin" && entry.path().filename().string().size() == 36 && entry.is_regular_file(error)) {
            const auto size = entry.file_size(error);
            const auto time = entry.last_write_time(error);
            if (!error) { entries.push_back({entry.path(), time, size}); total += size; }
        }
        iterator.increment(error);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
    size_t remaining = entries.size();
    for (const auto& entry : entries) {
        if (total + key.size() + payload.size() + 20 <= 256 * 1024 * 1024 && remaining < 1024) break;
        if (std::filesystem::remove(entry.path, error)) { total -= entry.size; --remaining; }
    }
    Writer writer;
    writer(uint32_t(0x564b4301)); writer(checksum(payload)); writer(key); writer(payload);
    static std::atomic<uint64_t> sequence{0};
    const auto destination = dir / filename(key);
    auto temporary = destination;
    temporary += "." + std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()) + "." + std::to_string(sequence++) + ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file || !file.write(writer.bytes.data(), writer.bytes.size()) || !file.flush()) {
            file.close(); std::filesystem::remove(temporary, error); return;
        }
    }
#ifdef _WIN32
    std::filesystem::remove(destination, error);
#endif
    std::filesystem::rename(temporary, destination, error);
    if (error) std::filesystem::remove(temporary, error);
}

}}
#endif
