#ifndef VKGL_SUBMISSION_BATCH_H
#define VKGL_SUBMISSION_BATCH_H

#include <cstddef>

namespace OpenGL {
namespace SubmissionBatch {
struct Shape {
    const void* queue;
    bool gpu;
    bool cpu;
    bool waits;
    bool signals;
};

template<typename GetShape>
size_t end(size_t begin, size_t count, GetShape shape)
{
    auto previous = shape(begin);
    size_t next = begin + 1;
    if (!previous.gpu || previous.cpu) return next;
    for (; next < count; ++next) {
        const auto current = shape(next);
        // Keep semaphore waits at their original boundary and submit signals before CPU consumers.
        if (previous.signals || !current.gpu || current.cpu || current.waits || current.queue != previous.queue) break;
        previous = current;
    }
    return next;
}
}
}
#endif
