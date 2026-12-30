/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Fixed-size single-producer single-consumer queue for the sensor samples.
// The producer (the sensor callback) never takes a lock and never waits: when
// the queue is full the new sample is dropped and counted, and the consumer
// treats the count as a gap in the data (SECURITY.md, 16 and 21).

#ifndef INERTIALWIND_SAMPLEBUFFER_H
#define INERTIALWIND_SAMPLEBUFFER_H

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace inertial_wind {

enum class SampleKind : std::uint8_t { kGyro, kAccel, kMagnetic };

struct Sample {
  std::int64_t event_ns = 0;    // the sensor's own clock
  std::int64_t arrival_ns = 0;  // the program's monotonic clock, at the callback
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  SampleKind kind = SampleKind::kGyro;
};

template <std::size_t Capacity>
class SampleBuffer {
  static_assert((Capacity & (Capacity - 1)) == 0, "capacity must be a power of two");

 public:
  // Producer side.
  bool Push(const Sample& s) noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t next = (head + 1) & kMask;
    if (next == tail_.load(std::memory_order_acquire)) {
      dropped_.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    data_[head] = s;
    head_.store(next, std::memory_order_release);
    return true;
  }

  // Consumer side.
  bool Pop(Sample& out) noexcept {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) {
      return false;
    }
    out = data_[tail];
    tail_.store((tail + 1) & kMask, std::memory_order_release);
    return true;
  }

  std::uint64_t Dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }

 private:
  static constexpr std::size_t kMask = Capacity - 1;
  std::array<Sample, Capacity> data_{};
  std::atomic<std::size_t> head_{0};
  std::atomic<std::size_t> tail_{0};
  std::atomic<std::uint64_t> dropped_{0};
};

}  // namespace inertial_wind

#endif  // INERTIALWIND_SAMPLEBUFFER_H
