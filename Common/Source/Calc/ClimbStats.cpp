/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights

   $Id$
*/

#include "externs.h"
#include "ClimbAverageCalculator.h"
#include <deque>

void Average30s(NMEA_INFO *Basic, DERIVED_INFO *Calculated)
{
  static ClimbAverageCalculator<30,5> climbAverageCalculator;
  
	Calculated->Average30s = climbAverageCalculator.GetAverage(Basic->Time, Calculated->NavAltitude);	
}

// Average turn radius over the last 20 seconds:
// distance flown through the air divided by the heading change in the same time.
void TurnRadius20s(NMEA_INFO *Basic, DERIVED_INFO *Calculated)
{
  struct Sample { double time; double tas; double rate; };
  static std::deque<Sample> samples;
  static double lastTime = 0;

  if (!Calculated->Flying || Basic->Time < lastTime) {
    samples.clear();
  }
  lastTime = Basic->Time;

  if (Calculated->Flying) {
    const double tas = Basic->TrueAirSpeed.available()
        ? Basic->TrueAirSpeed.value()
        : Calculated->TrueAirspeedEstimated;
    samples.push_back({Basic->Time, tas, std::abs(Calculated->TurnRateWind) * DEG_TO_RAD});
  }
  while (!samples.empty() && samples.front().time < Basic->Time - 20) {
    samples.pop_front();
  }

  Calculated->TurnRadius20s = -1;
  if (samples.size() < 2 || (samples.back().time - samples.front().time) < 10) {
    return; // not enough data yet
  }
  double sumTas = 0, sumRate = 0;
  for (const auto& s : samples) {
    sumTas += s.tas;
    sumRate += s.rate;
  }
  const double meanRate = sumRate / samples.size();
  if (meanRate >= 2 * DEG_TO_RAD) { // below 2 deg/s we are not turning
    Calculated->TurnRadius20s = (sumTas / samples.size()) / meanRate;
  }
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
