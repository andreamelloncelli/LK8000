/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights

   $Id: LKSnailTrail.cpp $
*/

#include "externs.h"

#include "LKObjects.h"
#include "ScreenGeometry.h"
#include <functional>
#include "Asset.hpp"
#include "SnailTrailColor.h"
using std::placeholders::_1;

static short ApplySnailResize(short defaultsize,short change) {

  if (change!=MAXSNAILRESIZE) {
      int psign=1; short i;
      if (change>MAXSNAILRESIZE) {
          psign=1;
          i=change-MAXSNAILRESIZE; // 6>>1 , 10>>5
      } else {
          psign=-1;
          i=MAXSNAILRESIZE-change; // 0>>5 , 4>>1
      }
      unsigned int u=  (double)(defaultsize*i) / 8.0; 
      short newsize=defaultsize + (u*psign);
      if (newsize<1) newsize=1;
      
      return newsize;
  }

  return defaultsize;
}

void SnailTrail_Create(void) {
  TestLog(_T("... SnailTrail_Create"));

  //
  // THE SNAIL TRAIL 
  //
  // Default sizes on 320x240 practically equivalent to 9,4,3 on V5 480x272 (5" lcd)
  // That's because the trail was tuned to be visible on a 3.5" screen at 320x240 (114dpi)
  // and 480x272 on a 5" is almost the same (110dpi)
  //
  #define SNAIL_SIZE0  8.00  // 8
  #define SNAIL_SIZE5  3.60  // 4
  #define SNAIL_SIZE7  2.65  // 3
  #define SNAIL_SIZEN  6.00  // fixed color snail for low zoom map

  extern float ScreenPixelRatio;

  // the three original line widths, plus the low zoom fixed trail
  const unsigned int thickSize = ApplySnailResize(iround(SNAIL_SIZE0 * ScreenPixelRatio), SnailScale);
  const unsigned int mediumSize = ApplySnailResize(iround(SNAIL_SIZE5 * ScreenPixelRatio), SnailScale);
  const unsigned int thinSize = ApplySnailResize(iround(SNAIL_SIZE7 * ScreenPixelRatio), SnailScale);
  const unsigned int fixedSize = ApplySnailResize(iround(SNAIL_SIZEN * ScreenPixelRatio), SnailScale);
  #ifdef TESTBENCH
  StartupStore(_T(". SNAIL sizes thick=%u medium=%u thin=%u fixed=%u\n"), thickSize, mediumSize, thinSize, fixedSize);
  #endif

  // line width by original class, unchanged: thin near zero, medium up to 1 m/s, thick above
  auto SnailSize = [&](int legacy) {
    const int d = std::abs(legacy - 7);
    return (d == 0) ? thinSize : (d <= 2) ? mediumSize : thickSize;
  };

  if (!IsDithered()||IsEinkColored()) {

    // COLORED SNAIL TRAIL
    //
    // Each original colour sits at the centre of its band, and the colour fades
    // linearly from one centre to the next: no more steps at the band limits.
    struct ColorStop { double vario; LKColor color; };
    static constexpr ColorStop stops[] = {
      { -5.0,  RGB_BLACK },   // band above 4 m/s sink
      { -3.0,  RGB_INDIGO },  // band 2..4
      { -1.5,  RGB_BLUE },    // band 1..2
      { -0.55, RGB_LAKE },    // band 0.1..1
      {  0.0,  RGB_GREY },    // neutral
      {  0.55, RGB_GREEN },   // band 0.1..1
      {  1.5,  RGB_ORANGE },  // band 1..2
      {  3.0,  RGB_RED },     // band 2..4
      {  5.0,  RGB_DARKRED }  // band above 4 m/s
    };

    auto Interpolate = [](double v) {
      if (v <= stops[0].vario) {
        return stops[0].color;
      }
      for (size_t i = 1; i < std::size(stops); ++i) {
        if (v <= stops[i].vario) {
          const auto& lo = stops[i - 1];
          const auto& hi = stops[i];
          const double t = (v - lo.vario) / (hi.vario - lo.vario);
          return hi.color.MixColors(lo.color, t); // t * hi + (1 - t) * lo
        }
      }
      return stops[std::size(stops) - 1].color;
    };

    for (int i = 0; i < NUMSNAILCOLORS; i++) {
      const double v = SnailVarioFromIndex(i);
      // neutral band keeps the plain grey
      const LKColor color = (std::fabs(v) < 0.1) ? RGB_GREY : Interpolate(v);
      MapWindow::hSnailPens[i].Create(PEN_SOLID, SnailSize(SnailLegacyClass(v)), color);
    }
    MapWindow::hSnailPens[SNAIL_FIXED_PEN].Create(PEN_SOLID, fixedSize, RGB_PETROL); // low zoom fixed color

  } else {

    // DITHERED SNAIL TRAIL: original discrete classes
    //
    static constexpr LKColor legacyColours[15] = {
      RGB_GREY, RGB_GREY, RGB_GREY, RGB_GREY, RGB_GREY, RGB_GREY, RGB_GREY,
      RGB_WHITE,
      RGB_BLACK, RGB_RED, RGB_RED, RGB_RED, RGB_BLACK, RGB_BLACK, RGB_BLACK
    };

    for (int i = 0; i < NUMSNAILCOLORS; i++) {
      const int legacy = SnailLegacyClass(SnailVarioFromIndex(i));
      const Pen::Style style = (legacy < 7) ? PEN_DASH : PEN_SOLID;
      MapWindow::hSnailPens[i].Create(style, SnailSize(legacy), legacyColours[legacy]);
    }
    MapWindow::hSnailPens[SNAIL_FIXED_PEN].Create(PEN_SOLID, fixedSize, RGB_BLACK);

  }  // DITHERED

}



