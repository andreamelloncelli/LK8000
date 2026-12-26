/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: sends the logger's closed IGC files to the pilot's account after landing and at start,
// following the device rules of Soar Studio's flight-sync spec: hash once, ask which are missing, upload only
// those, newest first, one at a time, gzip, back off. Runs in a background job, never in flight.
// Files go in 64 KB pieces, compressed on the fly, never whole in memory. "Send flights" sends the whole archive
// and checks every file again, only on Wi-Fi (on mobile data it sends the new flights only); every 90 days an
// automatic run on Wi-Fi checks again the files already sent, and never sends an older one on its own. Not as the spec asks: a new file is always checked before it is uploaded;
// a file whose time is before the pairing (a device clock reset to an old date) goes only with "Send flights".

#ifndef SOARSYNC_FLIGHTSYNC_H
#define SOARSYNC_FLIGHTSYNC_H

#ifndef UNICODE

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace soarsync {

constexpr std::string_view kCheckPath = "/api/v1/flights/check";
constexpr std::string_view kUploadPath = "/api/v1/flights";
constexpr size_t kMaxCheckHashes = 500;
constexpr uint64_t kMaxFlightBytes = 8 * 1024 * 1024;
// No wait asked by a server, and no back-off, lasts longer than this.
constexpr int64_t kMaxWaitS = 86400;

struct HttpAnswer {
  long status = 0;          // 0: no answer (network, TLS, stopped)
  std::string body;
  long retry_after = 0;     // seconds, 0 when absent
  std::string failure;      // the transport's reason when status is 0
  std::string trace;        // allowlisted connection lines, for the session log
};

using HttpCall = std::function<HttpAnswer(const std::string& url, const std::vector<std::string>& headers,
                                          const std::string& body, const std::string& content_type, long timeout_s)>;

// A request body made piece by piece: fills the buffer, returns the bytes written, 0 at the end, -1 to stop.
using BodyReader = std::function<long(char* buffer, size_t size)>;
using UploadCall = std::function<HttpAnswer(const std::string& url, const std::vector<std::string>& headers,
                                            const BodyReader& body, const std::string& content_type, long timeout_s)>;

// The strict transport, one kept-alive connection for all the calls of a run: small requests and streamed
// uploads. The flag, when given, stops a transfer at once.
struct StrictCalls {
  HttpCall http;
  UploadCall upload;
};
StrictCalls StrictTransport(const std::atomic<bool>* abort = nullptr);

// What the device knows about each file of the logger folder, by SHA-256.
class SyncState {
 public:
  enum class Kind { Pending, Confirmed, Rejected };
  struct Entry {
    Kind kind = Kind::Pending;
    int failures = 0;
    int64_t next_try = 0;
  };

  void Parse(const std::string& text);
  std::string Serialise() const;
  bool Load(const std::string& path);
  bool Save(const std::string& path) const;

  Entry Get(const std::string& sha256) const;
  void Set(const std::string& sha256, const Entry& entry) { entries[sha256] = entry; }
  // Drops what the folder no longer holds.
  void KeepOnly(const std::vector<std::string>& hashes);
  // A clock that was wrong, or a server asking too much, never stops the sync for longer than kMaxWaitS.
  void ClampWaits(int64_t now);

  int64_t since = 0;       // automatic runs send files recorded from this time; older ones by hand
  int64_t next_run = 0;    // no automatic run before (Retry-After, a full server)
  int64_t full_check = 0;  // the last time every file was checked again with the server (rule 8); set back
                           // so the next check is a day away while some file still fails

 private:
  std::map<std::string, Entry> entries;
};

// Every 90 days, on Wi-Fi, an automatic run checks every file again, sent ones included (flight-sync.md rule 8).
constexpr int64_t kFullCheckEveryS = 90 * 86400;

// The file name sent as X-Soar-Filename: ASCII letters, digits, dot, dash, underscore and space only,
// at most 100 characters; empty (not sent) otherwise.
std::string DisplayName(std::string_view name);

// The error code of an answer as it may be logged: a known code, "other", or empty.
std::string LoggableError(const std::string& body);

struct SyncEnv {
  std::string origin;           // from the stored link
  std::string link_path;
  std::string state_path;
  std::string cache_path;
  std::string logger_folder;
  HttpCall http;
  UploadCall upload;
  std::function<int64_t()> now;
  // the whole archive goes only on a network that is not metered (Wi-Fi); unknown counts as metered
  std::function<bool()> on_wifi = [] { return true; };
  // the run ends early (shutdown, take-off): what it learnt is saved
  std::function<bool()> stopped = [] { return false; };
  // the link changed under the run: it ends without writing the link or the state
  std::function<bool()> discarded = [] { return false; };
  // one line of the session log; the job opens the log file only when there is something to say
  std::function<void(const std::string&)> log;
  std::function<void(int done, int total)> progress;
  int gzip_level = 6;           // 1 on e-readers
  bool whole_archive = false;   // by hand ("Send flights"): older files too, every file checked again, on Wi-Fi
  int64_t budget_s = 60;        // automatic runs: the rest at the next run
};

struct SyncReport {
  int sent = 0;           // stored now
  int known = 0;          // the server already had them (or the pilot deleted them)
  int rejected = 0;       // not IGC, too large: not retried until the file changes
  int failed = 0;         // to try again later
  int left = 0;           // still waiting (budget, a stop)
  bool nothing_to_do = false;
  bool disconnected = false;  // the server no longer knows this device: the link was forgotten
  std::string stopped_by;     // why the run ended early, for the screen and the log
  std::string note;           // shown with the result, but not a stop ("older flights wait for Wi-Fi")
};

// One run; never throws. Link and state files are changed only under one lock shared with
// ForgetSyncState, so a disconnect or a new pairing always wins over a running job.
SyncReport RunSync(SyncEnv& env);

// Scheduling, see FlightSync.cpp. RequestSync and RequestSyncAfterLanding can be called from any thread.
// A request waits while `hold` (flying, or the logger recording) is true.
void RequestSync(int64_t at_s, bool whole_archive);   // the earliest request wins
void RequestSyncAfterLanding(int64_t at_s);           // the latest request wins: the newest file is never missed
void SyncTick(bool hold);                             // UI thread, about twice a second
std::string SyncStatus();
bool SyncRunning();
// Where the sync state lives; empty when there is no private folder.
std::string SyncStatePath();
// For a disconnect or a new link, called before the link file is forgotten: stops a running sync
// without letting it write again, and drops what it knew. UI thread only.
void ForgetSyncState();

}  // namespace soarsync

#endif  // UNICODE
#endif  // SOARSYNC_FLIGHTSYNC_H
