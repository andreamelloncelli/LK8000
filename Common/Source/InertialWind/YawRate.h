/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Heading rate of a glider from a phone fixed in any orientation.
// In a coordinated, level turn the angular velocity is vertical, and the
// vertical part of the specific force is always -g, so
//   heading rate (clockwise, rad/s) = -(gyroscope . accelerometer) / g
// whatever the bank and the mounting. Projecting on the accelerometer
// direction only would give the rate times the cosine of the bank.

#ifndef INERTIALWIND_YAWRATE_H
#define INERTIALWIND_YAWRATE_H

#include <cmath>

#include "Constants.h"

namespace inertial_wind {

struct Vec3 {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

inline double Dot(const Vec3& a, const Vec3& b) noexcept {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline double Length(const Vec3& a) noexcept { return std::sqrt(Dot(a, a)); }

// gyro in rad/s, accel in m/s^2 (specific force, what the phone reads).
// Returns false when the accelerometer is not near one g in a level turn
// (a bank above about 60 degrees, or a strong manoeuvre) or a value is not finite.
inline bool YawRate(const Vec3& gyro, const Vec3& accel, double& rate_cw) noexcept {
  const double g = Length(accel);
  if (!std::isfinite(g) || !std::isfinite(Length(gyro))) {
    return false;
  }
  if (g < 0.7 * kGravity || g > 2.5 * kGravity) {
    return false;
  }
  rate_cw = -Dot(gyro, accel) / kGravity;
  return std::isfinite(rate_cw);
}

}  // namespace inertial_wind

#endif  // INERTIALWIND_YAWRATE_H
