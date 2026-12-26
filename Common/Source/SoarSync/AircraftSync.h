/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, aircraft: the aircraft kind of the shared file sync (FileSync.h). It sends the profiles of
// _Configuration and, for each, the polar LK8000 itself would load for it, whole and unchanged, named by the
// file's base name (Soar Studio's aircraft spec). Only with a files:write pairing; never in flight.

#ifndef SOARSYNC_AIRCRAFTSYNC_H
#define SOARSYNC_AIRCRAFTSYNC_H

#ifndef UNICODE

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "FileSync.h"

namespace soarsync {

constexpr std::string_view kAircraftCheckPath = "/api/v1/aircraft/check";
constexpr std::string_view kAircraftUploadPath = "/api/v1/aircraft";
constexpr uint64_t kMaxAircraftBytes = 65536;
constexpr size_t kMaxAircraftFiles = 50;  // the server keeps at most 50 per device

// The bytes of the polar a profile names (its PolarFile1 value as written), or nothing when it cannot be found.
using PolarReader = std::function<std::optional<std::string>(const std::string& polar_value)>;

// The value of PolarFile1 in a profile's text, without quotes; empty when none.
std::string PolarValue(const std::string& profile_text);
// The part after the last '/' or '\'.
std::string BaseName(const std::string& path);
// A name the server takes: 1 to 100 characters, not "." or "..", no '/', '\' or control character.
bool ValidAircraftName(const std::string& name);

// The first line that is not a comment reads as a polar: 8 or 9 comma-separated numbers (text after "//"
// dropped, as some shipped polars carry a note there). Anything else is never sent as a polar.
bool LooksLikePolar(const std::string& bytes);
// A resolved polar path in the folder holding LK8000's private files (the link, the tokens): never sent.
// whole_tree: the private folder holds nothing but private files (Android), so anything below it counts.
bool InsidePrivateFolder(const std::string& path, const std::string& private_dir, bool whole_tree);

// The settled profiles (*.acf, any case) of the folder, and the polars they name, read into memory.
std::vector<FlightFile> ScanAircraft(const std::string& folder, int64_t now, const PolarReader& read_polar,
                                     const ScanOptions& options = {});

// Aircraft, with LK8000's own polar lookup.
const FileKind& AircraftKind();

// Where the aircraft state lives; empty when there is no private folder.
std::string AircraftStatePath();

}  // namespace soarsync

#endif  // UNICODE

#endif  // SOARSYNC_AIRCRAFTSYNC_H
