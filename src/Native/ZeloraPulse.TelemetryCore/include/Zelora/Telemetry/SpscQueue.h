#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <type_traits>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)  // alignas(64) padding is intentional (no false sharing)
#endif

namespace zelora::telemetry {

// Bounded, wait-free single-producer / single-consumer queue.
// Producer: ETW consumer thread.  Consumer: engine analysis thread.
// Storage is allocated once; push/pop never allocate.
template <typename T, std::size_t Capacity>
class SpscQueue {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two.");
    static_assert(std::is_trivially_copyable_v<T>);

public:
    SpscQueue() : buffer_(std::make_unique<T[]>(Capacity)) {}
    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    bool TryPush(const T& value) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail - head_.load(std::memory_order_acquire) >= Capacity) {
            return false;
        }
        buffer_[tail & kMask] = value;
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    bool TryPop(T& value) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_.load(std::memory_order_acquire)) {
            return false;
        }
        value = buffer_[head & kMask];
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    // Pops up to `maxItems` items, invoking `fn(const T&)` for each. Returns the count.
    template <typename Fn>
    std::size_t Drain(Fn&& fn, std::size_t maxItems = Capacity) {
        std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        std::size_t n = 0;
        while (head != tail && n < maxItems) {
            fn(buffer_[head & kMask]);
            ++head;
            ++n;
        }
        head_.store(head, std::memory_order_release);
        return n;
    }

    std::size_t SizeApprox() const noexcept {
        return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;
    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
    alignas(64) std::unique_ptr<T[]> buffer_;
};

}  // namespace zelora::telemetry

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
