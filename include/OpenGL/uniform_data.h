#ifndef VKGL_UNIFORM_DATA_H
#define VKGL_UNIFORM_DATA_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace OpenGL { namespace UniformData {
// Only a single packed default block needs one dynamic offset. Keep explicit UBOs,
// arrays and multi-block programs on their original descriptor layout.
template<class Resources>
bool uses_dynamic_offset(const Resources& resources)
{
    bool found = false;
    for (const auto& resource : resources) {
        if (resource.binding == UINT32_MAX || resource.is_sampler) continue;
        if (found || resource.buffer_blocks.size() != 1 || !resource.buffer_blocks.front().is_default_uniform_buffer)
            return false;
        found = true;
    }
    return found;
}

inline std::vector<float> transpose(const float* data, size_t count, size_t columns, size_t rows)
{
    std::vector<float> result(count * columns * rows);
    for (size_t item = 0; item < count; ++item)
        for (size_t column = 0; column < columns; ++column)
            for (size_t row = 0; row < rows; ++row)
                result[item * columns * rows + column * rows + row] =
                    data[item * columns * rows + row * columns + column];
    return result;
}

// GL matrices arrive as packed columns; default Vulkan uniform blocks use std140.
inline bool write(std::vector<uint8_t>& bytes, size_t offset, size_t count,
                  size_t element_size, size_t array_stride, size_t columns,
                  size_t rows, const void* data)
{
    if (count == 0) return true;
    if (!data || !columns || !rows || !element_size || offset > bytes.size()) return false;
    const size_t copy_size = columns > 1 ? rows * sizeof(float) : element_size;
    const size_t column_stride = columns > 1 ? 16 : 0;
    const size_t stride = array_stride ? array_stride : columns > 1 ? columns * 16 : element_size;
    if (columns > 4 || rows > 4 || copy_size > bytes.size() - offset) return false;
    const size_t remaining = bytes.size() - offset - copy_size;
    if ((columns - 1) * column_stride > remaining ||
        (count - 1) > (remaining - (columns - 1) * column_stride) / stride) return false;
    const auto* source = static_cast<const uint8_t*>(data);
    for (size_t element = 0; element < count; ++element)
        for (size_t column = 0; column < columns; ++column)
            memcpy(bytes.data() + offset + element * stride + column * column_stride,
                   source + element * element_size + column * rows * sizeof(float), copy_size);
    return true;
}
}}
#endif
