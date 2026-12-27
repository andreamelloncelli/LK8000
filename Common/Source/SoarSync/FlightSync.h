/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, flights: the flight kind of the shared file sync (FileSync.h) and its background job, which
// sends the logger's closed IGC files after landing and at start, never in flight.
//
// The rules of Soar Studio's flight-sync spec: hash once, ask which are missing, upload only those, newest first,
// one at a time, in 64 KB pieces compressed on the fly, back off. "Send flights" sends the whole archive and
// checks every file again, only on Wi-Fi (on mobile data it sends the new flights only); an automatic run on Wi-Fi
// does the same every 90 days. Not as the spec asks: a new file is always checked before it is uploaded; a file
// whose time is before the pairing (a device clock reset to an old date) goes only with "Send flights".

#ifndef SOARSYNC_FLIGHTSYNC_H
#define SOARSYNC_FLIGHTSYNC_H

#ifndef UNICODE

#include <cstdint>
#include <string>
#include <string_view>
#include "FileSync.h"

namespace soarsync {

constexpr std::string_view kCheckPath = "/api/v1/flights/check";
constexpr std::string_view kUploadPath = "/api/v1/flights";
constexpr uint64_t kMaxFlightBytes = 8 * 1024 * 1024;

// Flights: the logger folder's IGC files, never replaced (a new content is a new flight).
const FileKind& FlightKind();

// Scheduling, see FlightSync.cpp. RequestSync and RequestSyncAfterLanding can be called from any thread.
// A request waits while `hold` (flying, or the logger recording) is true.
void RequestSync(int64_t at_s, bool whole_archive);   // the earliest request wins
void RequestSyncAfterLanding(int64_t at_s);           // the latest request wins: the newest file is never missed
void SyncTick(bool hold);                             // UI thread, about twice a second
std::string SyncStatus();
// The pilot's line for one kind's report, e.g. "Flights: 1 sent".
std::string DescribeReport(const SyncReport& r, const char* title);
// The logger closed its file at `at_s` (Logger.cpp): files written by then count as closed at once.
void NoteLoggerClosed(int64_t at_s);
// Files last written at or before the result are closed: those of an earlier run of the program (started at
// `program_start`), and those the logger closed by `logger_closed`.
int64_t ClosedThroughFor(int64_t program_start, int64_t logger_closed);
bool SyncRunning();
// Where the sync state lives; empty when there is no private folder.
std::string SyncStatePath();
// For a disconnect or a new link, called before the link file is forgotten: stops a running sync
// without letting it write again, and drops what it knew. UI thread only.
void ForgetSyncState();

}  // namespace soarsync

#endif  // UNICODE
#endif  // SOARSYNC_FLIGHTSYNC_H
