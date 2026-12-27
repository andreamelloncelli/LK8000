/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, aircraft: the profiles and their polars, read into memory at the scan and sent by name,
// see AircraftSync.h. The polar is found by LK8000's own lookup (OpenPolarFile), so a polar shipped inside
// LK8000 goes too.

#include "AircraftSync.h"

#ifndef UNICODE

#include <sys/stat.h>
#include <climits>
#include <cstdlib>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <istream>
#include <set>
#include <sstream>
#include "TokenStore.h"
#include "utils/filesystem.h"
#include "../../Header/Defines.h"
#include "GliderPolar/Polar.h"
#include "LocalPath.h"
#include "utils/strcpy.h"

namespace soarsync {

namespace {

bool IsProfileName(const std::string& name) {
  if (name.size() < 5) {
    return false;
  }
  std::string end = name.substr(name.size() - 4);
  std::transform(end.begin(), end.end(), end.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return end == ".acf";
}

std::optional<std::string> ReadSmall(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::string bytes;
  char piece[4096];
  while (in.read(piece, sizeof(piece)) || in.gcount() > 0) {
    bytes.append(piece, static_cast<size_t>(in.gcount()));
    if (bytes.size() > kMaxAircraftBytes) {
      return std::nullopt;  // the server would refuse it: never sent
    }
  }
  return bytes;
}

// The polar LK8000 would load for this value: its prefixes taken off as the profile loader does, then
// OpenPolarFile's order (absolute, _Polars, old name, system, inside the archive too).
std::optional<std::string> ReadLkPolar(const std::string& value) {
  if (value.empty() || value.size() >= MAX_PATH) {
    return std::nullopt;
  }
  TCHAR name[MAX_PATH];
  lk::strcpy(name, value.c_str());
  RemoveFilePathPrefix(_T(R"(%LOCAL_PATH%)"), name);
  RemoveFilePathPrefix(_T(LKD_POLARS), name);
  RemoveFilePathPrefix(_T(LKD_SYS_POLAR), name);
  TCHAR found[MAX_PATH] = {};
  zzip_file_stream stream = OpenPolarFile(name, found);
  if (!stream) {
    return std::nullopt;
  }
  // a profile may name any path: never one in the folder of the link and tokens (Fable, final check 2)
  std::string private_dir = PrivatePath("x");
  private_dir = private_dir.empty() ? std::string() : private_dir.substr(0, private_dir.size() - 2);
  char real_dir[PATH_MAX];
  char real_found[PATH_MAX];
  if (!private_dir.empty() && realpath(private_dir.c_str(), real_dir)) {
    private_dir = real_dir;
  }
  const std::string resolved = realpath(found, real_found) ? std::string(real_found) : std::string(found);
#ifdef ANDROID
  constexpr bool kWholeTree = true;
#else
  constexpr bool kWholeTree = false;
#endif
  if (InsidePrivateFolder(resolved, private_dir, kWholeTree)) {
    return std::nullopt;
  }
  std::istream in(&stream);
  std::string bytes;
  char piece[4096];
  while (in.read(piece, sizeof(piece)) || in.gcount() > 0) {
    bytes.append(piece, static_cast<size_t>(in.gcount()));
    if (bytes.size() > kMaxAircraftBytes) {
      return std::nullopt;
    }
  }
  return bytes;
}

}  // namespace

std::string PolarValue(const std::string& profile_text) {
  std::istringstream in(profile_text);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    constexpr std::string_view kKey = "PolarFile1=";
    if (line.compare(0, kKey.size(), kKey) != 0) {
      continue;
    }
    std::string value = line.substr(kKey.size());
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
      value = value.substr(1, value.size() - 2);
    }
    return value;
  }
  return {};
}

std::string BaseName(const std::string& path) {
  const size_t cut = path.find_last_of("/\\");
  return cut == std::string::npos ? path : path.substr(cut + 1);
}

