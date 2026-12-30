/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Tests of the wind module, one or more per acceptance criterion of
// README.md and SECURITY.md in the folder above. Synthetic flights only.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <thread>

#include "SyntheticFlight.h"

using namespace inertial_wind;
using namespace inertial_wind::test;

namespace {

constexpr int kSeeds = 24;  // the long run (50 seeds) is the same code with a larger number

struct Stats {
  std::vector<double> e90, e180, e360, e3t, eglide;
  std::vector<double> s360, s3t;
  int cover90 = 0, cover180 = 0, cover360 = 0, cover3t = 0, n = 0;
};

Stats Run(FlightConfig cfg, int seeds = kSeeds) {
  Stats st;
  for (int s = 0; s < seeds; ++s) {
    cfg.direction = (s % 2 == 0) ? 1 : -1;
    auto est = std::make_unique<Estimator>();
    const Result r = Fly(cfg, 100 + static_cast<unsigned>(s), *est);
    const Point* p90 = AtAngle(r, 90);
    const Point* p180 = AtAngle(r, 180);
    const Point* p360 = AtAngle(r, 360);
    const Point* p3 = AtAngle(r, 360.0 * cfg.turns);
    const Point* pe = AtEnd(r);
    if (!p90 || !p180 || !p360 || !p3 || !pe) continue;
    st.e90.push_back(p90->error);
    st.e180.push_back(p180->error);
    st.e360.push_back(p360->error);
    st.e3t.push_back(p3->error);
    st.eglide.push_back(pe->error);
    st.s360.push_back(p360->sigma);
    st.s3t.push_back(p3->sigma);
    st.cover90 += p90->error <= 2.0 * p90->sigma;
    st.cover180 += p180->error <= 2.0 * p180->sigma;
    st.cover360 += p360->error <= 2.0 * p360->sigma;
    st.cover3t += p3->error <= 2.0 * p3->sigma;
    ++st.n;
  }
  return st;
}

double P90(const std::vector<double>& v) { return Percentile(v, 0.9); }

}  // namespace

TEST_CASE("heading rate from gyroscope and accelerometer, any mounting and bank") {
  for (Mount m : {Mount::kFlat, Mount::kUpright, Mount::kTilted}) {
    for (double bank_deg : {20.0, 35.0, 45.0}) {
      for (int dir : {1, -1}) {
        const double phi = dir * bank_deg * kDegToRad;
        const double V = 28.0;
        const double psid = kGravity * std::tan(phi) / V;
        const double theta = 0.0;
        const V3 wb = {0.0, psid * std::sin(phi), psid * std::cos(phi)};
        const V3 fn = {0.0, V * psid, -kGravity};  // heading north: centripetal to the east
        const M3 R = Mul(Rz(0.0), Mul(Ry(theta), Rx(phi)));
        const V3 fb = Apply(Transposed(R), fn);
        const M3 Rpb = MountMatrix(m);
        const V3 g = Apply(Rpb, wb), a = Apply(Rpb, fb);
        double rate = 0.0;
        REQUIRE(YawRate({g[0], g[1], g[2]}, {a[0], a[1], a[2]}, rate));
        CHECK(rate == doctest::Approx(psid).epsilon(1e-9));
      }
    }
  }
}

TEST_CASE("heading rate rejects values that are not finite or not near one g") {
  double r = 0;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK_FALSE(YawRate({nan, 0, 0}, {0, 0, 9.8}, r));
  CHECK_FALSE(YawRate({0, 0, 0.1}, {0, 0, nan}, r));
  CHECK_FALSE(YawRate({0, 0, 0.1}, {0, 0, 0.0}, r));
  CHECK_FALSE(YawRate({0, 0, 0.1}, {0, 0, 40.0}, r));
}

TEST_CASE("criterion 1: phone alone, standard flight") {
  const Stats s = Run({});
  REQUIRE(s.n == kSeeds);
  CHECK(P90(s.e360) <= 1.0);
  CHECK(P90(s.e3t) <= 0.3);
}

TEST_CASE("criterion 1: the mounting of the phone does not matter") {
  for (Mount m : {Mount::kUpright, Mount::kTilted}) {
    FlightConfig cfg;
    cfg.mount = m;
    const Stats s = Run(cfg);
    CHECK(P90(s.e360) <= 1.0);
    CHECK(P90(s.e3t) <= 0.3);
  }
}

TEST_CASE("criterion 2: with an instrument airspeed") {
  FlightConfig cfg;
  cfg.instrument = true;
  const Stats s = Run(cfg);
  CHECK(P90(s.e90) <= 1.2);
  CHECK(P90(s.e360) <= 0.4);
}

TEST_CASE("criterion 4: GPS latency, unknown to the filter") {
  for (double latency : {0.5, 1.0}) {
    FlightConfig cfg;
    cfg.latency = latency;
    const Stats s = Run(cfg);
    CHECK(P90(s.e360) <= 1.0);
    CHECK(P90(s.e3t) <= 0.3);
  }
}

