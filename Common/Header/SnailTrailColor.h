/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights

   Snail trail colour scale.

   The trail colour follows the vario as a continuous value instead of a few
   discrete bands. Each point stores an index into a fine table of pens:
   one step every SNAIL_VARIO_STEP m/s, from -SNAIL_VARIO_MAX to +SNAIL_VARIO_MAX.
   The original band colours are kept at the centre of their bands, and the
   colour fades linearly from one centre to the next.
   Line width keeps the original three levels.
*/

#ifndef SNAILTRAILCOLOR_H
#define SNAILTRAILCOLOR_H

#include <cmath>
#include <algorithm>

constexpr double SNAIL_VARIO_STEP = 0.05; // m/s per palette step
constexpr double SNAIL_VARIO_MAX = 5.0;   // m/s, beyond this the colour is saturated
constexpr int SNAIL_ZERO_INDEX = 100;     // SNAIL_VARIO_MAX / SNAIL_VARIO_STEP

static_assert(NUMSNAILCOLORS == 2 * SNAIL_ZERO_INDEX + 1, "NUMSNAILCOLORS mismatch");

// pen used for the low zoom trail, with a fixed colour
constexpr int SNAIL_FIXED_PEN = NUMSNAILCOLORS;

// palette index for a vario value in m/s
inline unsigned short SnailIndexFromVario(double vario) {
  const double clipped = std::clamp(vario, -SNAIL_VARIO_MAX, SNAIL_VARIO_MAX);
  // truncate toward zero, so that the thin "neutral" line keeps its original |v| < 0.1 band
  // the tiny offset avoids floating point errors such as 1.9 / 0.05 = 37.999...
  const int steps = static_cast<int>(clipped / SNAIL_VARIO_STEP + std::copysign(1e-6, clipped));
  return static_cast<unsigned short>(SNAIL_ZERO_INDEX + steps);
}

// vario value in m/s represented by a palette index
inline double SnailVarioFromIndex(int index) {
  return (index - SNAIL_ZERO_INDEX) * SNAIL_VARIO_STEP;
}

/*
 * Original discrete classes, 0..14 with 7 neutral:
 * |v| < 0.1, 0.5, 1.0, 1.5, 2.0, 3.0, 4.0, above.
 * Still used for line width and for dithered (e-ink) displays.
 */
inline int SnailLegacyClass(double vario) {
  const double v = std::fabs(vario);
  int c;
  if (v < 0.1) c = 0;
  else if (v <= 0.5) c = 1;
  else if (v <= 1.0) c = 2;
  else if (v <= 1.5) c = 3;
  else if (v <= 2.0) c = 4;
  else if (v <= 3.0) c = 5;
  else if (v <= 4.0) c = 6;
  else c = 7;
  return (vario < 0) ? 7 - c : 7 + c;
}

// representative vario for an original class, used by CAR mode
inline double SnailVarioFromLegacyClass(int usecol) {
  static constexpr double centre[] = { 0.0, 0.3, 0.75, 1.25, 1.75, 2.5, 3.5, 5.0 };
  return centre[std::clamp(usecol, 0, 7)];
}

#endif
