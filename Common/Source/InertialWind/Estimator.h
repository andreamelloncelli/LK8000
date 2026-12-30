/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// The wind estimate of a glider from a phone's inertial sensors, GPS and an
// optional airspeed (README.md and SECURITY.md of this folder).
// Producer side, any thread, lock-free: PushGyro, PushAccel, PushMagnetic.
// Consumer side, the calculation loop only: everything else.
// It knows nothing of Android or LK8000: it receives numbers.

#ifndef INERTIALWIND_ESTIMATOR_H
#define INERTIALWIND_ESTIMATOR_H

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "SampleBuffer.h"
#include "WindFilter.h"
#include "YawRate.h"

namespace inertial_wind {

class Estimator {
 public:
  enum class State { kOff, kInitializing, kValid, kHeld, kUnavailable };

  struct Output {
    State state = State::kOff;
    bool publish = false;     // put east/north in the wind store now
    int quality = 0;          // 1 to 5 when publish is true
    double east = 0.0;        // m/s
    double north = 0.0;       // m/s
    double speed = 0.0;       // m/s
    double from_deg = 0.0;    // degrees, the direction the wind blows from
    double uncertainty = 0.0; // m/s, two standard deviations as published
    double airspeed = 0.0;    // m/s, diagnosis
    double latency = 0.0;     // s, diagnosis
    double turned_deg = 0.0;  // diagnosis
  };

  struct Params {
    double turn_rate_threshold = 2.0 * kDegToRad;  // rad/s: below, the glider is not turning
    double min_turn_phone_deg = 90.0;
    double min_turn_instrument_deg = 45.0;
    double publish_limit = 1.0;      // m/s, on the published uncertainty
    double inflation = 2.0;          // the filter's uncertainty is optimistic
    double floor = 0.3;              // m/s, never publish a smaller uncertainty
    double publish_interval = 5.0;   // s
    double confirm_step = 3.0;       // m/s: a larger change needs confirmation
    double confirm_agree = 1.5;      // m/s: estimates agree within this
    int confirm_count = 3;
    double held_growth_per_min = 1.0;        // m/s
    double held_growth_per_100m = 1.0;       // m/s
    double airspeed_sd = 0.5;
    double airspeed_fresh = 3.0;     // s
    double sensors_fresh = 2.0;      // s
    double max_wind = 30.0;
    double max_gps_jump = 40.0;      // m/s in one update
    double block = 0.1;              // s, length of a heading-rate block
  };

  Estimator() noexcept = default;
  explicit Estimator(const Params& p) noexcept : params_(p) {}

  // ---- producer side ----
  void PushGyro(std::int64_t event_ns, std::int64_t arrival_ns, double x, double y, double z) noexcept {
    Push(SampleKind::kGyro, event_ns, arrival_ns, x, y, z);
  }
  void PushAccel(std::int64_t event_ns, std::int64_t arrival_ns, double x, double y, double z) noexcept {
    Push(SampleKind::kAccel, event_ns, arrival_ns, x, y, z);
  }
  void PushMagnetic(std::int64_t event_ns, std::int64_t arrival_ns, double x, double y, double z) noexcept {
    Push(SampleKind::kMagnetic, event_ns, arrival_ns, x, y, z);
  }
  void SetActive(bool on) noexcept { active_.store(on, std::memory_order_release); }
  bool Active() const noexcept { return active_.load(std::memory_order_acquire); }

  // ---- consumer side ----
  void SetFlying(bool flying) noexcept;
  void SetWindInUse(double east, double north, bool known) noexcept;
  void SetAltitude(double meters) noexcept {
    if (std::isfinite(meters) && std::fabs(meters) < 20000.0) {
      altitude_ = meters;
    }
  }
  void OnAirspeed(std::int64_t now_ns, double tas) noexcept;
  Output OnGps(std::int64_t now_ns, double east, double north, bool valid) noexcept;
  Output Poll(std::int64_t now_ns) noexcept;

  // Counters for the tests and the diagnosis.
  struct Counters {
    std::uint64_t dropped_samples = 0;   // buffer full
    std::uint64_t rejected_samples = 0;  // not finite or out of range
    std::uint64_t rejected_gps = 0;
    std::uint64_t gaps = 0;
    std::uint64_t resets = 0;
    std::uint64_t published = 0;
  };
  Counters GetCounters() const noexcept;

 private:
  void Push(SampleKind k, std::int64_t ev, std::int64_t arr, double x, double y, double z) noexcept;
  void Drain() noexcept;
  void OnGyro(const Sample& s, double mono_s) noexcept;
  void CloseBlock(double end_s) noexcept;
  double ToMono(const Sample& s) noexcept;
  void ResetAll() noexcept;
  Output MakeOutput(double now_s) noexcept;

  static constexpr std::size_t kCapacity = 2048;  // about 10 s of gyroscope, accelerometer and compass

  Params params_{};
  std::atomic<bool> active_{false};
  SampleBuffer<kCapacity> buffer_{};
  WindFilter filter_{};

  // sensor streams
  std::array<std::int64_t, 3> last_event_ns_{{INT64_MIN, INT64_MIN, INT64_MIN}};
  std::array<std::int64_t, 256> offsets_{};
  std::size_t offset_n_ = 0;
  std::size_t offset_i_ = 0;
  std::int64_t offset_ns_ = 0;
  Vec3 accel_{};
  double accel_time_ = -1e9;
  bool got_gyro_ = false;
  bool got_accel_ = false;
  std::uint64_t seen_dropped_ = 0;

  // heading-rate blocks
  double block_start_ = -1.0;
  double block_sum_ = 0.0;
  int block_n_ = 0;
  double last_block_end_ = -1e9;
  double last_rate_ = 0.0;
  double turned_ = 0.0;        // rad, since the start of the flight
  double last_turn_time_ = -1e9;

  // GPS and instrument
  bool have_gps_ = false;
  double last_gps_e_ = 0.0, last_gps_n_ = 0.0;
  int repeated_gps_ = 0;
  std::array<bool, 10> rejected_ring_{};
  int rejected_i_ = 0;
  double airspeed_ = 0.0;
  double airspeed_time_ = -1e9;

  // state and publishing
  bool flying_ = true;
  State state_ = State::kInitializing;
  double valid_sigma_ = 0.0;
  double valid_time_ = 0.0;
  double valid_altitude_ = 0.0;
  bool had_valid_ = false;
  double altitude_ = 0.0;
  bool wind_known_ = false;
  double use_e_ = 0.0, use_n_ = 0.0;
  double last_publish_ = -1e9;
  int pending_ = 0;
  double pending_e_ = 0.0, pending_n_ = 0.0;
  Counters counters_{};
  std::atomic<std::uint64_t> rejected_samples_{0};
};

}  // namespace inertial_wind

#endif  // INERTIALWIND_ESTIMATOR_H