void SnailTrail_Delete(void) {
  TestLog(_T("... SnailTrail_Delete"));

  std::for_each(std::begin(MapWindow::hSnailPens), std::end(MapWindow::hSnailPens), std::bind(&LKPen::Release, _1) );

}

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

TEST_CASE("Snail trail colour scale") {

  SUBCASE("index and vario round trip") {
    CHECK(SnailIndexFromVario(0) == SNAIL_ZERO_INDEX);
    CHECK(SnailVarioFromIndex(SNAIL_ZERO_INDEX) == 0);
    CHECK(SnailIndexFromVario(1.5) == SNAIL_ZERO_INDEX + 30);
    CHECK(SnailVarioFromIndex(SnailIndexFromVario(-2.0)) == doctest::Approx(-2.0));
    // saturated beyond +/- 5 m/s, always a valid pen
    CHECK(SnailIndexFromVario(12) == NUMSNAILCOLORS - 1);
    CHECK(SnailIndexFromVario(-12) == 0);
  }

  SUBCASE("1.9 and 2.1 m/s are close but no longer equal") {
    const int i19 = SnailIndexFromVario(1.9);
    const int i21 = SnailIndexFromVario(2.1);
    CHECK(i19 != i21);
    CHECK(i21 - i19 == 4); // 0.2 m/s apart, 0.05 m/s per step
  }

  SUBCASE("original classes are unchanged") {
    // used for line width and dithered screens: same thresholds as before
    CHECK(SnailLegacyClass(0.05) == 7);  // neutral
    CHECK(SnailLegacyClass(0.3) == 8);   // 0.1 .. 0.5
    CHECK(SnailLegacyClass(1.0) == 9);   // 0.5 .. 1.0
    CHECK(SnailLegacyClass(1.9) == 11);  // 1.5 .. 2.0
    CHECK(SnailLegacyClass(2.1) == 12);  // 2.0 .. 3.0
    CHECK(SnailLegacyClass(4.5) == 14);  // above 4
    CHECK(SnailLegacyClass(-0.3) == 6);
    CHECK(SnailLegacyClass(-4.5) == 0);
  }

  SUBCASE("thin neutral line keeps its |v| < 0.1 band") {
    CHECK(SnailLegacyClass(SnailVarioFromIndex(SnailIndexFromVario(0.09))) == 7);
    CHECK(SnailLegacyClass(SnailVarioFromIndex(SnailIndexFromVario(-0.09))) == 7);
    CHECK(SnailLegacyClass(SnailVarioFromIndex(SnailIndexFromVario(0.11))) == 8);
  }
}
#endif
