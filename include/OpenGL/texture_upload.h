#ifndef VKGL_TEXTURE_UPLOAD_H
#define VKGL_TEXTURE_UPLOAD_H

#include "OpenGL/types_enums.h"
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace OpenGL { namespace TextureUpload {
inline bool staging_offset(size_t used, size_t& offset) {
    // Align copies for uncompressed texels of 1, 2, 3, 4, 6, 8, 12 or 16 bytes.
    constexpr size_t alignment = 48;
    if (used > std::numeric_limits<size_t>::max() - (alignment - 1)) return false;
    offset = (used + alignment - 1) / alignment * alignment;
    return true;
}

struct Unpack {
    size_t alignment, row_length, skip_rows, skip_pixels;
    bool swap_bytes;
};

inline unsigned components(PixelFormat format) {
    switch (format) {
        case PixelFormat::Red: return 1;
        case PixelFormat::RG: return 2;
        case PixelFormat::RGB: case PixelFormat::BGR: return 3;
        case PixelFormat::RGBA: case PixelFormat::BGRA: return 4;
        default: return 0;
    }
}

inline bool source_layout(size_t width, size_t height, unsigned channels, const Unpack& unpack,
                          size_t& stride, size_t& offset, size_t& size);

inline bool volume_layout(size_t width, size_t height, size_t depth, unsigned pixel_bytes,
                          const Unpack& unpack, size_t image_height, size_t skip_images,
                          size_t& stride, size_t& image_stride, size_t& offset, size_t& size) {
    if (!depth || !source_layout(width, height, pixel_bytes, unpack, stride, offset, size)) return false;
    const size_t limit = std::numeric_limits<size_t>::max();
    const size_t rows = image_height ? image_height : height;
    if (rows > limit / stride) return false;
    image_stride = rows * stride;
    if (skip_images > (limit - size) / image_stride) return false;
    const size_t skip = skip_images * image_stride;
    offset += skip;
    size += skip;
    if (depth - 1 > (limit - size) / image_stride) return false;
    size += (depth - 1) * image_stride;
    return true;
}

inline bool copy_volume(const void* source, size_t width, size_t height, size_t depth,
                        unsigned src_channels, unsigned dst_channels, unsigned component_bytes, uint32_t alpha,
                        const Unpack& unpack, size_t image_height, size_t skip_images,
                        std::vector<uint8_t>& output) {
    if (!source || !src_channels || src_channels > 4 || !dst_channels || dst_channels > 4 ||
        (component_bytes != 1 && component_bytes != 2 && component_bytes != 4)) return false;
    size_t stride, image_stride, offset, size;
    if (!volume_layout(width, height, depth, src_channels * component_bytes, unpack,
                       image_height, skip_images, stride, image_stride, offset, size)) return false;
    const size_t limit = std::numeric_limits<size_t>::max();
    if (width > limit / dst_channels / component_bytes / height / depth) return false;
    output.resize(width * height * depth * dst_channels * component_bytes);
    const auto* input = static_cast<const uint8_t*>(source) + offset;
    auto* destination = output.data();
    for (size_t z = 0; z < depth; ++z)
        for (size_t y = 0; y < height; ++y)
            for (size_t x = 0; x < width; ++x)
                for (unsigned c = 0; c < dst_channels; ++c) {
                    uint32_t value = c == 3 ? alpha : 0;
                    if (c < src_channels) {
                        const auto* component = input + z * image_stride + y * stride + (x * src_channels + c) * component_bytes;
                        if (unpack.swap_bytes)
                            for (unsigned b = 0; b < component_bytes; ++b)
                                reinterpret_cast<uint8_t*>(&value)[b] = component[component_bytes - b - 1];
                        else memcpy(&value, component, component_bytes);
                    }
                    memcpy(destination, &value, component_bytes);
                    destination += component_bytes;
                }
    return true;
}

// Compute the last byte read, including GL row padding and skipped pixels.
inline bool source_layout(size_t width, size_t height, unsigned channels, const Unpack& unpack,
                          size_t& stride, size_t& offset, size_t& size) {
    const size_t limit = std::numeric_limits<size_t>::max();
    if (!width || !height || !channels ||
        (unpack.alignment != 1 && unpack.alignment != 2 && unpack.alignment != 4 && unpack.alignment != 8)) return false;
    const size_t row = unpack.row_length ? unpack.row_length : width;
    if (row > (limit - 7) / channels || width > limit / channels) return false;
    stride = (row * channels + unpack.alignment - 1) & ~(unpack.alignment - 1);
    if (unpack.skip_pixels > limit / channels || unpack.skip_rows > limit / stride) return false;
    const size_t skip = unpack.skip_pixels * channels;
    offset = unpack.skip_rows * stride;
    if (skip > limit - offset) return false;
    offset += skip;
    if (width * channels > limit - offset) return false;
    size = offset + width * channels;
    if (height - 1 > (limit - size) / stride) return false;
    size += (height - 1) * stride;
    return true;
}

inline bool convert(const void* source, size_t width, size_t height, PixelFormat format, PixelType type,
                    const Unpack& unpack, unsigned dst_channels, bool dst_bgra, std::vector<uint8_t>& output) {
    const unsigned channels = components(format);
    const bool packed = type == PixelType::Unsigned_Int_8_8_8_8 || type == PixelType::Unsigned_Int_8_8_8_8_Rev;
    if (!source || !channels || !dst_channels || dst_channels > 4 ||
        (type != PixelType::Unsigned_Byte && !(packed && channels == 4))) return false;
    size_t stride, offset, size;
    if (!source_layout(width, height, channels, unpack, stride, offset, size) ||
        width > std::numeric_limits<size_t>::max() / dst_channels / height) return false;
    output.resize(width * height * dst_channels);
    const auto* bytes = static_cast<const uint8_t*>(source) + offset;
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            uint8_t rgba[4] = {0, 0, 0, 255};
            const auto* pixel = bytes + y * stride + x * channels;
            if (packed) {
                uint32_t value;
                memcpy(&value, pixel, 4);
                if (unpack.swap_bytes) value = ((value & 255) << 24) | ((value & 0xff00) << 8) |
                                               ((value >> 8) & 0xff00) | (value >> 24);
                for (unsigned c = 0; c < 4; ++c)
                    rgba[c] = uint8_t(value >> (type == PixelType::Unsigned_Int_8_8_8_8_Rev ? 8*c : 8*(3-c)));
            } else {
                memcpy(rgba, pixel, channels);
            }
            if (format == PixelFormat::BGRA || format == PixelFormat::BGR) {
                const auto red = rgba[0]; rgba[0] = rgba[2]; rgba[2] = red;
            }
            if (dst_bgra) { const auto red = rgba[0]; rgba[0] = rgba[2]; rgba[2] = red; }
            memcpy(output.data() + (y * width + x) * dst_channels, rgba, dst_channels);
        }
    }
    return true;
}
} }
#endif
