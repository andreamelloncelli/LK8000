/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Synthetic flights for the tests of the wind module: a glider in three
// dimensions (coordinated turns), the phone's gyroscope and accelerometer in
// the phone's own axes with a mounting rotation, and a delayed GPS. The truth
// is known, so the error of the estimate is known (README.md, "Standard flights").

#ifndef INERTIALWIND_TEST_SYNTHETICFLIGHT_H
#define INERTIALWIND_TEST_SYNTHETICFLIGHT_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

#include "../Constants.h"
#include "../Estimator.h"

namespace inertial_wind::test {

using M3 = std::array<std::array<double, 3>, 3>;
using V3 = std::array<double, 3>;

inline M3 Mul(const M3& a, const M3& b) {
  M3 o{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      for (int k = 0; k < 3; ++k) o[i][j] += a[i][k] * b[k][j];
  return o;
}
inline V3 Apply(const M3& a, const V3& v) {
  V3 o{};
  for (int i = 0; i < 3; ++i)
    for (int k = 0; k < 3; ++k) o[i] += a[i][k] * v[k];
  return o;
}
inline M3 Transposed(const M3& a) {
  M3 o{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) o[i][j] = a[j][i];
  return o;
}
inline M3 Rx(double a) {
  const double c = std::cos(a), s = std::sin(a);
  return {{{1, 0, 0}, {0, c, -s}, {0, s, c}}};
}
inline M3 Ry(double a) {
  const double c = std::cos(a), s = std::sin(a);
  return {{{c, 0, s}, {0, 1, 0}, {-s, 0, c}}};
}
inline M3 Rz(double a) {
  const double c = std::cos(a), s = std::sin(a);
  return {{{c, -s, 0}, {s, c, 0}, {0, 0, 1}}};
}

enum class Mount { kFlat, kUpright, kTilted };

inline M3 MountMatrix(Mount m) {
  const M3 flat = {{{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}};  // body (fwd, right, down) -> phone (right, fwd, up)
  switch (m) {
    case Mount::kUpright:
      return Mul(Rx(90 * kDegToRad), flat);
    case Mount::kTilted:
      return Mul(Mul(Rx(30 * kDegToRad), Rz(20 * kDegToRad)), flat);
    default:
      return flat;
  }
}

struct FlightConfig {
  double wind_e = 4.0, wind_n = 2.0;   // m/s
  int turns = 3;
  int direction = 1;                   // +1 right, -1 left
  double v_turn = 28.0, v_glide = 36.0;
  double bank_deg = 35.0;
  double glide1 = 60.0, glide2 = 60.0; // s
  double gyro_sd_deg = 0.3;            // deg/s per axis
  double gyro_bias_deg = 0.5;          // deg/s per axis, random sign
  double acc_sd = 0.05;                // m/s^2
  double noise_factor = 1.0;           // vibration: multiplies both noises
  double gps_sd = 0.3;                 // m/s per axis
  double latency = 0.0;                // s, GPS delay
  bool instrument = false;
  double airspeed_sd = 0.5;
  double airspeed_scale = 0.0;         // relative error of the instrument
  Mount mount = Mount::kFlat;
  std::int64_t clock_offset_ns = 0;    // sensor clock minus the program's clock
  std::int64_t clock_jump_ns = 0;      // a jump of that size in the middle of the flight
};

struct Point {
  double t;          // s
  double error;      // m/s, length of the wind error
  double sigma;      // m/s, reported uncertainty
  double turned_deg; // truth
  Estimator::State state;
  bool publish;
  int quality;
};

struct Result {
  std::vector<Point> points;
  double t_turn_start = 0.0;
  double t_end = 0.0;
  Estimator::Counters counters;
};

inline Result Fly(const FlightConfig& cfg, unsigned seed, Estimator& est, bool known_wind_in_use = false) {
  std::mt19937_64 rng(seed);
  std::normal_distribution<double> nd(0.0, 1.0);
  std::uniform_real_distribution<double> ud(0.0, 1.0);
  const double dt = 0.02;
  const double phi_turn = cfg.bank_deg * kDegToRad;
  const double psid_turn = kGravity * std::tan(phi_turn) / cfg.v_turn;
  const double t_turn = cfg.turns > 0 ? cfg.turns * 2.0 * kPi / psid_turn : 0.0;
  const double ramp = cfg.turns > 0 ? 3.0 : 0.0;
  const double total = cfg.glide1 + ramp + t_turn + ramp + cfg.glide2;
  const int n = static_cast<int>(total / dt);
  const M3 Rpb = MountMatrix(cfg.mount);
  const V3 bias = {cfg.gyro_bias_deg * kDegToRad * (ud(rng) < 0.5 ? -1.0 : 1.0) * (0.6 + 0.4 * ud(rng)),
                   cfg.gyro_bias_deg * kDegToRad * (ud(rng) < 0.5 ? -1.0 : 1.0) * (0.6 + 0.4 * ud(rng)),
                   cfg.gyro_bias_deg * kDegToRad * (ud(rng) < 0.5 ? -1.0 : 1.0) * (0.6 + 0.4 * ud(rng))};
  auto env = [&](double t) {
    if (cfg.turns <= 0) return 0.0;
    const double a = std::clamp((t - cfg.glide1) / ramp, 0.0, 1.0);
    const double b = std::clamp((t - (cfg.glide1 + ramp + t_turn)) / ramp, 0.0, 1.0);
    return a * (1.0 - b);
  };
  const double theta = -1.5 * kDegToRad;
  std::vector<double> psi(static_cast<std::size_t>(n) + 1);
  psi[0] = ud(rng) * 2.0 * kPi;
  std::vector<double> turned(static_cast<std::size_t>(n) + 1, 0.0);

  Result res;
  res.t_turn_start = cfg.glide1;
  res.t_end = total;
  est.SetActive(true);
  est.SetWindInUse(0, 0, known_wind_in_use);
  const int gps_every = static_cast<int>(std::lround(1.0 / dt));
  double prev_phi = 0.0;
  for (int i = 0; i < n; ++i) {
    const double t = i * dt;
    const double e = env(t);
    const double phi = cfg.direction * phi_turn * e;
    const double V = cfg.v_glide + (cfg.v_turn - cfg.v_glide) * e;
    const double psid = kGravity * std::tan(phi) / V;
    const double phid = (phi - prev_phi) / dt;
    prev_phi = phi;
    psi[static_cast<std::size_t>(i) + 1] = psi[static_cast<std::size_t>(i)] + psid * dt;
    turned[static_cast<std::size_t>(i) + 1] = turned[static_cast<std::size_t>(i)] + std::fabs(psid) * dt;
    const double p = i == 0 ? 0.0 : phid - psid * std::sin(theta);
    const double q = psid * std::cos(theta) * std::sin(phi);
    const double r = psid * std::cos(theta) * std::cos(phi);
    const V3 wb = {p, q, r};
    const double ps = psi[static_cast<std::size_t>(i)];
    const V3 fn = {V * psid * -std::sin(ps), V * psid * std::cos(ps), -kGravity};
    const M3 R = Mul(Mul(Rz(ps), Ry(theta)), Rx(phi));
    const V3 fb = Apply(Transposed(R), fn);
    V3 g = Apply(Rpb, wb);
    V3 a = Apply(Rpb, fb);
    const double gs = cfg.gyro_sd_deg * kDegToRad * cfg.noise_factor;
    const double as = cfg.acc_sd * cfg.noise_factor;
    for (int k = 0; k < 3; ++k) {
      g[static_cast<std::size_t>(k)] += bias[static_cast<std::size_t>(k)] + gs * nd(rng);
      a[static_cast<std::size_t>(k)] += as * nd(rng);
    }
    const std::int64_t arrival = static_cast<std::int64_t>(t * 1e9) + 1'000'000;
    std::int64_t offset = cfg.clock_offset_ns;
    if (cfg.clock_jump_ns != 0 && t > total * 0.5) offset += cfg.clock_jump_ns;
    const std::int64_t event = arrival + offset;
    est.PushAccel(event, arrival, a[0], a[1], a[2]);
    est.PushGyro(event + 1, arrival, g[0], g[1], g[2]);

    if (i % gps_every == 0 && i > 0) {
      const int j = std::max(0, i - static_cast<int>(std::lround(cfg.latency / dt)));
      const double ej = env(j * dt);
      const double Vj = cfg.v_glide + (cfg.v_turn - cfg.v_glide) * ej;
      const double vh = Vj * std::cos(theta);
      const double ge = vh * std::sin(psi[static_cast<std::size_t>(j)]) + cfg.wind_e + cfg.gps_sd * nd(rng);
      const double gn = vh * std::cos(psi[static_cast<std::size_t>(j)]) + cfg.wind_n + cfg.gps_sd * nd(rng);
      if (cfg.instrument) {
        est.OnAirspeed(arrival, V * (1.0 + cfg.airspeed_scale) + cfg.airspeed_sd * nd(rng));
      }
      const Estimator::Output out = est.OnGps(arrival + 2'000'000, ge, gn, true);
      if (out.state != Estimator::State::kUnavailable) {
        res.points.push_back({t, std::hypot(out.east - cfg.wind_e, out.north - cfg.wind_n), out.uncertainty,
                              turned[static_cast<std::size_t>(i)] / kDegToRad, out.state, out.publish, out.quality});
      }
    }
  }
  res.counters = est.GetCounters();
  return res;
}

// The point of the flight where the glider has turned `deg` degrees since the start of the first turn.
inline const Point* AtAngle(const Result& r, double deg) {
  const Point* best = nullptr;
  for (const Point& p : r.points) {
    if (p.t >= r.t_turn_start && p.turned_deg >= deg) {
      return &p;
    }
    best = &p;
  }
  return best;
}
inline const Point* AtEnd(const Result& r) { return r.points.empty() ? nullptr : &r.points.back(); }

inline double Percentile(std::vector<double> v, double q) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  const std::size_t i = std::min(v.size() - 1, static_cast<std::size_t>(std::ceil(q * static_cast<double>(v.size())) - 1.0));
  return v[i];
}

}  // namespace inertial_wind::test

#endif  // INERTIALWIND_TEST_SYNTHETICFLIGHT_H
