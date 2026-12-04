#ifndef VKGL_INFO_LOG_H
#define VKGL_INFO_LOG_H

#include <algorithm>
#include <cstring>

namespace OpenGL { namespace InfoLog {
inline int copy(const char* source, int capacity, char* destination)
{
    if (capacity <= 0) return 0;
    const auto count = static_cast<int>(std::min(std::strlen(source), static_cast<size_t>(capacity - 1)));
    if (destination) {
        std::memcpy(destination, source, count);
        destination[count] = '\0';
    }
    return count;
}
}}
#endif
