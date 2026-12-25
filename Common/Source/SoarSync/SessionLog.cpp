/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: session log files, see SessionLog.h.

#include "SessionLog.h"

#ifndef UNICODE

#include <algorithm>
#include <cctype>
#include <ctime>
#include <vector>
#include "externs.h"
#include "LocalPath.h"
#include "utils/filesystem.h"

namespace soarsync {

namespace {

bool Digits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

std::string UtcNow(const char* format) {
  const std::time_t now = std::time(nullptr);
  std::tm tm = {};
  gmtime_r(&now, &tm);
  char text[32];
  std::strftime(text, sizeof(text), format, &tm);
  return text;
}

}  // namespace

std::string SessionLogFolder() {
  TCHAR path[1024];
  LocalPath(path, _T("soarsync-logs"));
  return path;
}

bool IsSessionLogName(std::string_view name) {
  // pairing-20261225-093500.log, revoke-20261225-093500-2.log, sync-20261225-093500.log
  for (std::string_view kind : {"pairing-", "revoke-", "sync-"}) {
    if (name.substr(0, kind.size()) != kind || name.size() < kind.size() + 19) {
      continue;
    }
    std::string_view rest = name.substr(kind.size());
    if (rest.substr(rest.size() - 4) != ".log") {
      return false;
    }
    rest.remove_suffix(4);
    if (!Digits(rest.substr(0, 8)) || rest[8] != '-' || !Digits(rest.substr(9, 6))) {
      return false;
    }
    rest.remove_prefix(15);
    return rest.empty() || (rest[0] == '-' && Digits(rest.substr(1)));
  }
  return false;
}

std::string Scrub(std::string text) {
  // tokens: sst_a_ or sst_r_ and what follows up to a separator
  for (size_t at = text.find("sst_"); at != std::string::npos; at = text.find("sst_", at + 1)) {
    size_t end = at + 4;
    while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) || text[end] == '_' || text[end] == '-')) {
      ++end;
    }
    text.replace(at, end - at, "[token]");
  }
  // user codes: four capital letters, a dash, four capital letters
  for (size_t i = 0; i + 9 <= text.size(); ++i) {
    auto upper = [&](size_t from) {
      return std::all_of(text.begin() + from, text.begin() + from + 4, [](unsigned char c) { return c >= 'A' && c <= 'Z'; });
    };
    if (text[i + 4] == '-' && upper(i) && upper(i + 5)) {
      text.replace(i, 9, "[code]");
    }
  }
  return text;
}

SessionLog::SessionLog(const std::string& folder, std::string_view kind) {
  if (folder.empty()) {
    return;
  }
  lk::filesystem::createDirectory(folder.c_str());

  std::vector<std::string> names;
  const std::string pattern = folder + "/*.log";
  for (lk::filesystem::directory_iterator it(pattern.c_str()); it; ++it) {
    if (!it.isDirectory() && IsSessionLogName(it.getName())) {
      names.emplace_back(it.getName());
    }
  }
  // by the time in the name, which is the creation order even if the clock is wrong later
  std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) {
    return a.substr(a.find('-')) < b.substr(b.find('-'));
  });
  while (names.size() >= kKeptSessionLogs) {
    lk::filesystem::deleteFile((folder + "/" + names.front()).c_str());
    names.erase(names.begin());
  }

  const std::string base = folder + "/" + std::string(kind) + "-" + UtcNow("%Y%m%d-%H%M%S");
  path = base + ".log";
  for (int n = 2; lk::filesystem::exist(path.c_str()) && n < 100; ++n) {
    path = base + "-" + std::to_string(n) + ".log";
  }
  file = std::fopen(path.c_str(), "w");
}

SessionLog::~SessionLog() {
  if (file) {
    std::fclose(file);
  }
}

void SessionLog::Line(std::string_view text) {
  if (!file || written >= kMaxSessionLogBytes) {
    return;
  }
  std::string line = UtcNow("%Y-%m-%dT%H:%M:%SZ ") + Scrub(std::string(text));
  std::replace(line.begin(), line.end(), '\r', ' ');
  if (line.empty() || line.back() != '\n') {
    line += '\n';
  }
  written += line.size();
  if (written >= kMaxSessionLogBytes) {
    line += "[log full]\n";
  }
  std::fwrite(line.data(), 1, line.size(), file);
  std::fflush(file);  // the app may be killed at any time
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <fstream>
#include <sstream>
#include <unistd.h>

// Tests also run when a debug build starts; on a device there is no /tmp, so these skip there.
#if defined(ANDROID) || defined(KOBO)
constexpr bool kOnDevice = true;
#else
constexpr bool kOnDevice = false;
#endif

TEST_CASE("SoarSync session log" * doctest::skip(kOnDevice)) {
  using namespace soarsync;
  CHECK(Scrub("refresh sst_r_abcDEF123-_x done") == "refresh [token] done");
  CHECK(Scrub("code BCDF-GHJK in text, also XBCDF-GHJKX") == "code [code] in text, also X[code]X");
  CHECK(Scrub("TLSv1.3 / TLS_AES_256_GCM_SHA384, verify ok") == "TLSv1.3 / TLS_AES_256_GCM_SHA384, verify ok");
  CHECK(IsSessionLogName("pairing-20261225-093500.log"));
  CHECK(IsSessionLogName("revoke-20261225-093500-2.log"));
  CHECK_FALSE(IsSessionLogName("pairing-2026.log"));
  CHECK_FALSE(IsSessionLogName("notes-20261225-093500.log"));
  CHECK_FALSE(IsSessionLogName("pairing-20261225-093500.txt"));

  char tmpl[] = "/tmp/soarsync-log-XXXXXX";
  REQUIRE(mkdtemp(tmpl) != nullptr);  // never build a string from a null pointer
  const std::string folder = tmpl;
  std::ofstream(folder + "/keep-me.log") << "not ours";
  for (int i = 0; i < 25; ++i) {
    char name[64];
    std::snprintf(name, sizeof(name), "/pairing-20200101-0000%02d.log", i);
    std::ofstream(folder + name) << "old";
  }
  {
    SessionLog log(folder, "pairing");
    REQUIRE(log.IsOpen());
    log.Line("token sst_a_secret and code ZXXG-TZQQ");
  }
  size_t ours = 0;
  bool oldest_gone = true, other_kept = false;
  for (lk::filesystem::directory_iterator it((folder + "/*.log").c_str()); it; ++it) {
    const std::string name = it.getName();
    ours += IsSessionLogName(name) ? 1 : 0;
    oldest_gone = oldest_gone && name != "pairing-20200101-000000.log";
    other_kept = other_kept || name == "keep-me.log";
  }
  CHECK(ours == kKeptSessionLogs);
  CHECK(oldest_gone);
  CHECK(other_kept);
}
#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
