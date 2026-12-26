/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, flights: the flight kind of the shared file sync, and the background job that runs it after
// landing and at start, never in flight, see FlightSync.h.

#include "FlightSync.h"

#ifndef UNICODE

#include <atomic>
#include <cstdio>
#include <ctime>
#include <memory>
#include <mutex>
#include "AircraftSync.h"
#include "Jobs.h"
#include "SessionLog.h"
#include "TokenStore.h"
#include "Tracking/http_session.h"
#include "../../Header/Defines.h"
#include "LocalPath.h"
#ifdef ANDROID
#include "Android/NetUtil.h"
#include "Java/Global.hxx"
#endif

namespace soarsync {

const FileKind& FlightKind() {
  static const FileKind kind{
      "flights", kCheckPath, kUploadPath, kMaxFlightBytes, "invalid_igc",
      [](const std::string& folder, HashCache& cache, int64_t now, const ScanOptions& options) {
        return ScanFlights(folder, cache, now, nullptr, options);
      }};
  return kind;
}

// ---- the background job and its scheduling ----
//
// Requests: 60 s after start (RequestSync, earliest wins) and 75 s after the logger closes a file
// (RequestSyncAfterLanding, latest wins, so a file closed later is never left out). A request waits
// while `hold` is true; a run that is going when the glider takes off (or the logger starts) is
// stopped, keeps what it learnt, and its request comes back for after the landing.

namespace {

std::mutex status_mutex;
std::string status_text;

void SetStatus(std::string text) {
  std::lock_guard<std::mutex> lock(status_mutex);
  status_text = std::move(text);
}

std::string Describe(const SyncReport& r, const char* title = "Flights") {
  if (r.disconnected) {
    return "Soar Studio: this device is no longer connected";
  }
  if (r.scope_refused) {
    return std::string(title) + ": " + r.note;  // quiet: "pair again to send aircraft"
  }
  if (r.nothing_to_do && r.stopped_by.empty()) {
    return std::string(title) + ": nothing new to send";
  }
  std::string text = std::string(title) + ": " + std::to_string(r.sent) + " sent";
  if (r.known) {
    text += ", " + std::to_string(r.known) + " already there";
  }
  if (r.rejected) {
    text += ", " + std::to_string(r.rejected) + " not accepted";
  }
  if (r.failed + r.left) {
    text += ", " + std::to_string(r.failed + r.left) + " later";
  }
  if (!r.stopped_by.empty() || !r.note.empty()) {
    text += " (" + (r.stopped_by.empty() ? r.note : r.stopped_by) + ")";
  }
  return text;
}

class FlightSyncJob final : public Job {
 public:
  explicit FlightSyncJob(bool whole) : Job("SoarSyncFlights"), whole_archive(whole) {}
  // shutdown or take-off: ends soon, keeps what it learnt
  void Cancel() override { stop.store(true); }
  // the link changed: ends soon, writes nothing more
  void Discard() {
    discard.store(true);
    stop.store(true);
  }
  bool WholeArchive() const { return whole_archive; }

 protected:
  void Work() override {
    auto link = LoadLink(LinkPath());
    if (!link) {
      return;
    }
    SetStatus("Flights: looking for new flights...");
    std::unique_ptr<SessionLog> log;  // opened at the first line: a run with nothing to send leaves no file
    const std::string first = "LK8000 " LKVERSION "." LKRELEASE ", server " + link->origin;
    TCHAR folder[MAX_PATH];
    LocalPath(folder, _T(LKD_LOGS));
    SyncEnv env;
    env.kind = &FlightKind();
    env.origin = link->origin;
    env.link_path = LinkPath();
    env.state_path = SyncStatePath();
    env.cache_path = PrivatePath("soarsync-hashes.txt");
    env.logger_folder = folder;
    const StrictCalls calls = StrictTransport(&stop);
    env.http = calls.http;
    env.upload = calls.upload;
#ifdef ANDROID
    // unknown counts as metered: the whole archive waits for a network known not to be
    env.on_wifi = [] { return NetUtil::isMetered(Java::GetEnv()) == 0; };
#endif
    env.now = [] { return static_cast<int64_t>(time(nullptr)); };
    env.stopped = [this] { return stop.load(); };
    env.discarded = [this] { return discard.load(); };
    env.log = [&log, &first](const std::string& text) {
      if (!log) {
        log = std::make_unique<SessionLog>(SessionLogFolder(), "sync");
        log->Line(first + ", transport: " + http_session::transport_info());
      }
      log->Line(text);
    };
    env.progress = [](int done, int total) {
      SetStatus("Flights: sending " + std::to_string(done + 1) + " of " + std::to_string(total) + "...");
    };
#ifdef KOBO
    env.gzip_level = 1;
#else
    env.gzip_level = 6;
#endif
    env.whole_archive = whole_archive;

    // aircraft after flights, with their own state and answers, the same token (aircraft.md, On the device)
    TCHAR configuration[MAX_PATH];
    LocalPath(configuration, _T(LKD_CONF));
    SyncEnv aircraft = env;
    aircraft.kind = &AircraftKind();
    aircraft.state_path = AircraftStatePath();
    aircraft.cache_path.clear();
    aircraft.logger_folder = configuration;
    aircraft.progress = [](int done, int total) {
      SetStatus("Aircraft: sending " + std::to_string(done + 1) + " of " + std::to_string(total) + "...");
    };
    aircraft.whole_archive = false;
    std::string access;  // refreshed once for both kinds
    env.access = &access;
    aircraft.access = &access;

    const std::vector<SyncReport> reports = RunKinds({&env, &aircraft});
    if (!discard.load() && !reports.empty()) {
      std::string text = stop.load() ? "Flights: paused, the rest after landing" : Describe(reports[0]);
      if (reports.size() > 1 && !reports[0].disconnected && !stop.load()) {
        const SyncReport& a = reports[1];
        if (!(a.nothing_to_do && a.stopped_by.empty() && !a.scope_refused)) {
          text += "\n" + Describe(a, "Aircraft");  // nothing new for aircraft: not worth a line
        }
      }
      SetStatus(text);
    }
  }

