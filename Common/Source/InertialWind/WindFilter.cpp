/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

#include "WindFilter.h"

#include <algorithm>

namespace inertial_wind {

namespace {

// Hard bounds of the states and caps of the variances (SECURITY.md, 18).
constexpr double kMinAirspeed = 5.0;
constexpr double kMaxAirspeed = 100.0;
constexpr double kMaxBias = 10.0 * kDegToRad;
constexpr double kMaxScale = 0.15;
constexpr double kMaxWindState = 60.0;

constexpr std::array<double, WindFilter::kN> kVarCap = {
    kPi * kPi, 0.2 * 0.2, 50.0 * 50.0, 50.0 * 50.0, 50.0 * 50.0, 1.0, 0.3 * 0.3};

}  // namespace

void WindFilter::Reset(double east, double north) noexcept {
  x_ = Mat<kN, 1>{};
  P_ = Mat<kN, kN>{};
  if (!std::isfinite(east) || !std::isfinite(north)) {
    initialised_ = false;
    return;
  }
  x_.a[kPsi] = std::atan2(east, north);
  x_.a[kAirspeed] = std::clamp(std::hypot(east, north), kMinAirspeed, kMaxAirspeed);
  x_.a[kLatency] = 0.3;
  const double deg = kDegToRad;
  P_(kPsi, kPsi) = (20 * deg) * (20 * deg);
  P_(kBias, kBias) = (1 * deg) * (1 * deg);
  P_(kWindE, kWindE) = 10.0 * 10.0;
  P_(kWindN, kWindN) = 10.0 * 10.0;
  P_(kAirspeed, kAirspeed) = 8.0 * 8.0;
  P_(kLatency, kLatency) = 0.5 * 0.5;
  P_(kScale, kScale) = instrument_ ? 0.05 * 0.05 : 1e-12;
  initialised_ = true;
}

void WindFilter::Predict(double yaw_rate, double dt) noexcept {
  if (!initialised_ || !std::isfinite(yaw_rate) || !std::isfinite(dt) || dt <= 0.0 || dt > 5.0) {
    return;
  }
  x_.a[kPsi] += (yaw_rate - x_.a[kBias]) * dt;
  Mat<kN, kN> F = Identity<kN>();
  F(kPsi, kBias) = -dt;
  Mat<kN, kN> Q;
  Q(kPsi, kPsi) = params_.gyro_sd * params_.gyro_sd * params_.sample_dt * dt;
  Q(kBias, kBias) = params_.bias_walk * params_.bias_walk * dt;
  Q(kWindE, kWindE) = params_.wind_walk * params_.wind_walk * dt;
  Q(kWindN, kWindN) = params_.wind_walk * params_.wind_walk * dt;
  const double aw = instrument_ ? params_.airspeed_walk_instr : params_.airspeed_walk;
  Q(kAirspeed, kAirspeed) = aw * aw * dt;
  Q(kLatency, kLatency) = params_.latency_walk * params_.latency_walk * dt;
  Q(kScale, kScale) = params_.scale_walk * params_.scale_walk * dt;
  P_ = F * P_ * Transpose(F) + Q;
  CapCovariance();
}

WindFilter::GpsResult WindFilter::UpdateGps(double east, double north, double yaw_rate) noexcept {
  if (!initialised_) {
    return GpsResult::kNotReady;
  }
  if (!std::isfinite(east) || !std::isfinite(north) || !std::isfinite(yaw_rate)) {
    return GpsResult::kRejected;
  }
  const double rate = yaw_rate - x_.a[kBias];
  const double V = x_.a[kAirspeed];
  const double ps = x_.a[kPsi] - x_.a[kLatency] * rate;
  const double s = std::sin(ps);
  const double c = std::cos(ps);

  Mat<2, 1> nu;
  nu(0, 0) = east - (V * s + x_.a[kWindE]);
  nu(1, 0) = north - (V * c + x_.a[kWindN]);

  Mat<2, kN> H;
  H(0, kPsi) = V * c;
  H(1, kPsi) = -V * s;
  H(0, kWindE) = 1.0;
  H(1, kWindN) = 1.0;
  H(0, kAirspeed) = s;
  H(1, kAirspeed) = c;
  H(0, kLatency) = -V * c * rate;
  H(1, kLatency) = V * s * rate;

  const double r = params_.gps_sd * params_.gps_sd;
  const Mat<kN, 2> Ht = Transpose(H);
  Mat<2, 2> S = H * P_ * Ht;
  S(0, 0) += r;
  S(1, 1) += r;
  const double det = S(0, 0) * S(1, 1) - S(0, 1) * S(1, 0);
  if (!std::isfinite(det) || det <= 1e-12) {
    return GpsResult::kRejected;
  }
  Mat<2, 2> Si;
  Si(0, 0) = S(1, 1) / det;
  Si(1, 1) = S(0, 0) / det;
  Si(0, 1) = -S(0, 1) / det;
  Si(1, 0) = -S(1, 0) / det;

  const double nis = nu(0, 0) * (Si(0, 0) * nu(0, 0) + Si(0, 1) * nu(1, 0)) +
                     nu(1, 0) * (Si(1, 0) * nu(0, 0) + Si(1, 1) * nu(1, 0));
  if (!std::isfinite(nis) || nis > params_.gate_nis) {
    return GpsResult::kRejected;
  }

  const Mat<kN, 2> K = P_ * Ht * Si;
  x_ = x_ + K * nu;
  const Mat<kN, kN> IKH = Identity<kN>() - K * H;
  Mat<2, 2> R;
  R(0, 0) = r;
  R(1, 1) = r;
  P_ = IKH * P_ * Transpose(IKH) + K * R * Transpose(K);
  Clamp();
  CapCovariance();
  return GpsResult::kAccepted;
}

void WindFilter::UpdateAirspeed(double tas, double sd) noexcept {
  if (!initialised_ || !std::isfinite(tas) || !std::isfinite(sd) || sd <= 0.0 || tas < kMinAirspeed ||
      tas > kMaxAirspeed) {
    return;
  }
  const double V = x_.a[kAirspeed];
  const double sc = x_.a[kScale];
  Mat<1, kN> H;
  H(0, kAirspeed) = 1.0 + sc;
  H(0, kScale) = V;
  const double nu = tas - V * (1.0 + sc);
  const Mat<kN, 1> Ht = Transpose(H);
  const double S = (H * P_ * Ht)(0, 0) + sd * sd;
  if (!std::isfinite(S) || S <= 1e-12 || nu * nu / S > 25.0) {
    return;
  }
  Mat<kN, 1> K = P_ * Ht;
  for (double& k : K.a) {
    k /= S;
  }
  for (int i = 0; i < kN; ++i) {
    x_.a[i] += K.a[i] * nu;
  }
  const Mat<kN, kN> IKH = Identity<kN>() - K * H;
  Mat<kN, kN> KK = K * Transpose(K);
  for (double& v : KK.a) {
    v *= sd * sd;
  }
  P_ = IKH * P_ * Transpose(IKH) + KK;
  Clamp();
  CapCovariance();
}

void WindFilter::SetInstrument(bool present) noexcept {
  if (present == instrument_) {
    return;
  }
  instrument_ = present;
  if (!initialised_) {
    return;
  }
  if (present) {
    x_.a[kScale] = 0.0;
    P_(kScale, kScale) = 0.05 * 0.05;
  } else {
    x_.a[kScale] = 0.0;
    P_(kScale, kScale) = 1e-12;
  }
}

void WindFilter::InflateHeading(double sigma_rad) noexcept {
  if (initialised_ && std::isfinite(sigma_rad) && sigma_rad > 0.0) {
    P_(kPsi, kPsi) += sigma_rad * sigma_rad;
    CapCovariance();
  }
}

double WindFilter::WindSigma() const noexcept {
  const double v = P_(kWindE, kWindE) + P_(kWindN, kWindN);
  return v > 0.0 && std::isfinite(v) ? std::sqrt(v) : 0.0;
}

bool WindFilter::Sane() const noexcept {
  if (!initialised_) {
    return true;
  }
  if (!AllFinite(x_) || !AllFinite(P_)) {
    return false;
  }
  for (int i = 0; i < kN; ++i) {
    if (P_(i, i) <= 0.0 || P_(i, i) > kVarCap[i] * 1.0001) {
      return false;
    }
  }
  return std::hypot(x_.a[kWindE], x_.a[kWindN]) < kMaxWindState && x_.a[kAirspeed] >= kMinAirspeed - 1e-9 &&
         x_.a[kAirspeed] <= kMaxAirspeed + 1e-9;
}

void WindFilter::Clamp() noexcept {
  x_.a[kAirspeed] = std::clamp(x_.a[kAirspeed], kMinAirspeed, kMaxAirspeed);
  x_.a[kLatency] = std::clamp(x_.a[kLatency], 0.0, params_.max_latency);
  x_.a[kScale] = std::clamp(x_.a[kScale], -kMaxScale, kMaxScale);
  x_.a[kBias] = std::clamp(x_.a[kBias], -kMaxBias, kMaxBias);
}

void WindFilter::CapCovariance() noexcept {
  for (int i = 0; i < kN; ++i) {
    if (P_(i, i) > kVarCap[i]) {
      P_(i, i) = kVarCap[i];
    }
    if (P_(i, i) < 1e-12) {
      P_(i, i) = 1e-12;
    }
  }
  // Keep it symmetric.
  for (int i = 0; i < kN; ++i) {
    for (int j = i + 1; j < kN; ++j) {
      const double m = 0.5 * (P_(i, j) + P_(j, i));
      P_(i, j) = m;
      P_(j, i) = m;
    }
  }
}

}  // namespace inertial_wind
