#ifndef VKGL_SYNC_OBJECT_H
#define VKGL_SYNC_OBJECT_H

#include <chrono>
#include <cstdint>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace OpenGL {
class SyncObject {
public:
    enum class Result { Signaled, Timeout, Failed };
    using Poll = std::function<Result()>;
    using Wait = std::function<Result(uint64_t)>;
    void publish(Poll poll, Wait wait) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_poll = std::move(poll);
        m_wait = std::move(wait);
        m_ready = true;
        m_condition.notify_all();
    }
    void fail() { publish([] { return Result::Failed; }, [](uint64_t) { return Result::Failed; }); }
    Result poll() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_ready ? m_poll() : Result::Timeout;
    }
    Result wait(uint64_t timeout_ns) {
        const auto start = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_ready) {
            const auto bounded = std::chrono::nanoseconds(static_cast<int64_t>(
                timeout_ns > uint64_t(INT64_MAX) ? INT64_MAX : timeout_ns));
            if (!m_condition.wait_for(lock, bounded, [&] { return m_ready; })) return Result::Timeout;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start).count();
        const auto remaining = uint64_t(elapsed) < timeout_ns ? timeout_ns - uint64_t(elapsed) : 0;
        auto wait = m_wait;
        lock.unlock();
        return wait(remaining);
    }
private:
    std::mutex m_mutex;
    std::condition_variable m_condition;
    bool m_ready = false;
    Poll m_poll;
    Wait m_wait;
};
}

#endif