bool ValidAircraftName(const std::string& name) {
  if (name.empty() || name == "." || name == "..") {
    return false;
  }
  // well-formed UTF-8 (no overlong form, surrogate or code point past U+10FFFF), as the server decodes it
  size_t characters = 0;
  for (size_t i = 0; i < name.size();) {
    const auto byte = [&name](size_t at) { return static_cast<unsigned char>(name[at]); };
    const unsigned char c = byte(i);
    uint32_t cp = 0;
    size_t more = 0;
    if (c < 0x80) {
      cp = c;
    } else if (c >= 0xC2 && c <= 0xDF) {
      cp = c & 0x1F;
      more = 1;
    } else if (c >= 0xE0 && c <= 0xEF) {
      cp = c & 0x0F;
      more = 2;
    } else if (c >= 0xF0 && c <= 0xF4) {
      cp = c & 0x07;
      more = 3;
    } else {
      return false;
    }
    if (i + more >= name.size() && more > 0) {
      return false;  // cut short
    }
    for (size_t k = 1; k <= more; ++k) {
      if ((byte(i + k) & 0xC0) != 0x80) {
        return false;
      }
      cp = (cp << 6) | (byte(i + k) & 0x3F);
    }
    if ((more == 2 && cp < 0x800) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) {
      return false;
    }
    // control characters, C0, DEL and C1, and the two folder separators
    if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == '/' || cp == '\\') {
      return false;
    }
    ++characters;
    i += more + 1;
  }
  return characters <= 100;
}

bool LooksLikePolar(const std::string& bytes) {
  std::istringstream in(bytes);
  std::string line;
  while (std::getline(in, line)) {
    const size_t start = line.find_first_not_of(" \t\r");
    if (start == std::string::npos || line[start] == '*') {
      continue;
    }
    line = line.substr(0, line.find("//"));
    std::istringstream fields(line);
    std::string field;
    int count = 0;
    while (std::getline(fields, field, ',')) {
      const size_t a = field.find_first_not_of(" \t\r");
      const size_t b = field.find_last_not_of(" \t\r");
      if (a == std::string::npos) {
        return false;
      }
      const std::string number = field.substr(a, b - a + 1);
      char* end = nullptr;
      std::strtod(number.c_str(), &end);
      if (end != number.c_str() + number.size()) {
        return false;
      }
      ++count;
    }
    return count == 8 || count == 9;  // only the first data line counts, as LK8000 reads it
  }
  return false;
}

bool InsidePrivateFolder(const std::string& path, const std::string& private_dir, bool whole_tree) {
  if (private_dir.empty() || path.size() <= private_dir.size() + 1 || path.compare(0, private_dir.size(), private_dir) != 0 ||
      path[private_dir.size()] != '/') {
    return false;
  }
  return whole_tree || path.find('/', private_dir.size() + 1) == std::string::npos;
}

std::vector<FlightFile> ScanAircraft(const std::string& folder, int64_t now, const PolarReader& read_polar,
                                     const ScanOptions& options) {
  std::vector<FlightFile> profiles;
  const std::string pattern = folder + "/*.acf";  // matched without regard to letter case
  for (lk::filesystem::directory_iterator it(pattern.c_str()); it; ++it) {
    if (options.stopped && options.stopped()) {
      break;
    }
    const std::string name = it.getName();
    if (it.isDirectory() || !IsProfileName(name) || !ValidAircraftName(name)) {
      continue;
    }
    const std::string path = folder + "/" + name;
    struct stat st = {};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || static_cast<uint64_t>(st.st_size) > kMaxAircraftBytes) {
      continue;
    }
    const int64_t mtime = static_cast<int64_t>(st.st_mtime);
    const int64_t age = now - mtime;
    if (age >= 0 && age < kSettleSeconds && mtime > options.closed_through) {
      if (options.young) {
        ++*options.young;
      }
      continue;  // just saved: the run after the save comes 61 s later
    }
    auto bytes = ReadSmall(path);
    if (!bytes) {
      continue;
    }
    FlightFile f;
    f.name = name;
    f.size = bytes->size();
    f.mtime = mtime;
    f.sha256 = Sha256Text(*bytes);
    f.in_memory = true;
    f.bytes = std::move(*bytes);
    profiles.push_back(std::move(f));
  }
  // the newest profiles first, each followed by its polar, within the server's limit per device
  std::sort(profiles.begin(), profiles.end(), [](const FlightFile& a, const FlightFile& b) { return a.mtime > b.mtime; });
  std::vector<FlightFile> out;
  std::set<std::string> names;
  for (auto& profile : profiles) {
    if (out.size() >= kMaxAircraftFiles) {
      break;
    }
    const std::string value = PolarValue(profile.bytes);
    names.insert(profile.name);
    out.push_back(std::move(profile));
    const std::string polar_name = BaseName(value);
    if (value.empty() || !ValidAircraftName(polar_name) || names.count(polar_name) || out.size() >= kMaxAircraftFiles) {
      continue;  // no polar, a name the server would refuse, or already sent for another profile
    }
    auto polar = read_polar ? read_polar(value) : std::nullopt;
    if (!polar || polar->size() > kMaxAircraftBytes || !LooksLikePolar(*polar)) {
      continue;  // not found, or not a polar: the profile goes without it, and the site says so
    }
    FlightFile p;
    p.name = polar_name;
    p.size = polar->size();
    p.mtime = out.back().mtime;
    p.sha256 = Sha256Text(*polar);
    p.in_memory = true;
    p.bytes = std::move(*polar);
    names.insert(polar_name);
    out.push_back(std::move(p));
  }
  return out;
}

