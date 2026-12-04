#ifndef VKGL_BLIT_GEOMETRY_H
#define VKGL_BLIT_GEOMETRY_H

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace OpenGL { namespace BlitGeometry {
// Clip both rectangles using the same interpolation interval to preserve scaling.
inline bool clip_axis(double& s0, double& s1, double& d0, double& d1,
                      int32_t source_size, int32_t destination_size,
                      bool scissor, int32_t origin, int32_t extent) {
    double lo = 0, hi = 1;
    const auto constrain = [&](double start, double end, double minimum, double maximum) {
        const double delta = end - start;
        if (!delta) return start >= minimum && start <= maximum;
        double a = (minimum - start) / delta, b = (maximum - start) / delta;
        if (a > b) std::swap(a, b);
        lo = std::max(lo, a); hi = std::min(hi, b);
        return hi > lo;
    };
    const double dmin = scissor ? std::max<double>(0, origin) : 0;
    const double dmax = scissor ? std::min<double>(destination_size, double(origin) + extent) : destination_size;
    if (dmax <= dmin || !constrain(s0, s1, 0, source_size) || !constrain(d0, d1, dmin, dmax)) return false;
    const double ss = s0, dd = d0, ds = s1 - s0, dt = d1 - d0;
    s0 = std::round(ss + lo * ds); s1 = std::round(ss + hi * ds);
    d0 = std::round(dd + lo * dt); d1 = std::round(dd + hi * dt);
    return s0 != s1 && d0 != d1;
}
}}
#endif
