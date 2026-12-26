/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, shared by every kind of file: what the device knows about each file of a folder, by
// SHA-256, kept in a small text file whose format never changes (pending, confirmed, rejected, back-off).

#ifndef SOARSYNC_SYNCSTATE_H
#define SOARSYNC_SYNCSTATE_H

#ifndef UNICODE

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace soarsync {

// No wait asked by a server, and no back-off, lasts longer than this.
constexpr int64_t kMaxWaitS = 86400;
// Every 90 days, on Wi-Fi, an automatic run checks every file again, sent ones included (flight-sync.md rule 8).
constexpr int64_t kFullCheckEveryS = 90 * 86400;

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
  int64_t full_check = 0;  // the last time every file was checked again with the server (rule 8)
  // the server refused this kind for the device's token (insufficient_scope): nothing is sent or retried
  // until the device is paired again, which removes this file. Written only when set, so older files read as before.
  bool scope_refused = false;

 private:
  std::map<std::string, Entry> entries;
};

}  // namespace soarsync

#endif  // UNICODE
#endif  // SOARSYNC_SYNCSTATE_H