TEST_CASE("criterion 5: gyroscope drift 2 deg/s and noise three times larger") {
  FlightConfig cfg;
  cfg.gyro_bias_deg = 2.0;
  cfg.gyro_sd_deg = 0.9;
  const Stats s = Run(cfg);
  CHECK(P90(s.e3t) <= 0.6);
}

TEST_CASE("criterion 11: instrument airspeed with a scale error") {
  for (double scale : {0.03, 0.05, 0.07}) {
    FlightConfig cfg;
    cfg.instrument = true;
    cfg.airspeed_scale = scale;
    const Stats s = Run(cfg);
    CHECK(P90(s.eglide) <= 0.6);
  }
}

TEST_CASE("criterion 7: the reliability covers the real error") {
  for (bool instrument : {false, true}) {
    FlightConfig cfg;
    cfg.instrument = instrument;
    const Stats s = Run(cfg);
    MESSAGE("instrument=" << instrument << " cover 90/180/360/3t: " << s.cover90 << " " << s.cover180 << " " << s.cover360 << " " << s.cover3t << " of " << s.n);
    CHECK(s.cover90 >= 0.9 * s.n);
    CHECK(s.cover180 >= 0.9 * s.n);
    CHECK(s.cover360 >= 0.9 * s.n);
    CHECK(s.cover3t >= 0.9 * s.n);
  }
}

TEST_CASE("criterion 3 and the publishing rules") {
  FlightConfig cfg;
  int first_ok = 0, total = 0;
  for (int seed = 0; seed < kSeeds; ++seed) {
    cfg.direction = (seed % 2 == 0) ? 1 : -1;
    Estimator est;
    const Result r = Fly(cfg, 300 + static_cast<unsigned>(seed), est);
    double last_pub = -1e9;
    bool seen = false;
    for (const Point& p : r.points) {
      if (p.publish) {
        CHECK(p.state == Estimator::State::kValid);
        CHECK(p.quality >= 1);
        CHECK(p.quality <= 5);  // never 6, never 0
        CHECK(p.t - last_pub >= 5.0 - 1e-9);
        CHECK(p.turned_deg >= 90.0 - 1.0);
        CHECK(p.sigma <= 1.0);
        last_pub = p.t;
        if (!seen) {
          seen = true;
          ++total;
          first_ok += p.error <= 2.0 * p.sigma;
        }
      }
    }
  }
  CHECK(total >= kSeeds - 1);          // it does publish
  CHECK(first_ok >= 0.9 * total);      // and the first estimate is honest
}

TEST_CASE("a large change from the wind in use is confirmed before it is published") {
  FlightConfig cfg;
  Estimator est;
  const Result r = Fly(cfg, 7, est, /*known_wind_in_use=*/false);  // baseline: when it first publishes
  double t_first = 0;
  for (const Point& p : r.points) {
    if (p.publish) { t_first = p.t; break; }
  }
  REQUIRE(t_first > 0);
  Estimator est2;
  // wind in use 10 m/s away from the truth: three agreeing estimates are needed first
  est2.SetWindInUse(0, 0, true);
  FlightConfig far = cfg;
  far.wind_e = 10.0;
  far.wind_n = 0.0;
  const Result r2 = Fly(far, 7, est2, /*known_wind_in_use=*/true);
  double t_first2 = 0;
  for (const Point& p : r2.points) {
    if (p.publish) { t_first2 = p.t; break; }
  }
  REQUIRE(t_first2 > 0);
  CHECK(t_first2 >= t_first + 2.0);  // later than the unconfirmed publication
}

TEST_CASE("criterion 8: straight flight only, the phone alone never gives a wind") {
  for (bool instrument : {false, true}) {
    FlightConfig cfg;
    cfg.turns = 0;
    cfg.instrument = instrument;
    for (int seed = 0; seed < 8; ++seed) {
      Estimator est;
      const Result r = Fly(cfg, 500 + static_cast<unsigned>(seed), est);
      for (const Point& p : r.points) {
        CHECK(p.state != Estimator::State::kValid);
        CHECK_FALSE(p.publish);
      }
      REQUIRE_FALSE(r.points.empty());
      CHECK(AtEnd(r)->sigma >= 1.5);
    }
  }
}

TEST_CASE("criterion 11 of SECURITY: clock offsets between the sensors and the program") {
  for (std::int64_t offset : {std::int64_t{0}, std::int64_t{3'600'000'000'000}}) {
    FlightConfig cfg;
    cfg.clock_offset_ns = offset;
    const Stats s = Run(cfg);
    CHECK(P90(s.e360) <= 1.0);
    CHECK(P90(s.e3t) <= 0.3);
  }
  FlightConfig cfg;
  cfg.clock_jump_ns = 7'200'000'000'000;  // a jump of two hours in the middle of the flight
  Estimator est;
  const Result r = Fly(cfg, 11, est);
  CHECK(r.counters.gaps >= 1);
  for (const Point& p : r.points) {
    CHECK(std::isfinite(p.error));
    CHECK(std::isfinite(p.sigma));
  }
}

