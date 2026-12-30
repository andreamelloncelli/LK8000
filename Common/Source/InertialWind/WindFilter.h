/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Extended Kalman filter for the wind of a turning glider.
// States: heading, yaw-rate bias, wind east and north, true airspeed,
// GPS latency, scale error of an instrument's airspeed. Inputs: the heading
// rate (from YawRate.h), the GPS ground velocity, and optionally an airspeed.
// It knows nothing of Android or LK8000.

#ifndef INERTIALWIND_WINDFILTER_H
#define INERTIALWIND_WINDFILTER_H

#include "Constants.h"
#include "Linalg.h"

namespace inertial_wind {

class WindFilter {
 public:
  static constexpr int kN = 7;
  enum State { kPsi = 0, kBias, kWindE, kWindN, kAirspeed, kLatency, kScale };

  struct Params {
    double gyro_sd = 0.0065;            // rad/s, heading-rate noise of one sample
    double sample_dt = 0.02;            // s, interval of those samples
    double bias_walk = 1.745e-4;        // rad/s per sqrt(s): 0.01 deg/s
    double wind_walk = 0.03;            // m/s per sqrt(s)
    double airspeed_walk = 1.0;         // m/s per sqrt(s), phone alone
    double airspeed_walk_instr = 0.5;   // m/s per sqrt(s), airspeed measured
    double latency_walk = 0.02;         // s per sqrt(s)
    double scale_walk = 0.0005;         // per sqrt(s)
    double gps_sd = 0.3;                // m/s per axis
    double gate_nis = 40.0;             // innovation gate (chi-square, 2 degrees of freedom)
    double max_wind = 30.0;             // m/s, as the wind store
    double max_latency = 1.5;           // s
  };

  enum class GpsResult { kAccepted, kRejected, kNotReady };

  WindFilter() noexcept = default;
  explicit WindFilter(const Params& params) noexcept : params_(params) {}

  // Start from the first GPS ground velocity: heading from the track, airspeed
  // from the ground speed, wind unknown.
  void Reset(double east, double north) noexcept;
  bool Initialised() const noexcept { return initialised_; }

  // Propagate the heading with the yaw rate (rad/s, clockwise) over dt seconds.
  void Predict(double yaw_rate, double dt) noexcept;

  // One new GPS ground velocity (m/s). yaw_rate is the latest one, used to
  // move the heading back by the GPS latency.
  GpsResult UpdateGps(double east, double north, double yaw_rate) noexcept;

  // A true airspeed from an instrument (m/s) with its noise.
  void UpdateAirspeed(double tas, double sd) noexcept;

  // An instrument that supplies the airspeed is present, or no longer.
  void SetInstrument(bool present) noexcept;

  // After a gap in the heading data: raise the heading uncertainty.
  void InflateHeading(double sigma_rad) noexcept;

  // False if a state or the covariance is not finite or out of its bounds.
  bool Sane() const noexcept;

  double Heading() const noexcept { return x_.a[kPsi]; }
  double WindEast() const noexcept { return x_.a[kWindE]; }
  double WindNorth() const noexcept { return x_.a[kWindN]; }
  double Airspeed() const noexcept { return x_.a[kAirspeed]; }
  double Latency() const noexcept { return x_.a[kLatency]; }
  double Scale() const noexcept { return x_.a[kScale]; }
  // One standard deviation of the wind vector: sqrt(var east + var north).
  double WindSigma() const noexcept;

 private:
  void Clamp() noexcept;
  void CapCovariance() noexcept;

  Params params_{};
  Mat<kN, 1> x_{};
  Mat<kN, kN> P_{};
  bool initialised_ = false;
  bool instrument_ = false;
};

}  // namespace inertial_wind

#endif  // INERTIALWIND_WINDFILTER_H
