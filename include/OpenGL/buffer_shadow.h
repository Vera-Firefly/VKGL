#ifndef VKGL_BUFFER_SHADOW_H
#define VKGL_BUFFER_SHADOW_H

#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace OpenGL {
class BufferShadow {
public:
    void erase(uint32_t id) {
        auto it = m_buffers.find(id);
        if (it == m_buffers.end()) return;
        m_bytes -= it->second.size();
        m_buffers.erase(it);
    }
    void allocate(uint32_t id, size_t size, const void* data) {
        erase(id);
        if (!size || size > max_buffer_bytes || size > max_total_bytes - m_bytes) return;
        auto& bytes = m_buffers[id];
        bytes.resize(size);
        if (data) std::memcpy(bytes.data(), data, size);
        m_bytes += size;
    }
    void write(uint32_t id, size_t offset, size_t size, const void* data) {
        auto it = m_buffers.find(id);
        if (it == m_buffers.end() || offset > it->second.size() || size > it->second.size() - offset) return;
        if (size) std::memcpy(it->second.data() + offset, data, size);
    }
    bool read(uint32_t id, size_t offset, size_t size, void* data) const {
        auto it = m_buffers.find(id);
        if (it == m_buffers.end() || offset > it->second.size() || size > it->second.size() - offset) return false;
        if (size) std::memcpy(data, it->second.data() + offset, size);
        return true;
    }
private:
    static constexpr size_t max_buffer_bytes = 1024 * 1024;
    static constexpr size_t max_total_bytes = 32 * 1024 * 1024;
    size_t m_bytes = 0;
    std::unordered_map<uint32_t, std::vector<uint8_t>> m_buffers;
};
}
#endif