 private:
  const bool whole_archive;
  std::atomic<bool> stop{false};
  std::atomic<bool> discard{false};
};

constexpr const char* kWaitingText = "Flights: waiting until landed and the logger stops";
std::atomic<int64_t> start_at{0};    // 0: none; the earliest wins
std::atomic<int64_t> landing_at{0};  // 0: none; the latest wins
std::atomic<bool> requested_whole{false};
std::shared_ptr<FlightSyncJob> running;  // UI thread only

bool Due(const std::atomic<int64_t>& at, int64_t now) {
  const int64_t t = at.load();
  return t != 0 && t <= now;
}

// Takes a due request; a newer request that arrives meanwhile is kept.
bool Take(std::atomic<int64_t>& at, int64_t now) {
  int64_t t = at.load();
  return t != 0 && t <= now && at.compare_exchange_strong(t, 0);
}

}  // namespace

void RequestSync(int64_t at_s, bool whole_archive) {
  if (whole_archive) {
    requested_whole.store(true);
  }
  int64_t current = start_at.load();
  while ((current == 0 || at_s < current) && !start_at.compare_exchange_weak(current, at_s)) {
  }
}

void RequestSyncAfterLanding(int64_t at_s) {
  int64_t current = landing_at.load();
  while (at_s > current && !landing_at.compare_exchange_weak(current, at_s)) {
  }
}

void SyncTick(bool hold) {
  if (running && running->Finished()) {
    running.reset();
    ReapFinished();
  }
  const int64_t now = static_cast<int64_t>(time(nullptr));
  if (running) {
    if (hold) {
      // never in flight: the run stops, and starts again after the landing
      RequestSync(now, running->WholeArchive());
      running->Cancel();
    }
    return;
  }
  if (hold) {
    if ((Due(start_at, now) || Due(landing_at, now)) && SyncStatus() != kWaitingText) {
      SetStatus(kWaitingText);  // requests wait for the landing, and the pilot sees why
    }
    return;
  }
  const bool start_due = Take(start_at, now);
  const bool landing_due = Take(landing_at, now);
  if (!start_due && !landing_due) {
    return;
  }
  if (!LoadLink(LinkPath())) {
    requested_whole.store(false);
    return;
  }
  try {
    running = std::make_shared<FlightSyncJob>(requested_whole.exchange(false));
    Adopt(running);
  } catch (...) {
    running.reset();  // no thread: the sync waits for the next request
    SetStatus("Flights: could not start");
  }
}

std::string SyncStatePath() {
  return PrivatePath("soarsync-flights.txt");
}

void ForgetSyncState() {
  std::lock_guard<std::mutex> lock(SyncFilesMutex());
  if (running) {
    running->Discard();
  }
  for (const std::string& path : {SyncStatePath(), AircraftStatePath()}) {
    if (!path.empty()) {
      std::remove(path.c_str());  // a new pairing may have a wider scope: aircraft are asked again
    }
  }
  SetStatus({});
}

std::string SyncStatus() {
  std::lock_guard<std::mutex> lock(status_mutex);
  return status_text;
}

bool SyncRunning() {
  return running != nullptr;
}

}  // namespace soarsync

#endif  // UNICODE
