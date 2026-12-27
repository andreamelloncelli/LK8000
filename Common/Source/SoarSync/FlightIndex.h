/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, first part: the list of closed IGC files in the logger
// folder with their SHA-256, kept in a small cache so a file is hashed once.
// No network and no user interface here. Built only where TCHAR is char
// (Android, Kobo, Linux); the module is optional and changes nothing else.

#ifndef SOARSYNC_FLIGHTINDEX_H
#define SOARSYNC_FLIGHTINDEX_H

#ifndef UNICODE

#include <cstdint>
#include <map>
#include <optional>
#include <functional>
#include <string>
#include <vector>

namespace soarsync {

// A file younger than this may still be written by the logger: left for the next scan.
constexpr int64_t kSettleSeconds = 60;

struct FlightFile {
  std::string name;    // file name in the logger folder, no path
  uint64_t size = 0;   // bytes
  int64_t mtime = 0;   // seconds since the epoch
  std::string sha256;  // 64 lowercase hex characters
  // kinds whose files are small and may not be plain files (an aircraft's polar inside LK8000's archive):
  // the bytes as read at the scan, sent as they are
  bool in_memory = false;
  std::string bytes;
};

// SHA-256 of a whole file, read in fixed-size chunks; empty when unreadable.
std::optional<std::string> Sha256File(const std::string& path);

// SHA-256 of bytes in memory, as hex.
std::string Sha256Text(const std::string& bytes);

// Hex text of a 32-byte digest.
std::string ToHex(const unsigned char* digest, size_t size);

// True for names ending in ".igc", any letter case.
bool IsIgcName(const std::string& name);

// Cache of known hashes, keyed by name; an entry is reused only when size and
// modification time are unchanged. Stored as one tab-separated line per file.
class HashCache {
 public:
  bool Load(const std::string& path);
  bool Save(const std::string& path) const;
  void Parse(const std::string& text);
  std::string Serialise() const;

  const FlightFile* Find(const std::string& name, uint64_t size, int64_t mtime) const;
  void Put(const FlightFile& file);
  // Drops entries whose file is gone, so the cache never grows without bound.
  void KeepOnly(const std::vector<std::string>& names);
  size_t Size() const { return entries.size(); }

 private:
  std::map<std::string, FlightFile> entries;
};

// Larger files are not IGC flights a logger writes: they are neither hashed nor listed.
constexpr uint64_t kMaxScannedBytes = 8 * 1024 * 1024;

struct ScanOptions {
  int64_t listed_from = INT64_MIN;    // older files are not hashed nor listed (they stay in the cache)
  std::function<bool()> stopped;      // checked before each file: the scan ends early
  // files last written at or before this time are closed (the logger closed them, or an earlier run of the
  // program wrote them): listed however young they are
  int64_t closed_through = INT64_MIN;
  size_t* young = nullptr;            // counts the files left for the next scan because they are too young
};

// Closed regular IGC files of the folder (settled for kSettleSeconds before `now`, or known closed through
// options.closed_through; a modification time in the future counts as settled), hashing only those the cache
// does not know.
// `hashed` counts the new hashes.
std::vector<FlightFile> ScanFlights(const std::string& folder, HashCache& cache, int64_t now, size_t* hashed = nullptr,
                                    const ScanOptions& options = {});

}  // namespace soarsync

#endif  // UNICODE
#endif  // SOARSYNC_FLIGHTINDEX_H
