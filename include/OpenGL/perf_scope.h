#ifndef VKGL_PERF_SCOPE_H
#define VKGL_PERF_SCOPE_H

#include <chrono>
#include <cstdio>

namespace OpenGL {
    class PerfScope {
    public:
        explicit PerfScope(const char* operation, double* total_ms = nullptr)
            :m_operation(operation), m_total_ms(total_ms), m_start(Clock::now()) {}
        ~PerfScope() {
            const auto end = Clock::now();
            const auto elapsed = std::chrono::duration<double, std::milli>(end - m_start).count();
            if (m_total_ms) *m_total_ms += elapsed;
            static thread_local Clock::time_point last_report;
            if (elapsed >= 100 && end - last_report >= std::chrono::seconds(1)) {
                fprintf(stderr, "[VKGL slow] operation=%s elapsed_ms=%.2f\n", m_operation, elapsed);
                last_report = end;
            }
        }
    private:
        using Clock = std::chrono::steady_clock;
        const char* m_operation;
        double* m_total_ms;
        Clock::time_point m_start;
    };
}

#endif
