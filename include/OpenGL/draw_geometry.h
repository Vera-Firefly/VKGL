#ifndef VKGL_DRAW_GEOMETRY_H
#define VKGL_DRAW_GEOMETRY_H

#include <algorithm>
#include <cstdint>

namespace OpenGL { namespace DrawGeometry {
struct IndexedRange { int32_t count; uint32_t offset; int32_t base_vertex; };
struct Rect { int32_t x, y; uint32_t width, height; };

inline Rect scissor(uint32_t width, uint32_t height, bool presenting,
                    bool enabled, const int32_t* box)
{
    if (!enabled) return {0, 0, width, height};
    const int64_t left = std::max<int64_t>(0, std::min<int64_t>(width, box[0]));
    const int64_t bottom = std::max<int64_t>(0, std::min<int64_t>(height, box[1]));
    const int64_t right = std::max(left, std::min<int64_t>(width, int64_t(box[0]) + box[2]));
    const int64_t top = std::max(bottom, std::min<int64_t>(height, int64_t(box[1]) + box[3]));
    return {static_cast<int32_t>(left), static_cast<int32_t>(presenting ? height - top : bottom),
            static_cast<uint32_t>(right - left), static_cast<uint32_t>(top - bottom)};
}

inline float viewport_y(uint32_t target_height, int32_t y, bool presenting)
{
    return presenting ? float(target_height) - float(y) : float(y);
}
}}
#endif
