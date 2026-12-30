/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

#include "Estimator.h"

#include <algorithm>
#include <cmath>

namespace inertial_wind {

namespace {

constexpr double kMaxGyro = 35.0;    // rad/s
constexpr double kMaxAccel = 100.0;  // m/s^2
constexpr double kPairWindow = 0.2;  // s between a gyroscope sample and the accelerometer used with it
constexpr double kGapSeconds = 2.0;
constexpr std::int64_t kClockJumpNs = 2'000'000'000;

constexpr double Seconds(std::int64_t ns) { return static_cast<double>(ns) * 1e-9; }

}  // namespace

void Estimator::Push(SampleKind k, std::int64_t ev, std::int64_t arr, double x, double y, double z) noexcept {
  if (!active_.load(std::memory_order_acquire)) {
    return;
  }
  const double len = std::sqrt(x * x + y * y + z * z);
  const bool bad = !std::isfinite(len) || (k == SampleKind::kGyro && len > kMaxGyro) ||
                   (k == SampleKind::kAccel && len > kMaxAccel);
  if (bad) {
    rejected_samples_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Sample s;
  s.event_ns = ev;
  s.arrival_ns = arr;
  s.x = x;
  s.y = y;
  s.z = z;
  s.kind = k;
  buffer_.Push(s);
}

double Estimator::ToMono(const Sample& s) noexcept {
  const std::int64_t off = s.arrival_ns - s.event_ns;
  if (offset_n_ > 0) {
    const std::int64_t d = off > offset_ns_ ? off - offset_ns_ : offset_ns_ - off;
    if (d > kClockJumpNs) {
      // The sensor clock jumped or drifted away from the program's clock: a gap.
      offset_n_ = 0;
      offset_i_ = 0;
      ++counters_.gaps;
      filter_.InflateHeading(10.0 * kDegToRad);
      block_start_ = -1.0;
      block_n_ = 0;
      block_sum_ = 0.0;
      last_block_end_ = -1e9;
    }
  }
  offsets_[offset_i_] = off;
  offset_i_ = (offset_i_ + 1) % offsets_.size();
  if (offset_n_ < offsets_.size()) {
    ++offset_n_;
  }
  std::int64_t mn = offsets_[0];
  for (std::size_t i = 1; i < offset_n_; ++i) {
    mn = std::min(mn, offsets_[i]);
  }
  offset_ns_ = mn;
  return Seconds(s.event_ns + offset_ns_);
}

void Estimator::Drain() noexcept {
  const std::uint64_t dropped = buffer_.Dropped();
  if (dropped != seen_dropped_) {
    // Samples were lost: missing rotation. A gap, counted; the heading is not trusted.
    seen_dropped_ = dropped;
    ++counters_.gaps;
    filter_.InflateHeading(10.0 * kDegToRad);
    block_start_ = -1.0;
    block_n_ = 0;
    block_sum_ = 0.0;
    last_block_end_ = -1e9;
  }
  Sample s;
  while (buffer_.Pop(s)) {
    const std::size_t idx = static_cast<std::size_t>(s.kind);
    if (s.event_ns <= last_event_ns_[idx]) {
      ++counters_.rejected_samples;  // backwards or repeated: dropped
      continue;
    }
    last_event_ns_[idx] = s.event_ns;
    const double t = ToMono(s);
    if (s.kind == SampleKind::kAccel) {
      accel_ = {s.x, s.y, s.z};
      accel_time_ = t;
      got_accel_ = true;
    } else if (s.kind == SampleKind::kGyro) {
      got_gyro_ = true;
      OnGyro(s, t);
    }
    // The compass is accepted and ignored in this version.
  }
}

void Estimator::OnGyro(const Sample& s, double t) noexcept {
  if (t - accel_time_ > kPairWindow || t < accel_time_ - kPairWindow) {
    return;
  }
  double r = 0.0;
  if (!YawRate({s.x, s.y, s.z}, accel_, r)) {
    ++counters_.rejected_samples;
    return;
  }
  if (block_start_ < 0.0) {
    block_start_ = t;
  }
  if (t - block_start_ >= params_.block && block_n_ > 0) {
    CloseBlock(t);
    block_start_ = t;
    block_sum_ = 0.0;
    block_n_ = 0;
  }
  block_sum_ += r;
  ++block_n_;
}

void Estimator::CloseBlock(double end_s) noexcept {
  const double rate = block_sum_ / block_n_;
  double dt = params_.block;
  bool gap = false;
  if (last_block_end_ > -1e8) {
    dt = end_s - last_block_end_;
    gap = dt > kGapSeconds;
  }
  if (gap) {
    ++counters_.gaps;
    filter_.InflateHeading((10.0 + 2.0 * dt) * kDegToRad);
  } else if (dt > 0.0 && filter_.Initialised()) {
    filter_.Predict(rate, dt);
  }
  if (!gap && std::fabs(rate) > params_.turn_rate_threshold) {
    turned_ += std::fabs(rate) * dt;
    last_turn_time_ = end_s;
  }
  last_rate_ = rate;
  last_block_end_ = end_s;
}

void Estimator::OnAirspeed(std::int64_t now_ns, double tas) noexcept {
  if (std::isfinite(tas) && tas > 0.0) {
    airspeed_ = tas;
    airspeed_time_ = Seconds(now_ns);
  }
}

void Estimator::SetWindInUse(double east, double north, bool known) noexcept {
  wind_known_ = known && std::isfinite(east) && std::isfinite(north);
  use_e_ = east;
  use_n_ = north;
}

void Estimator::ResetAll() noexcept {
  filter_ = WindFilter();
  turned_ = 0.0;
  last_turn_time_ = -1e9;
  had_valid_ = false;
  state_ = State::kInitializing;
  pending_ = 0;
  rejected_ring_.fill(false);
  have_gps_ = false;
  repeated_gps_ = 0;
  ++counters_.resets;
}

void Estimator::SetFlying(bool flying) noexcept {
  if (flying != flying_) {
    flying_ = flying;
    ResetAll();
    --counters_.resets;  // a take-off or landing is not a fault
  }
}

Estimator::Output Estimator::Poll(std::int64_t now_ns) noexcept {
  if (!Active()) {
    return Output{};
  }
  Drain();
  return MakeOutput(Seconds(now_ns));
}

Estimator::Output Estimator::OnGps(std::int64_t now_ns, double east, double north, bool valid) noexcept {
  if (!Active()) {
    return Output{};
  }
  Drain();
  const double now = Seconds(now_ns);
  bool use = valid && std::isfinite(east) && std::isfinite(north);
  if (use && have_gps_) {
    if (east == last_gps_e_ && north == last_gps_n_) {
      use = ++repeated_gps_ < 3;  // a frozen GPS
    } else {
      repeated_gps_ = 0;
    }
    if (use && std::hypot(east - last_gps_e_, north - last_gps_n_) > params_.max_gps_jump) {
      use = false;
    }
  }
  if (!use) {
    ++counters_.rejected_gps;
    if (std::isfinite(east) && std::isfinite(north)) {
      last_gps_e_ = east;
      last_gps_n_ = north;
      have_gps_ = true;
    }
    return MakeOutput(now);
  }
  last_gps_e_ = east;
  last_gps_n_ = north;
  have_gps_ = true;

  const bool instrument = now - airspeed_time_ <= params_.airspeed_fresh;
  filter_.SetInstrument(instrument);
  if (!filter_.Initialised()) {
    filter_.Reset(east, north);
    return MakeOutput(now);
  }
  bool bad = filter_.UpdateGps(east, north, last_rate_) == WindFilter::GpsResult::kRejected;
  if (bad) {
    ++counters_.rejected_gps;
  }
  if (instrument) {
    filter_.UpdateAirspeed(airspeed_, params_.airspeed_sd);
  }
  if (std::hypot(filter_.WindEast(), filter_.WindNorth()) >= params_.max_wind) {
    bad = true;
  }
  rejected_ring_[static_cast<std::size_t>(rejected_i_)] = bad;
  rejected_i_ = (rejected_i_ + 1) % static_cast<int>(rejected_ring_.size());
  const int fails = static_cast<int>(std::count(rejected_ring_.begin(), rejected_ring_.end(), true));
  if (fails >= 5 || !filter_.Sane()) {
    ResetAll();
  }
  return MakeOutput(now);
}

Estimator::Output Estimator::MakeOutput(double now) noexcept {
  Output out;
  out.turned_deg = turned_ / kDegToRad;
  if (!got_gyro_ || !got_accel_) {
    out.state = State::kUnavailable;
    state_ = out.state;
    return out;
  }
  if (!filter_.Initialised()) {
    out.state = State::kInitializing;
    state_ = out.state;
    return out;
  }
  const bool instrument = now - airspeed_time_ <= params_.airspeed_fresh;
  const double min_turn = instrument ? params_.min_turn_instrument_deg : params_.min_turn_phone_deg;
  const bool turning = now - last_turn_time_ <= 2.0 && now - last_block_end_ <= params_.sensors_fresh;
  const double sigma = std::max(params_.floor, params_.inflation * filter_.WindSigma());
  out.east = filter_.WindEast();
  out.north = filter_.WindNorth();
  out.speed = std::hypot(out.east, out.north);
  double from = std::atan2(-out.east, -out.north) / kDegToRad;
  if (from < 0.0) {
    from += 360.0;
  }
  out.from_deg = from;
  out.airspeed = filter_.Airspeed();
  out.latency = filter_.Latency();
  out.uncertainty = sigma;

  if (turned_ >= min_turn * kDegToRad && turning && sigma <= params_.publish_limit) {
    out.state = State::kValid;
    had_valid_ = true;
    valid_sigma_ = sigma;
    valid_time_ = now;
    valid_altitude_ = altitude_;
  } else if (had_valid_) {
    out.state = State::kHeld;
    const double grown = valid_sigma_ + params_.held_growth_per_min * (now - valid_time_) / 60.0 +
                         params_.held_growth_per_100m * std::fabs(altitude_ - valid_altitude_) / 100.0;
    out.uncertainty = std::isfinite(grown) ? std::min(std::max(sigma, grown), 100.0) : sigma;
  } else {
    out.state = State::kInitializing;
  }
  state_ = out.state;

  if (out.state != State::kValid || !flying_) {
    return out;
  }
  // Quality from the uncertainty; nothing is published above the limit.
  int quality = 0;
  if (sigma <= 0.5) {
    quality = 5;
  } else if (sigma <= 1.0) {
    quality = 4;
  } else if (sigma <= 1.5) {
    quality = 3;
  } else if (sigma <= 2.0) {
    quality = 2;
  }
  if (quality == 0 || !std::isfinite(out.east) || !std::isfinite(out.north) || out.speed >= params_.max_wind) {
    return out;
  }
  // A large change from the wind in use must be confirmed by consecutive estimates.
  if (wind_known_ && std::hypot(out.east - use_e_, out.north - use_n_) > params_.confirm_step) {
    if (pending_ > 0 && std::hypot(out.east - pending_e_, out.north - pending_n_) < params_.confirm_agree) {
      ++pending_;
    } else {
      pending_ = 1;
      pending_e_ = out.east;
      pending_n_ = out.north;
    }
    if (pending_ < params_.confirm_count) {
      return out;
    }
  } else {
    pending_ = 0;
  }
  if (now - last_publish_ < params_.publish_interval) {
    return out;
  }
  last_publish_ = now;
  pending_ = 0;
  out.publish = true;
  out.quality = quality;
  ++counters_.published;
  return out;
}

Estimator::Counters Estimator::GetCounters() const noexcept {
  Counters c = counters_;
  c.dropped_samples = buffer_.Dropped();
  c.rejected_samples += rejected_samples_.load(std::memory_order_relaxed);
  return c;
}

}  // namespace inertial_wind
