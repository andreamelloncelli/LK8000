/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights

   $Id$
*/

#include "externs.h"
#include "ClimbAverageCalculator.h"
#include "TurnRadius.h"

void Average30s(NMEA_INFO *Basic, DERIVED_INFO *Calculated)
{
  static ClimbAverageCalculator<30,5> climbAverageCalculator;
  
	Calculated->Average30s = climbAverageCalculator.GetAverage(Basic->Time, Calculated->NavAltitude);	
}

// Average turn radius over the last 20 seconds, see TurnRadius.h
void TurnRadius20s(NMEA_INFO *Basic, DERIVED_INFO *Calculated)
{
  static TurnRadius::Average average;

  if (!Calculated->Flying) {
    average.Reset();
  } else {
    const double tas = Basic->TrueAirSpeed.available()
        ? Basic->TrueAirSpeed.value()
        : Calculated->TrueAirspeedEstimated;
    average.Add(Basic->Time, tas, Calculated->TurnRateWind);
  }
  Calculated->TurnRadius20s = average.Value();
}

void AverageThermal(NMEA_INFO *Basic, DERIVED_INFO *Calculated)
{
  if (Calculated->ClimbStartTime>=0) {
    if(Basic->Time > Calculated->ClimbStartTime)
      {
        double Gain = 
          Calculated->NavAltitude+Calculated->EnergyHeight 
            - Calculated->ClimbStartAlt;

        BUGSTOP_LKASSERT((Basic->Time - Calculated->ClimbStartTime)!=0);

        if ((Basic->Time - Calculated->ClimbStartTime)!=0)
        Calculated->AverageThermal  = 
          Gain / (Basic->Time - Calculated->ClimbStartTime);
      }
  }
}

void MaxHeightGain(NMEA_INFO *Basic, DERIVED_INFO *Calculated)
{
  if (!Calculated->Flying) return;
  if (!Calculated->FreeFlying && (ISGLIDER||ISPARAGLIDER)) return;

  if (Calculated->MinAltitude>0) {
    double height_gain = Calculated->NavAltitude - Calculated->MinAltitude;
    Calculated->MaxHeightGain = max(height_gain, Calculated->MaxHeightGain);
  } else {
    Calculated->MinAltitude = Calculated->NavAltitude;
  }
  Calculated->MinAltitude = min(Calculated->NavAltitude, Calculated->MinAltitude);
  Calculated->MaxAltitude = max(Calculated->NavAltitude, Calculated->MaxAltitude);
}


void ThermalGain(NMEA_INFO *Basic, DERIVED_INFO *Calculated)
{
  if (Calculated->ClimbStartTime>=0) {
    if(Basic->Time >= Calculated->ClimbStartTime)
      {
        Calculated->ThermalGain = 
          Calculated->NavAltitude + Calculated->EnergyHeight 
          - Calculated->ClimbStartAlt;
      }
  }
}

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

TEST_CASE("TurnRadius") {

  SUBCASE("from turn rate") {
    // 25 m/s at 20 deg/s: 25 / 0.349 = 71.6 m
    CHECK(TurnRadius::FromRate(25, 20) == doctest::Approx(71.62).epsilon(0.001));
    CHECK(TurnRadius::FromRate(25, -20) == doctest::Approx(71.62).epsilon(0.001)); // left or right turn
    CHECK(TurnRadius::FromRate(25, 1.9) == -1); // straight flight
    CHECK(TurnRadius::FromRate(0.5, 20) == -1); // not moving
  }

  SUBCASE("from bank angle") {
    // 25 m/s at 45 deg: 625 / 9.80665 = 63.7 m
    CHECK(TurnRadius::FromBank(25, 45) == doctest::Approx(63.73).epsilon(0.001));
    CHECK(TurnRadius::FromBank(25, -45) == doctest::Approx(63.73).epsilon(0.001));
    CHECK(TurnRadius::FromBank(25, 2) == -1);  // wings level
    CHECK(TurnRadius::FromBank(25, 89) == -1); // impossible
  }

  SUBCASE("bank and rate agree in a balanced turn") {
    // in a balanced turn tan(bank) = TAS * rate / g, the same relation used for the estimated bank
    const double tas = 30, rate_deg = 15;
    const double bank_deg = std::atan(tas * rate_deg * TurnRadius::DEG2RAD / TurnRadius::GRAVITY) / TurnRadius::DEG2RAD;
    CHECK(TurnRadius::FromBank(tas, bank_deg) == doctest::Approx(TurnRadius::FromRate(tas, rate_deg)));
  }

  SUBCASE("20 seconds average") {
    TurnRadius::Average avg;
    avg.Add(0, 25, 20);
    CHECK(avg.Value() == -1); // not enough data
    for (int t = 1; t <= 30; ++t) {
      avg.Add(t, 25, 20);
    }
    CHECK(avg.Value() == doctest::Approx(71.62).epsilon(0.001));

    // only the last 20 seconds count: after 20 s of straight flight the average is gone
    for (int t = 31; t <= 52; ++t) {
      avg.Add(t, 25, 0);
    }
    CHECK(avg.Value() == -1);

    // varying turn rate: radius = mean TAS / mean rate
    avg.Reset();
    for (int t = 1; t <= 20; ++t) {
      avg.Add(t, 25, (t % 2) ? 10 : 30); // mean 20 deg/s, like a wind-distorted circle
    }
    CHECK(avg.Value() == doctest::Approx(25 / (20 * TurnRadius::DEG2RAD)).epsilon(0.01));
  }
}
#endif
