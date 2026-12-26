/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, shared by every kind of file (Soar Studio's file-sync spec): hash once, ask which are missing,
// upload only those, newest first, one at a time, gzip, back off. A FileKind says what differs; flights are one.

#ifndef SOARSYNC_FILESYNC_H
#define SOARSYNC_FILESYNC_H

#ifndef UNICODE

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include "FlightIndex.h"
#include "SyncState.h"
#include "SyncTransport.h"

namespace soarsync {

constexpr size_t kMaxCheckHashes = 500;

// What a kind of file decides (file-sync.md, What a kind decides).
struct FileKind {
  const char* noun;               // in messages: "flights"
  std::string_view check_path;    // "which of these are missing"
  std::string_view upload_path;   // one file's bytes
  uint64_t max_bytes;             // largest file
  const char* refused_code;       // the server's code for a file it will never take, e.g. "invalid_igc"
  // the closed files of the folder, with their hashes (FlightIndex.h)
  std::function<std::vector<FlightFile>(const std::string& folder, HashCache& cache, int64_t now,
                                        const ScanOptions& options)> scan;
};

struct SyncEnv {
  const FileKind* kind = nullptr;  // what is sent; required
  std::string origin;           // from the stored link
  std::string link_path;
  std::string state_path;
  std::string cache_path;
  std::string logger_folder;    // the kind's folder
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
  bool whole_archive = false;   // by hand: older files too, every file checked again, on Wi-Fi
  int64_t budget_s = 60;        // automatic runs: the rest at the next run
};

struct SyncReport {
  int sent = 0;           // stored now
  int known = 0;          // the server already had them (or the pilot deleted them)
  int rejected = 0;       // refused for good, too large: not retried until the file changes
  int failed = 0;         // to try again later
  int left = 0;           // still waiting (budget, a stop)
  bool nothing_to_do = false;
  bool disconnected = false;  // the server no longer knows this device: the link was forgotten
  std::string stopped_by;     // why the run ended early, for the screen and the log
  std::string note;           // shown with the result, but not a stop ("older flights wait for Wi-Fi")
};

// One run; never throws. Link and state files are changed only under SyncFilesMutex(), shared with
// ForgetSyncState, so a disconnect or a new pairing always wins over a running job.
SyncReport RunSync(SyncEnv& env);

// Every change to the link file or a state file, by a job or by the panel, happens under this lock.
std::mutex& SyncFilesMutex();

}  // namespace soarsync

#endif  // UNICODE
#endif  // SOARSYNC_FILESYNC_H