const FileKind& AircraftKind() {
  static const FileKind kind{
      "aircraft", kAircraftCheckPath, kAircraftUploadPath, kMaxAircraftBytes, "invalid_aircraft",
      [](const std::string& folder, HashCache&, int64_t now, const ScanOptions& options) {
        return ScanAircraft(folder, now, ReadLkPolar, options);
      },
      true, 300};  // a full account: the normal back-off, so a replaced profile is not blocked for a day
  return kind;
}

std::string AircraftStatePath() {
  return PrivatePath("soarsync-aircraft.txt");
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include "SyncTestSupport.h"

namespace {

// invented values only (aircraft.md, acceptance 9)
const std::string kProfile =
    "### test\r\nAircraftCategory1=0\r\nPolarFile1=\"%LOCAL_PATH%\\\\_Polars\\Test 15m.plr\"\r\nAircraftType1=\"Test 15\"\r\n"
    "AircraftRego1=\"D-0000\"\r\nCompetitionID1=\"T0\"\r\n";
const std::string kPolar = "* invented\r\n325,100,80,-0.6,120,-0.95,160,-1.8,10.5\r\n";

struct Hangar {
  Folder f;
  FakeServer server;
  int64_t clock = kNow;
  std::map<std::string, std::string> polars;  // base name -> bytes, as LK8000's lookup would find them
  FileKind kind = AircraftKind();
  std::vector<std::string> polar_values;      // what the scan asked for

  Hangar() {
    mkdir((f.dir + "/conf").c_str(), 0700);
    polars["Test 15m.plr"] = kPolar;
    kind.scan = [this](const std::string& folder, HashCache&, int64_t now, const ScanOptions& options) {
      return ScanAircraft(folder, now, [this](const std::string& value) -> std::optional<std::string> {
        polar_values.push_back(value);
        auto it = polars.find(BaseName(value));
        return it == polars.end() ? std::nullopt : std::optional<std::string>(it->second);
      }, options);
    };
  }
  void Profile(const std::string& name, const std::string& text, int64_t mtime) {
    const std::string path = f.dir + "/conf/" + name;
    std::ofstream(path, std::ios::binary) << text;
    struct utimbuf times = {static_cast<time_t>(mtime), static_cast<time_t>(mtime)};
    utime(path.c_str(), &times);
  }
  SyncEnv AircraftEnv() {
    SyncEnv env = Env(f, server, &clock);
    env.kind = &kind;
    env.state_path = f.dir + "/aircraft-state.txt";
    env.cache_path.clear();
    env.logger_folder = f.dir + "/conf";
    return env;
  }
  int Calls(const std::string& start) const {
    return static_cast<int>(std::count_if(server.calls.begin(), server.calls.end(),
                                          [&start](const std::string& c) { return c.rfind(start, 0) == 0; }));
  }
};

}  // namespace

TEST_CASE("SoarSync aircraft" * doctest::skip(kSyncTestsOnDevice)) {
  SUBCASE("names: the base name, the polar value, what the server takes") {
    CHECK(BaseName("%LOCAL_PATH%\\\\_Polars\\Test 15m.plr") == "Test 15m.plr");
    CHECK(BaseName("/sdcard/LK8000/_Polars/A.plr") == "A.plr");
    CHECK(BaseName("A.plr") == "A.plr");
    CHECK(PolarValue(kProfile) == "%LOCAL_PATH%\\\\_Polars\\Test 15m.plr");
    CHECK(PolarValue("PolarFile1=B.plr\n") == "B.plr");
    CHECK(PolarValue("AircraftType1=\"x\"\r\n").empty());
    CHECK(ValidAircraftName("Test 15.acf"));
    CHECK(ValidAircraftName(std::string(100, 'a')));
    CHECK(ValidAircraftName("\xc3\xa9" + std::string(99, 'a')));  // 100 characters, 101 bytes
    CHECK_FALSE(ValidAircraftName(std::string(101, 'a')));
    CHECK_FALSE(ValidAircraftName(""));
    CHECK_FALSE(ValidAircraftName(".."));
    CHECK_FALSE(ValidAircraftName("a\tb.acf"));
    CHECK_FALSE(ValidAircraftName("a/b.acf"));
    // the server's rule: well-formed UTF-8, no C1 control (Fable, final check 1)
    CHECK(ValidAircraftName("\xe2\x82\xac.acf"));
    CHECK_FALSE(ValidAircraftName("bad\xff.acf"));
    CHECK_FALSE(ValidAircraftName("cut\xc3"));
    CHECK_FALSE(ValidAircraftName("long\xc0\xaf.acf"));
    CHECK_FALSE(ValidAircraftName("c1\xc2\x85.acf"));
    CHECK_FALSE(ValidAircraftName("sur\xed\xa0\x80.acf"));
    CHECK(PercentEncode("Test 15m.plr") == "Test%2015m.plr");
    CHECK(PercentEncode("\xc3\xa9/%") == "%C3%A9%2F%25");
  }

  SUBCASE("a profile and its polar go by name, byte for byte, once") {
    Hangar h;
    Pair(h.f, kNow - 3600);
    h.Profile("Test 15.acf", kProfile, kNow - 600);
    SyncEnv env = h.AircraftEnv();
    std::string log;
    env.log = [&log](const std::string& line) { log += line + "\n"; };
    SyncReport r = RunSync(env);
    CHECK(r.sent == 2);
    CHECK(h.server.aircraft["Test 15.acf"] == kProfile);
    CHECK(h.server.aircraft["Test 15m.plr"] == kPolar);
    REQUIRE(h.polar_values.size() == 1);
    CHECK(h.polar_values[0] == "%LOCAL_PATH%\\\\_Polars\\Test 15m.plr");  // the value as written, for LK8000's lookup
    const auto& headers = h.server.upload_headers[0];
    CHECK(std::find(headers.begin(), headers.end(), "X-Soar-Name: Test%2015.acf") != headers.end());
    CHECK(std::find(headers.begin(), headers.end(), "Content-Encoding: gzip") == headers.end());
    // no name, hash or line of a file in the log (aircraft.md, On the device 3)
    CHECK(log.find("Test") == std::string::npos);
    CHECK(log.find("D-0000") == std::string::npos);
    CHECK(log.find(FakeServer::Sha256Hex(kProfile)) == std::string::npos);

    h.server.calls.clear();
    h.clock += 600;
    CHECK(RunSync(env).nothing_to_do);
    CHECK(h.server.calls.empty());  // nothing changed: no network
  }

  SUBCASE("a changed profile replaces the one on the site; a just-saved one waits") {
    Hangar h;
    Pair(h.f, kNow - 3600);
    h.Profile("Test 15.acf", kProfile, kNow - 600);
    SyncEnv env = h.AircraftEnv();
    CHECK(RunSync(env).sent == 2);
    const std::string changed = kProfile + "Handicap1=101\r\n";
    h.Profile("Test 15.acf", changed, kNow - 30);  // saved 30 s ago
    CHECK(RunSync(env).nothing_to_do);
    h.clock = kNow + 61;
    const SyncReport r = RunSync(env);
    CHECK(r.sent == 1);
    CHECK(h.server.aircraft["Test 15.acf"] == changed);
    CHECK(h.Calls("aircraft upload Test 15m.plr") == 1);  // the polar did not change: not sent again
  }

  SUBCASE("a file name that is not UTF-8 or has a C1 control is skipped; the others still go") {
    Hangar h;
    Pair(h.f, kNow - 3600);
    h.Profile("Test 15.acf", kProfile, kNow - 600);
    h.Profile("bad\xff.acf", "PolarFile1=\"x.plr\"\r\n", kNow - 600);
    h.Profile("c1\xc2\x85.acf", "PolarFile1=\"x.plr\"\r\n", kNow - 600);
    h.Profile("P.acf", "PolarFile1=\"p\xc2\x85.plr\"\r\n", kNow - 600);
    h.polars["p\xc2\x85.plr"] = kPolar;
    SyncEnv env = h.AircraftEnv();
    const SyncReport r = RunSync(env);
    CHECK(r.stopped_by.empty());
    CHECK(r.sent == 3);  // Test 15.acf, its polar and P.acf without its polar
    CHECK(h.server.aircraft.size() == 3);
  }

  SUBCASE("only a polar goes as a polar: never the link file or another text (Fable, final check 2)") {
    Hangar h;
    Pair(h.f, kNow - 3600);
    const std::string link_text = "{\"refresh_token\":\"" + Token("r", 0) + "\"}";
    h.polars["soarsync-link.json"] = link_text;
    h.polars["notes.plr"] = "* a note\r\nnot, a, polar\r\n";
    h.polars["LS.plr"] = "* shipped\r\n325, 185,  70, -0.51, 115, -0.85, 173, -2.00, 10.5   // BestLD42.5\r\n";
    h.Profile("Link.acf", "PolarFile1=\"" + h.f.dir + "/soarsync-link.json\"\r\n", kNow - 600);
    h.Profile("Notes.acf", "PolarFile1=\"notes.plr\"\r\n", kNow - 600);
    h.Profile("LS.acf", "PolarFile1=\"LS.plr\"\r\n", kNow - 600);
    SyncEnv env = h.AircraftEnv();
    const SyncReport r = RunSync(env);
    CHECK(r.sent == 4);  // three profiles and the one real polar
    CHECK(h.server.aircraft.count("soarsync-link.json") == 0);
    CHECK(h.server.aircraft.count("notes.plr") == 0);
    CHECK(h.server.aircraft.count("LS.plr") == 1);
    for (const auto& [name, bytes] : h.server.aircraft) {
      CHECK(bytes.find(Token("r", 0)) == std::string::npos);
    }
    CHECK(LooksLikePolar(kPolar));
    CHECK(LooksLikePolar("325,100,80,-0.6,120,-0.95,160,-1.8\n"));
    CHECK_FALSE(LooksLikePolar(link_text));
    CHECK_FALSE(LooksLikePolar("1,2,3\n"));
    CHECK_FALSE(LooksLikePolar("* only comments\n"));
    CHECK_FALSE(LooksLikePolar(""));
    // the private folder: on Linux the LK8000 home holds the link next to the _Polars folder
    CHECK(InsidePrivateFolder("/home/lk/LK8000/soarsync-link.json", "/home/lk/LK8000", false));
    CHECK_FALSE(InsidePrivateFolder("/home/lk/LK8000/_Polars/A.plr", "/home/lk/LK8000", false));
    CHECK(InsidePrivateFolder("/data/app/files/x/y.plr", "/data/app/files", true));
    CHECK_FALSE(InsidePrivateFolder("/data/app/filesX/y.plr", "/data/app/files", true));
    CHECK_FALSE(InsidePrivateFolder("/sdcard/LK8000/_Polars/A.plr", "", true));
  }

  SUBCASE("a full account stops aircraft for the normal back-off, not a day (Fable, final check 3)") {
    Hangar h;
    Pair(h.f, kNow - 3600);
    h.Profile("Test 15.acf", kProfile, kNow - 600);
    SyncEnv env = h.AircraftEnv();
    env.upload = [&h](const std::string& url, const std::vector<std::string>& hd, const BodyReader& b,
                      const std::string& t, long s) {
      HttpAnswer a = h.server.Upload()(url, hd, b, t, s);
      a.status = 507;
      return a;
    };
    RunSync(env);
    SyncState state;
    REQUIRE(state.Load(env.state_path));
    CHECK(state.next_run <= kNow + 300 + 30);
    CHECK(state.next_run >= kNow + 300);
  }

  SUBCASE("a polar not found, shared by two profiles, or with a bad name") {
    Hangar h;
    Pair(h.f, kNow - 3600);
    h.Profile("A.acf", kProfile, kNow - 600);
    h.Profile("B.ACF", kProfile, kNow - 500);
    h.Profile("C.acf", "PolarFile1=\"Missing.plr\"\r\n", kNow - 400);
    h.Profile("D.acf", "PolarFile1=\"..\"\r\n", kNow - 300);
    h.Profile("notes.txt", "not a profile", kNow - 300);
    SyncEnv env = h.AircraftEnv();
    const SyncReport r = RunSync(env);
    CHECK(r.sent == 5);  // four profiles and one polar
    CHECK(h.server.aircraft.count("Test 15m.plr") == 1);
    CHECK(h.server.aircraft.count("Missing.plr") == 0);
    CHECK(h.server.aircraft.count("notes.txt") == 0);
    CHECK(h.Calls("aircraft upload Test 15m.plr") == 1);
  }

  SUBCASE("an old flights:write pairing: flights go, aircraft wait quietly for a new pairing") {
    Hangar h;
    h.server.scope = "flights:write";
    Pair(h.f, kNow - 3600);
    h.f.Flight("a.igc", "Aa\r\n", kNow - 600);
    h.Profile("Test 15.acf", kProfile, kNow - 600);
    SyncEnv flights = Env(h.f, h.server, &h.clock);
    SyncEnv aircraft = h.AircraftEnv();
    std::string access;
    flights.access = &access;
    aircraft.access = &access;
    std::vector<SyncReport> r = RunKinds({&flights, &aircraft});
    REQUIRE(r.size() == 2);
    CHECK(r[0].sent == 1);
    CHECK(r[1].scope_refused);
    CHECK(r[1].note == "pair again to send aircraft");
    CHECK(r[1].stopped_by.empty());
    CHECK(h.Calls("token") == 1);  // one refresh for both kinds
    CHECK(h.server.aircraft.empty());

    // no retry loop: later runs ask nothing about aircraft, and new flights still go
    h.server.calls.clear();
    h.f.Flight("b.igc", "Ab\r\n", kNow + 100);
    h.clock = kNow + 3600;
    access.clear();
    r = RunKinds({&flights, &aircraft});
    CHECK(r[0].sent == 1);
    CHECK(r[1].scope_refused);
    CHECK(h.Calls("aircraft") == 0);

    // a new pairing asks files:write and forgets the aircraft state: both go
    std::remove(aircraft.state_path.c_str());
    h.server.scope = "files:write";
    access.clear();
    r = RunKinds({&flights, &aircraft});
    CHECK(r[0].nothing_to_do);
    CHECK(r[1].sent == 2);
    CHECK(h.server.aircraft["Test 15.acf"] == kProfile);
  }

  SUBCASE("refused, busy or full for aircraft never stops flights; a disconnect stops both") {
    for (long status : {503L, 507L, 429L}) {
      Hangar h;
      Pair(h.f, kNow - 3600);
      h.f.Flight("a.igc", "Aa\r\n", kNow - 600);
      h.Profile("Test 15.acf", kProfile, kNow - 600);
      SyncEnv flights = Env(h.f, h.server, &h.clock);
      SyncEnv aircraft = h.AircraftEnv();
      // the aircraft upload answers badly; flights are stored as usual
      aircraft.upload = [&h, status](const std::string& url, const std::vector<std::string>& hd, const BodyReader& b,
                                     const std::string& t, long s) {
        HttpAnswer a = h.server.Upload()(url, hd, b, t, s);
        a.status = status;
        a.retry_after = 120;
        return a;
      };
      std::string access;
      flights.access = &access;
      aircraft.access = &access;
      const std::vector<SyncReport> r = RunKinds({&flights, &aircraft});
      CHECK(r[0].sent == 1);
      CHECK(r[1].failed == 1);
      SyncState flight_state;
      REQUIRE(flight_state.Load(flights.state_path));
      CHECK(flight_state.next_run == 0);  // the flights' own waits are untouched
    }
    Hangar h;
    h.server.token_status = 400;
    h.server.token_error = "invalid_grant";
    Pair(h.f, kNow - 3600);
    h.f.Flight("a.igc", "Aa\r\n", kNow - 600);
    h.Profile("Test 15.acf", kProfile, kNow - 600);
    SyncEnv flights = Env(h.f, h.server, &h.clock);
    SyncEnv aircraft = h.AircraftEnv();
    const std::vector<SyncReport> r = RunKinds({&flights, &aircraft});
    REQUIRE(r.size() == 1);
    CHECK(r[0].disconnected);
  }

  SUBCASE("upgrade: a phone paired with 786b4dfd7 keeps its link and state and keeps sending flights") {
    // the link and state files exactly as LK8000 wrote them at 786b4dfd7 (format unchanged since)
    Hangar h;
    h.server.scope = "flights:write";  // the token of today's pairing
    const std::string link_path = h.f.dir + "/link.txt";
    std::ofstream(link_path, std::ios::binary)
        << "{\"account_name\":\"Pilot\",\"origin\":\"https://soar.example.org\",\"refresh_token\":\"" + Token("r", 0) +
               "\",\"version\":1}";
    const std::string sent_before = "Aflown before the update\r\n";
    h.f.Flight("old.igc", sent_before, kNow - 7200);
    std::ofstream(h.f.dir + "/state.txt", std::ios::binary)
        << "since " << (kNow - 86400) << "\nnext 0\nfull " << (kNow - 86400) << "\n"
        << FakeServer::Sha256Hex(sent_before) << " c 0 0\n";
    h.server.stored.insert(FakeServer::Sha256Hex(sent_before));
    h.f.Flight("new.igc", "Aflown after the update\r\n", kNow - 600);
    h.Profile("Test 15.acf", kProfile, kNow - 600);

    SyncEnv flights = Env(h.f, h.server, &h.clock);
    SyncEnv aircraft = h.AircraftEnv();
    std::string access;
    flights.access = &access;
    aircraft.access = &access;
    const std::vector<SyncReport> r = RunKinds({&flights, &aircraft});
    REQUIRE(r.size() == 2);
    CHECK(r[0].sent == 1);  // the new flight, no new pairing
    CHECK(r[0].known == 0);  // the flight sent before the update is not checked or sent again
    CHECK(h.Calls("upload " + FakeServer::Sha256Hex(sent_before)) == 0);
    CHECK(r[1].note == "pair again to send aircraft");
    // the link is the same account and server, its token rotated as before the update
    auto link = LoadLink(link_path);
    REQUIRE(link.has_value());
    CHECK(link->origin == "https://soar.example.org");
    CHECK(link->account_name == "Pilot");
    CHECK(link->refresh_token == Token("r", 1));
    // the flights' state file still reads as it did, the old entry kept
    SyncState state;
    REQUIRE(state.Load(h.f.dir + "/state.txt"));
    CHECK(state.since == kNow - 86400);
    CHECK(state.Get(FakeServer::Sha256Hex(sent_before)).kind == SyncState::Kind::Confirmed);
    CHECK(state.Serialise().find("scope") == std::string::npos);  // flights were never refused
  }
}
#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
