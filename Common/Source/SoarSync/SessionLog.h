/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: one plain-text log file per connection session (pairing or revoke),
// always on, newest 20 kept, so a failure can be read afterwards. Never holds secrets:
// the caller writes no codes, tokens or bodies, and a last scrubber blanks anything
// shaped like a token or a user code.

#ifndef SOARSYNC_SESSIONLOG_H
#define SOARSYNC_SESSIONLOG_H

#include <cstdio>
#include <string>
#include <string_view>

namespace soarsync {

constexpr size_t kKeptSessionLogs = 20;
constexpr size_t kMaxSessionLogBytes = 256 * 1024;

// The folder for session logs, in the LK8000 home folder (readable over USB, or from the
// phone's file manager); empty when unknown.
std::string SessionLogFolder();

// Blanks token-shaped (sst_a_..., sst_r_...) and user-code-shaped (ABCD-EFGH) text.
std::string Scrub(std::string text);

class SessionLog {
 public:
  // Opens <folder>/<kind>-YYYYMMDD-HHMMSS.log after deleting the oldest session logs
  // beyond the newest kKeptSessionLogs - 1. An empty folder or a failure logs nothing.
  SessionLog(const std::string& folder, std::string_view kind);
  ~SessionLog();

  SessionLog(const SessionLog&) = delete;
  SessionLog& operator=(const SessionLog&) = delete;

  // One line, prefixed with the UTC time, scrubbed; ignored past kMaxSessionLogBytes.
  void Line(std::string_view text);

  bool IsOpen() const { return file != nullptr; }
  const std::string& Path() const { return path; }

 private:
  FILE* file = nullptr;
  std::string path;
  size_t written = 0;
};

// True for file names this log writes, the only ones pruning may delete.
bool IsSessionLogName(std::string_view name);

}  // namespace soarsync

#endif  // SOARSYNC_SESSIONLOG_H
