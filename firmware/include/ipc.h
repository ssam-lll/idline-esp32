#ifndef IDLINE_IPC_H
#define IDLINE_IPC_H

#include <atomic>
#include <cstring>
#include <type_traits>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace idline {

/**
 * Lock-free single-writer, single/multi-reader Seqlock for dual-core ESP32 IPC.
 * Invariant: only ONE task/core may call publish() concurrently.
 * Multiple readers may call read() concurrently from either core.
 */
template <typename T>
class Seqlock {
    static_assert(std::is_trivially_copyable<T>::value, "Seqlock payload must be trivially copyable");

private:
    std::atomic<uint32_t> seq_{0};
    T data_{};

public:
    Seqlock() = default;

    void publish(const T& val) {
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        // Publish odd sequence number BEFORE mutating data_ so readers retry.
        seq_.store(s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&data_, &val, sizeof(T));
        // Ensure all writes to data_ are visible before publishing even sequence number.
        std::atomic_thread_fence(std::memory_order_release);
        seq_.store(s + 2, std::memory_order_relaxed);
    }

    T read() const {
        T result{};
        uint32_t s0, s1;
        do {
            s0 = seq_.load(std::memory_order_acquire);
            while (s0 & 1U) {
                taskYIELD();
                s0 = seq_.load(std::memory_order_acquire);
            }
            std::memcpy(&result, &data_, sizeof(T));
            // Prevent loads of data_ from sinking past the validating sequence load.
            std::atomic_thread_fence(std::memory_order_acquire);
            s1 = seq_.load(std::memory_order_relaxed);
        } while (s0 != s1);
        return result;
    }
};

} // namespace idline

#endif // IDLINE_IPC_H
