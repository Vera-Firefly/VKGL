#ifndef VKGL_TEXTURE_UPLOAD_H
#define VKGL_TEXTURE_UPLOAD_H

#include "OpenGL/types_enums.h"
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace OpenGL { namespace TextureUpload {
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
