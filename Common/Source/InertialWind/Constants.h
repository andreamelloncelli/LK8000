/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Constants shared by the wind module.

#ifndef INERTIALWIND_CONSTANTS_H
#define INERTIALWIND_CONSTANTS_H

namespace inertial_wind {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kGravity = 9.80665;
inline constexpr double kDegToRad = kPi / 180.0;

}  // namespace inertial_wind

#endif  // INERTIALWIND_CONSTANTS_H