TEST_CASE("switched off: nothing is stored or published") {
  Estimator est;
  est.SetActive(false);
  for (int i = 0; i < 1000; ++i) est.PushGyro(i + 1, i + 1, 0.1, 0.0, 0.0);
  const auto out = est.OnGps(1'000'000'000, 3.0, 4.0, true);
  CHECK(out.state == Estimator::State::kOff);
  CHECK_FALSE(out.publish);
  CHECK(est.GetCounters().dropped_samples == 0);
}

TEST_CASE("take-off and landing reset the module and nothing is published on the ground") {
  FlightConfig cfg;
  Estimator est;
  Fly(cfg, 3, est);
  est.SetFlying(false);
  const auto out = est.Poll(400'000'000'000);
  CHECK_FALSE(out.publish);
  CHECK(out.state != Estimator::State::kValid);
  est.SetFlying(true);
  CHECK(est.GetCounters().resets == 0);  // a take-off is not a fault
}

TEST_CASE("garbage in, in any order: no crash, nothing not finite") {
  std::mt19937_64 rng(5);
  std::uniform_real_distribution<double> ud(-1.0, 1.0);
  const double vals[] = {0.0, 1.0, -1.0, 9.81, 1e300, -1e300, std::numeric_limits<double>::infinity(),
                         -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(), 40.0, 35.0};
  auto pick = [&]() { return rng() % 3 == 0 ? vals[rng() % (sizeof(vals) / sizeof(vals[0]))] : ud(rng) * 20.0; };
  Estimator est;
  est.SetActive(true);
  std::int64_t t = 0;
  for (int i = 0; i < 1'000'000; ++i) {
    t += static_cast<std::int64_t>(rng() % 40'000'000) - 2'000'000;  // sometimes backwards
    switch (rng() % 6) {
      case 0: est.PushGyro(t, t, pick(), pick(), pick()); break;
      case 1: est.PushAccel(t, t, pick(), pick(), pick()); break;
      case 2: est.PushMagnetic(t, t, pick(), pick(), pick()); break;
      case 3: est.OnAirspeed(t, pick()); break;
      case 4: {
        const auto o = est.OnGps(t, pick(), pick(), rng() % 5 != 0);
        CHECK(std::isfinite(o.east));
        CHECK(std::isfinite(o.north));
        CHECK(std::isfinite(o.uncertainty));
        CHECK(std::isfinite(o.speed));
        if (o.publish) {
          CHECK(o.speed < 30.0);
          CHECK(o.quality >= 1);
          CHECK(o.quality <= 5);
        }
        break;
      }
      default: est.SetAltitude(pick()); break;
    }
    if (i % 100'000 == 0) est.SetFlying(rng() % 2 == 0);
  }
}

TEST_CASE("a burst bigger than the buffer is a gap, counted, with no allocation or crash") {
  Estimator est;
  est.SetActive(true);
  for (int i = 0; i < 100'000; ++i) est.PushGyro(i + 1, i + 1, 0.0, 0.0, 0.1);
  const auto c1 = est.GetCounters();
  CHECK(c1.dropped_samples >= 100'000 - 2048);
  est.Poll(1);
  CHECK(est.GetCounters().gaps >= 1);
}

TEST_CASE("the sample queue is lock-free and loses nothing it accepted, across threads") {
  SampleBuffer<1024> buf;
  constexpr int kTotal = 300'000;
  std::atomic<bool> done{false};
  std::uint64_t popped = 0;
  std::int64_t last = -1;
  bool ordered = true;
  std::thread consumer([&] {
    Sample s;
    while (!done.load() || true) {
      if (buf.Pop(s)) {
        ++popped;
        if (s.event_ns <= last) ordered = false;
        last = s.event_ns;
      } else if (done.load()) {
        break;
      }
    }
  });
  std::uint64_t pushed = 0;
  for (int i = 1; i <= kTotal; ++i) {
    Sample s;
    s.event_ns = i;
    if (buf.Push(s)) ++pushed;
  }
  done.store(true);
  consumer.join();
  CHECK(ordered);
  CHECK(popped == pushed);
  CHECK(pushed + buf.Dropped() == static_cast<std::uint64_t>(kTotal));
}

TEST_CASE("the filter rejects inputs that are not finite and stays sane") {
  WindFilter f;
  f.Reset(30.0, 5.0);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(f.UpdateGps(nan, 0.0, 0.0) == WindFilter::GpsResult::kRejected);
  f.Predict(nan, 0.1);
  f.UpdateAirspeed(nan, 0.5);
  f.UpdateAirspeed(500.0, 0.5);
  CHECK(f.Sane());
  CHECK(std::isfinite(f.WindEast()));
  CHECK(std::isfinite(f.WindSigma()));
}
