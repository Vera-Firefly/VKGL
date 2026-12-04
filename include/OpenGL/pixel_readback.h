#ifndef VKGL_PIXEL_READBACK_H
#define VKGL_PIXEL_READBACK_H

#include "OpenGL/texture_upload.h"
#include <algorithm>
#include <cmath>

namespace OpenGL { namespace PixelReadback {
enum class Storage { Depth16, Depth24, Depth32F, RGBA8, BGRA8 };

inline bool convert(const std::vector<uint8_t>& input, size_t width, size_t height, Storage storage,
                    bool flip, PixelFormat format, PixelType type, const TextureUpload::Unpack& pack,
                    std::vector<uint8_t>& output) {
    const bool depth = format == PixelFormat::Depth_Component;
    const bool depth_storage = storage == Storage::Depth16 || storage == Storage::Depth24 || storage == Storage::Depth32F;
    const auto channels = depth ? 1u : TextureUpload::components(format);
    const auto bytes = type == PixelType::Float || type == PixelType::Unsigned_Int ? 4u :
                       type == PixelType::Unsigned_Short ? 2u : type == PixelType::Unsigned_Byte ? 1u : 0u;
    const auto source_size = storage == Storage::Depth16 ? 2u : 4u;
    size_t stride, offset, size;
    if (depth != depth_storage || !channels || !bytes || !width || !height ||
        width > SIZE_MAX / height / source_size || input.size() < width * height * source_size ||
        !TextureUpload::source_layout(width, height, channels * bytes, pack, stride, offset, size)) return false;
    output.resize(size);
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            const auto src = input.data() + ((flip ? height - y - 1 : y) * width + x) * source_size;
            float values[4] = {0, 0, 0, 1};
            if (depth) {
                uint32_t bits = 0;
                memcpy(&bits, src, source_size);
                if (storage == Storage::Depth32F) memcpy(values, src, 4);
                else values[0] = storage == Storage::Depth16 ? float(bits) / 65535.f : float(bits & 0xffffffu) / 16777215.f;
            } else {
                for (unsigned c = 0; c < 4; ++c) values[c] = float(src[c]) / 255.f;
                if (storage == Storage::BGRA8) std::swap(values[0], values[2]);
                if (format == PixelFormat::BGR || format == PixelFormat::BGRA) std::swap(values[0], values[2]);
            }
            for (unsigned c = 0; c < channels; ++c) {
                auto dst = output.data() + offset + y * stride + (x * channels + c) * bytes;
                if (type == PixelType::Float) memcpy(dst, &values[c], 4);
                else {
                    const double normalized = std::max(0.0, std::min(1.0, double(values[c])));
                    const uint32_t value = uint32_t(normalized * (bytes == 4 ? 4294967295.0 : bytes == 2 ? 65535.0 : 255.0) + .5);
                    memcpy(dst, &value, bytes);
                }
                if (pack.swap_bytes) std::reverse(dst, dst + bytes);
            }
        }
    }
    return true;
}
}}
#endif
