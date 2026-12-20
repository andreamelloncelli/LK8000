/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights

   Turn radius, assuming a balanced turn.
   All functions return a radius in metres, or -1 when the aircraft is not turning.
*/

#ifndef TURNRADIUS_H
#define TURNRADIUS_H

#include <cmath>
#include <deque>

namespace TurnRadius {

  constexpr double GRAVITY = 9.80665;          // m/s^2
  constexpr double DEG2RAD = 3.14159265358979323846 / 180.0;
  constexpr double MIN_BANK_DEG = 3.0;         // below this we are flying straight
  constexpr double MAX_BANK_DEG = 89.0;
  constexpr double MIN_RATE_DEG_S = 2.0;       // below this we are flying straight
  constexpr double AVERAGE_PERIOD_S = 20.0;
  constexpr double AVERAGE_MIN_DATA_S = 10.0;  // minimum time span before giving an average

  // R = TAS^2 / (g * tan(bank)), with bank from a gyroscope
  inline double FromBank(double tas, double bank_deg) {
    const double bank = std::fabs(bank_deg);
    if (tas <= 1 || bank < MIN_BANK_DEG || bank >= MAX_BANK_DEG) {
      return -1;
    }
    return (tas * tas) / (GRAVITY * std::tan(bank * DEG2RAD));
  }

  // R = TAS / turn rate, with turn rate from the heading change
  inline double FromRate(double tas, double rate_deg_s) {
    const double rate = std::fabs(rate_deg_s);
    if (tas <= 1 || rate < MIN_RATE_DEG_S) {
      return -1;
    }
    return tas / (rate * DEG2RAD);
  }

  // Average radius over the last AVERAGE_PERIOD_S seconds:
  // distance flown through the air divided by the heading change in the same time.
  class Average {
  public:
    void Reset() { samples.clear(); }

    void Add(double time, double tas, double rate_deg_s) {
      if (!samples.empty() && time < samples.back().time) {
        samples.clear(); // time went back (replay restarted)
      }
      samples.push_back({time, tas, std::fabs(rate_deg_s) * DEG2RAD});
      while (samples.front().time < time - AVERAGE_PERIOD_S) {
        samples.pop_front();
      }
    }

    double Value() const {
      if (samples.size() < 2 || (samples.back().time - samples.front().time) < AVERAGE_MIN_DATA_S) {
        return -1; // not enough data yet
      }
      double sumTas = 0, sumRate = 0;
      for (const auto& s : samples) {
        sumTas += s.tas;
        sumRate += s.rate;
      }
      const double meanRate = sumRate / samples.size();
      if (meanRate < MIN_RATE_DEG_S * DEG2RAD) {
        return -1;
      }
      return (sumTas / samples.size()) / meanRate;
    }

  private:
    struct Sample { double time; double tas; double rate; };
    std::deque<Sample> samples;
  };

} // namespace TurnRadius

#endif
