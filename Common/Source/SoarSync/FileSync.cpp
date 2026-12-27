/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, shared by every kind of file: one run (scan, refresh, check, upload, back-off), see
// FileSync.h. The kind gives folder, routes, size cap and the server's refusal code; nothing else differs.

#include "FileSync.h"

#ifndef UNICODE

#include <sys/stat.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <set>
#include <nlohmann/json.hpp>
#include "DevicePairing.h"
#include "FileStream.h"
#include "TokenStore.h"

namespace soarsync {

std::mutex& SyncFilesMutex() {
  static std::mutex files;
  return files;
}

namespace {

constexpr long kUploadTimeoutS = 300;
constexpr long kSmallTimeoutS = 15;
constexpr int kTriesPerFile = 3;
constexpr int kFailuresInARow = 2;  // then the run stops: the server or the network is not well


void Line(SyncEnv& env, const std::string& text) {
  if (env.log) {
    env.log(text);
  }
}

std::string RefreshBody(std::string_view refresh_token) {
  return "grant_type=refresh_token&refresh_token=" + FormEncode(refresh_token) + "&client_id=" + std::string(kClientId);
}

std::vector<std::string> Bearer(const std::string& access) {
  return {"Authorization: Bearer " + access};
}

bool ScopeRefused(int status, const std::string& error) {
  return status == 403 && error == "insufficient_scope";
}

// The run stops quietly for this kind until a new pairing (file-sync.md, Token scope 6): flights never wait for it.
void RefuseScope(const FileKind& kind, SyncState& state, SyncReport& report) {
  state.scope_refused = true;
  report.scope_refused = true;
  report.note = std::string("pair again to send ") + kind.noun;
}

int64_t Clamp(int64_t wait) {
  return std::clamp<int64_t>(wait, 0, kMaxWaitS);
}

enum class Refresh { Ok, Disconnected, Failed };

// A new token pair, saved before the access token is used (the old refresh token is spent).
Refresh RefreshTokens(SyncEnv& env, SyncState& state, int64_t now, std::string& access, SyncReport& report) {
  auto link = LoadLink(env.link_path);
  if (!link) {
    return Refresh::Disconnected;
  }
  const std::string sent = link->refresh_token;
  HttpAnswer a = env.http(env.origin + std::string(kTokenPath), {}, RefreshBody(sent),
                          "application/x-www-form-urlencoded", kSmallTimeoutS);
  if (a.status == 200) {
    auto json = nlohmann::json::parse(a.body, nullptr, false);
    if (json.is_object() && json.contains("access_token") && json["access_token"].is_string() &&
        json.contains("refresh_token") && json["refresh_token"].is_string()) {
      const std::string next_access = json["access_token"].get<std::string>();
      const std::string next_refresh = json["refresh_token"].get<std::string>();
      std::string account = link->account_name;
      if (json.contains("account_name") && json["account_name"].is_string()) {
        account = json["account_name"].get<std::string>();
      }
      if (LooksLikeToken(next_access, "sst_a_") && LooksLikeToken(next_refresh, "sst_r_")) {
        std::lock_guard<std::mutex> lock(SyncFilesMutex());
        if (env.discarded()) {
          report.stopped_by = "the link changed";
          return Refresh::Failed;  // a disconnect or a new pairing came first: the link stays as it left it
        }
        if (!SaveLink(env.link_path, {link->origin, next_refresh, account})) {
          report.stopped_by = "cannot save the new token";
          return Refresh::Failed;
        }
        access = next_access;
        Line(env, "tokens refreshed");
        return Refresh::Ok;
      }
    }
    report.stopped_by = "unexpected answer from the server";
    Line(env, "refresh: unexpected answer");
    return Refresh::Failed;
  }
  const std::string error = LoggableError(a.body);
  if (a.status == 400 && error == "invalid_grant") {
    std::lock_guard<std::mutex> lock(SyncFilesMutex());
    auto current = LoadLink(env.link_path);
    // only the link this run used: never one a new pairing saved meanwhile
    if (current && current->refresh_token == sent && !env.discarded()) {
      ForgetLink(env.link_path);
      std::remove(env.state_path.c_str());
      report.disconnected = true;
      report.stopped_by = "this device is no longer connected";
      Line(env, "refresh refused (invalid_grant): link forgotten");
    }
    return Refresh::Disconnected;
  }
  if (a.status == 429 || a.status == 503) {
    state.next_run = now + Clamp(std::max<int64_t>(a.retry_after, 60)) + now % 31;
  }
  report.stopped_by = a.status == 0 ? "no answer from the server" : "token refresh failed";
  Line(env, "refresh failed: status " + std::to_string(a.status) + (error.empty() ? "" : " " + error) +
                (a.failure.empty() ? "" : ", " + a.failure));
  if (!a.trace.empty()) {
    Line(env, a.trace);
  }
  return Refresh::Failed;
}

void Failed(SyncState& state, const std::string& sha, int64_t now, SyncReport& report) {
  auto e = state.Get(sha);
  e.failures += 1;
  // after 3 failed runs a file is tried once a day
  e.next_try = e.failures >= kTriesPerFile ? now + kMaxWaitS : now;
  state.Set(sha, e);
  report.failed += 1;
}

// The run stops; no automatic run before the server's wait (or at_least), plus a little jitter
// so devices sent away together do not come back together.
void Stop(SyncState& state, const HttpAnswer& a, int64_t now, int64_t at_least, SyncReport& report, const char* why) {
  state.next_run = now + Clamp(std::max<int64_t>(a.retry_after, at_least)) + now % 31;
  report.stopped_by = why;
}

SyncReport RunSyncImpl(SyncEnv& env) {
  SyncReport report;
  const FileKind& kind = *env.kind;
  if (!LoadLink(env.link_path)) {
    report.nothing_to_do = true;
    return report;
  }
  const int64_t start = env.now();
  SyncState state;
  state.Load(env.state_path);
  state.ClampWaits(start);
  // a discarded run leaves the file alone: it may belong to another account now
  const auto save = [&] {
    std::lock_guard<std::mutex> lock(SyncFilesMutex());
    if (!env.discarded()) {
      state.Save(env.state_path);
    }
  };
  if (state.since == 0) {
    // automatic runs send files closed after the device was connected; older ones only by hand.
    // The link file is still the one the pairing wrote: no refresh has rewritten it yet.
    struct stat st = {};
    state.since = stat(env.link_path.c_str(), &st) == 0 ? static_cast<int64_t>(st.st_mtime) : start;
    save();  // before any refresh moves the link file's time
  }
  if (state.full_check == 0) {
    state.full_check = start;  // the first whole check is 90 days after the first run
  }
  if (state.scope_refused) {
    report.scope_refused = true;
    report.nothing_to_do = true;
    report.note = std::string("pair again to send ") + kind.noun;
    return report;  // no network, no retry: a new pairing removes the state file
  }
  if (!env.whole_archive && start < state.next_run) {
    report.stopped_by = "waiting for the server";
    return report;
  }
  // The whole archive, every file checked again: by hand, or by itself every 90 days; on Wi-Fi only.
  const bool wants_archive = env.whole_archive || start - state.full_check >= kFullCheckEveryS;
  const bool archive = wants_archive && env.on_wifi();
  const bool by_hand = archive && env.whole_archive;

  const auto ending = [&] { return env.stopped() || env.discarded(); };
  HashCache cache;
  cache.Load(env.cache_path);
  ScanOptions options;
  options.listed_from = archive ? INT64_MIN : state.since;
  options.stopped = ending;
  options.closed_through = env.closed_through;
  size_t young = 0;
  options.young = &young;
  const std::vector<FlightFile> files = kind.scan(env.logger_folder, cache, start, options);
  report.young = static_cast<int>(young);
  cache.Save(env.cache_path);
  if (ending()) {
    report.stopped_by = "stopped";
    save();
    return report;
  }
  if (archive || kind.named) {
    std::vector<std::string> all;
    for (const auto& f : files) {
      all.push_back(StateKey(kind, f));
    }
    state.KeepOnly(all);  // only a scan of the whole folder knows which files are gone; a named kind scans all
  }

  // pending files; on a whole check the sent ones too, so a file the server lost goes again (rule 8)
  std::vector<FlightFile> pending;
  for (const auto& f : files) {
    const auto e = state.Get(StateKey(kind, f));
    const bool due = archive || e.next_try <= start;
    const bool wanted = e.kind == SyncState::Kind::Pending || (archive && e.kind == SyncState::Kind::Confirmed);
    if (wanted && due) {
      pending.push_back(f);
    }
  }
  if (env.whole_archive && !archive) {
    report.note = std::string("older ") + kind.noun + " wait for Wi-Fi";
    Line(env, std::string("whole archive asked on a metered network: new ") + kind.noun + " only");
  }
  if (pending.empty()) {
    report.nothing_to_do = true;
    if (archive) {
      state.full_check = start;
    }
    save();
    return report;  // nothing pending: no network at all
  }
  std::sort(pending.begin(), pending.end(), [](const FlightFile& a, const FlightFile& b) { return a.mtime > b.mtime; });
  const int total = static_cast<int>(pending.size());
  Line(env, std::to_string(total) + " " + kind.noun + " pending" + (archive ? " (whole archive, every file checked again)" : ""));

  std::string access = env.access ? *env.access : std::string();
  if (access.empty() && RefreshTokens(env, state, start, access, report) != Refresh::Ok) {
    report.left = total;
    if (!report.disconnected) {
      save();  // a forgotten link takes its state with it
    }
    return report;
  }
  if (env.access) {
    *env.access = access;
  }

  // which of them the server lacks, 500 at a time
  std::set<std::string> missing;  // state keys
  for (size_t at = 0; at < pending.size(); at += kMaxCheckHashes) {
    nlohmann::json hashes = nlohmann::json::array();
    for (size_t i = at; i < std::min(pending.size(), at + kMaxCheckHashes); ++i) {
      if (kind.named) {
        hashes.push_back({{"name", pending[i].name}, {"sha256", pending[i].sha256}});
      } else {
        hashes.push_back(pending[i].sha256);
      }
    }
    // names are checked at the scan; a byte that is not UTF-8 is replaced rather than ending the run
    const std::string body =
        nlohmann::json{{kind.named ? "files" : "hashes", hashes}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    HttpAnswer a = env.http(env.origin + std::string(kind.check_path), Bearer(access), body, "application/json", kSmallTimeoutS);
    Line(env, "check " + std::to_string(hashes.size()) + " -> status " + std::to_string(a.status));
    if (a.status == 200) {
      auto json = nlohmann::json::parse(a.body, nullptr, false);
      if (json.is_object() && json.contains("missing") && json["missing"].is_array()) {
        for (const auto& h : json["missing"]) {
          if (!kind.named && h.is_string()) {
            missing.insert(h.get<std::string>());
          } else if (kind.named && h.is_object() && h.contains("name") && h["name"].is_string() && h.contains("sha256") &&
                     h["sha256"].is_string()) {
            FlightFile named;
            named.name = h["name"].get<std::string>();
            named.sha256 = h["sha256"].get<std::string>();
            missing.insert(StateKey(kind, named));
          }
        }
        continue;
      }
    }
    if (ScopeRefused(a.status, ErrorOf(a.body))) {
      RefuseScope(kind, state, report);
    } else if (a.status == 429 || a.status == 503) {
      Stop(state, a, start, 60, report, "the server is busy");
    } else {
      report.stopped_by = a.status == 0 ? "no answer from the server" : "the check failed";
    }
    report.left = total;
    save();
    return report;
  }
  for (const auto& f : pending) {
    if (!missing.count(StateKey(kind, f))) {
      state.Set(StateKey(kind, f), {SyncState::Kind::Confirmed, 0, 0});  // stored or deleted: never asked again
      report.known += 1;
    }
  }

  // uploads, newest first, one at a time
  bool refreshed_again = false;
  int in_a_row = 0;
  int done = report.known;
  for (const FlightFile& f : pending) {
    const std::string key = StateKey(kind, f);
    if (!missing.count(key)) {
      continue;
    }
    const bool stopped_early = !report.stopped_by.empty() || report.scope_refused;
    if (ending() || stopped_early || (!by_hand && env.now() - start > env.budget_s)) {
      report.left += 1;
      continue;
    }
    if (env.progress) {
      env.progress(done, total);
    }
    ++done;  // also the file's number in the log, never its name (file-sync.md, Logs)
    try {
      std::vector<std::string> headers = Bearer(access);
      headers.push_back("X-Soar-Sha256: " + f.sha256);
      if (kind.named) {
        headers.push_back("X-Soar-Name: " + PercentEncode(f.name));
      } else if (auto name = DisplayName(f.name); !name.empty()) {
        headers.push_back("X-Soar-Filename: " + name);
      }
      if (env.gzip_level > 0 && !f.in_memory) {
        headers.push_back("Content-Encoding: gzip");
      }
      const std::string path = env.logger_folder + "/" + f.name;

      HttpAnswer a;
      bool changed = false;
      for (int attempt = 0; attempt < 2; ++attempt) {
        if (f.in_memory) {
          // read at the scan, small: sent as it is, the same bytes on every try
          if (f.bytes.size() > kind.max_bytes) {
            a = HttpAnswer{};
            a.status = 413;
            Line(env, "file " + std::to_string(done) + ": too large, not sent");
            break;
          }
          size_t at = 0;
          const BodyReader reader = [&f, &at](char* buffer, size_t size) {
            const size_t n = std::min(size, f.bytes.size() - at);
            std::memcpy(buffer, f.bytes.data() + at, n);
            at += n;
            return static_cast<long>(n);
          };
          a = env.upload(env.origin + std::string(kind.upload_path), headers, reader, "application/octet-stream", kUploadTimeoutS);
          const std::string error = LoggableError(a.body);
          Line(env, "file " + std::to_string(done) + " (" + std::to_string(f.bytes.size()) + " bytes) -> status " +
                        std::to_string(a.status) + (error.empty() ? "" : " " + error));
        } else {
        // each try reads the file again from the start, 64 KB at a time
        auto stream = std::make_unique<FileStream>(path, env.gzip_level, kind.max_bytes);
        if (stream->TooLarge()) {
          a = HttpAnswer{};
          a.status = 413;
          Line(env, "file " + std::to_string(done) + ": too large, not sent");
          break;
        }
        if (!stream->Opened()) {
          changed = true;
          break;
        }
        const BodyReader reader = [&stream](char* buffer, size_t size) { return stream->Read(buffer, size); };
        a = env.upload(env.origin + std::string(kind.upload_path), headers, reader, "application/octet-stream", kUploadTimeoutS);
        const std::string error = LoggableError(a.body);
        Line(env, "file " + std::to_string(done) + " (" + std::to_string(stream->RawBytes()) + " bytes, " + std::to_string(stream->SentBytes()) +
                      " sent) -> status " + std::to_string(a.status) + (error.empty() ? "" : " " + error));
        // A server may answer before the body has all gone (busy, refused, already there): then nothing can be
        // said of the bytes, and the answer is handled as it is. Only a body sent whole is compared with the hash.
        if (stream->Failed() || (stream->Finished() && !stream->Matches(f.sha256))) {
          changed = true;  // unreadable, or changed since it was hashed: the next scan hashes it again
          break;
        }
        }
        if (a.status == 422 && attempt == 0) {
          continue;  // damaged on the way: once more
        }
        if (a.status == 401 && attempt == 0 && !refreshed_again) {
          refreshed_again = true;
          if (RefreshTokens(env, state, start, access, report) != Refresh::Ok) {
            break;
          }
          headers[0] = "Authorization: Bearer " + access;
          if (env.access) {
            *env.access = access;
          }
          continue;
        }
        break;
      }
      if (changed) {
        report.left += 1;  // gone or changed since it was hashed: the next scan sees it again
        continue;
      }
      if (a.status == 0 && !a.trace.empty()) {
        Line(env, a.trace);
      }
      if (a.status == 0 && ending()) {
        report.left += 1;  // stopped on purpose (take-off, shutdown): not a failure of the file
        continue;
      }
      const std::string error = ErrorOf(a.body);
      if (a.status == 201 || a.status == 200) {
        state.Set(key, {SyncState::Kind::Confirmed, 0, 0});
        (a.status == 201 ? report.sent : report.known) += 1;
        in_a_row = 0;
      } else if ((a.status == 400 && error == kind.refused_code) || a.status == 413 || a.status == 415) {
        state.Set(key, {SyncState::Kind::Rejected, 0, 0});
        report.rejected += 1;
        in_a_row = 0;
      } else if (a.status == 429 || a.status == 503) {
        Failed(state, key, start, report);
        Stop(state, a, start, 60, report, "the server is busy");
      } else if (a.status == 507) {
        Failed(state, key, start, report);
        Stop(state, a, start, kind.full_wait_s, report, "the account or the server is full");
      } else if (report.disconnected) {
        report.left += 1;
      } else if (ScopeRefused(a.status, error)) {
        RefuseScope(kind, state, report);
        report.left += 1;
      } else if (a.status == 401 || a.status == 403) {
        Failed(state, key, start, report);
        if (report.stopped_by.empty()) {
          report.stopped_by = "the server refused this device";
        }
      } else if (a.status >= 500) {
        Failed(state, key, start, report);
        Stop(state, a, start, 300, report, "server error");
      } else {
        Failed(state, key, start, report);
        if (++in_a_row >= kFailuresInARow || a.status == 0) {
          report.stopped_by = a.status == 0 ? "no answer from the server" : "uploads keep failing";
        }
      }
    } catch (const std::bad_alloc&) {
      Failed(state, key, start, report);  // not enough memory for this one: the others still go
      Line(env, "file " + std::to_string(done) + ": not enough memory");
    }
  }
  if (archive && report.left == 0 && report.failed == 0 && report.stopped_by.empty()) {
    state.full_check = start;  // every file checked: the next whole check in 90 days
  }
  if (!report.disconnected) {
    save();
  }
  Line(env, "end: " + std::to_string(report.sent) + " sent, " + std::to_string(report.known) + " already there, " +
                std::to_string(report.rejected) + " refused, " + std::to_string(report.failed) + " failed, " +
                std::to_string(report.left) + " left" + (report.stopped_by.empty() ? "" : "; " + report.stopped_by));
  return report;
}

}  // namespace

std::string StateKey(const FileKind& kind, const FlightFile& file) {
  return kind.named ? Sha256Text(file.name + "\n" + file.sha256) : file.sha256;
}

std::string PercentEncode(std::string_view text) {
  static constexpr char kDigits[] = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : text) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out += '%';
      out.push_back(kDigits[c >> 4]);
      out.push_back(kDigits[c & 0x0F]);
    }
  }
  return out;
}

std::vector<SyncReport> RunKinds(const std::vector<SyncEnv*>& kinds) {
  std::vector<SyncReport> reports;
  for (SyncEnv* env : kinds) {
    if (!env) {
      continue;
    }
    if (!reports.empty() && (reports.back().disconnected || env->stopped() || env->discarded())) {
      break;  // a busy, full or refusing server for one kind never stops the next; these do
    }
    reports.push_back(RunSync(*env));
  }
  return reports;
}

SyncReport RunSync(SyncEnv& env) {
  const FileKind* kind = env.kind;
  if (!kind || !kind->noun || !kind->refused_code || !kind->scan || kind->check_path.empty() || kind->upload_path.empty()) {
    SyncReport report;  // a caller that forgot the kind or part of it: nothing to send, never a crash
    report.stopped_by = "internal error";
    return report;
  }
  try {
    return RunSyncImpl(env);
  } catch (...) {
    SyncReport report;
    report.stopped_by = "internal error";
    return report;
  }
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include "SyncTestSupport.h"

TEST_CASE("SoarSync file sync, flights kind" * doctest::skip(kSyncTestsOnDevice)) {
  SUBCASE("a file goes in pieces, compressed on the fly, and unzips to the same bytes") {
    Folder f;
    std::string text;
    for (int i = 0; i < 20000; ++i) {
      text += "B1101355206343N00006198WA0058700558\r\n";  // 740 KB: many pieces of 64 KB
    }
    f.Flight("big.igc", text, kNow - 600);
    const std::string path = f.dir + "/logger/big.igc";
    for (int level : {0, 1, 6}) {
      FileStream stream(path, level, kMaxFlightBytes);
      REQUIRE(stream.Opened());
      std::string sent;
      char piece[3000];
      for (long n; (n = stream.Read(piece, sizeof(piece))) > 0;) {
        sent.append(piece, static_cast<size_t>(n));
      }
      CHECK((level == 0 ? sent : FakeServer::Inflate(sent)) == text);
      CHECK(stream.Matches(FakeServer::Sha256Hex(text)));
      CHECK(stream.RawBytes() == text.size());
      if (level > 0) {
        CHECK(sent.size() < text.size() / 5);
      }
    }
    FileStream small_cap(path, 6, 1000);
    CHECK(small_cap.TooLarge());
    FileStream missing(f.dir + "/logger/none.igc", 6, kMaxFlightBytes);
    CHECK_FALSE(missing.Opened());
  }

  SUBCASE("a run without a kind refuses at once instead of crashing") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    SyncEnv env = Env(f, server, &clock);
    env.kind = nullptr;
    const SyncReport r = RunSync(env);
    CHECK(r.stopped_by == "internal error");
    CHECK(server.calls.empty());
  }

  SUBCASE("a kind missing its scan, noun or refusal code refuses at once (problem 9)") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    for (int broken = 0; broken < 3; ++broken) {
      FileKind kind = FlightKind();
      if (broken == 0) {
        kind.scan = nullptr;
      } else if (broken == 1) {
        kind.noun = nullptr;
      } else {
        kind.refused_code = nullptr;
      }
      SyncEnv env = Env(f, server, &clock);
      env.kind = &kind;
      const SyncReport r = RunSync(env);
      CHECK(r.stopped_by == "internal error");
      CHECK(server.calls.empty());
    }
  }

  SUBCASE("the session log never holds a file name (problem 7)") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("private-name.igc", "Aa\r\n", kNow - 600);
    f.Flight("private-big.igc", "A" + std::string(100, 'B'), kNow - 500);
    FileKind kind = FlightKind();
    kind.max_bytes = 50;  // the second file is too large: its line is checked too
    SyncEnv env = Env(f, server, &clock);
    env.kind = &kind;
    std::string log;
    env.log = [&log](const std::string& line) { log += line + "\n"; };
    const SyncReport r = RunSync(env);
    CHECK(r.sent == 1);
    CHECK(r.rejected == 1);
    CHECK(log.find("private") == std::string::npos);
    CHECK(log.find("bytes") != std::string::npos);  // the size and the status are still there
  }

  SUBCASE("without a link nothing goes on the network") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    f.Flight("a.igc", "AXXX\r\n", kNow - 3600);
    SyncEnv env = Env(f, server, &clock);
    const SyncReport r = RunSync(env);
    CHECK(r.nothing_to_do);
    CHECK(server.calls.empty());
  }

  SUBCASE("automatic runs send flights closed after pairing, newest first, once") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    f.Flight("before.igc", "Abefore\r\n", kNow - 7200);
    Pair(f, kNow - 3600);
    f.Flight("first.igc", "Afirst\r\n", kNow - 1800);
    f.Flight("second.igc", "Asecond\r\n", kNow - 900);
    SyncEnv env = Env(f, server, &clock);
    SyncReport r = RunSync(env);
    CHECK(r.sent == 2);
    REQUIRE(server.calls.size() == 4);
    CHECK(server.calls[0] == "token");
    CHECK(server.calls[1] == "check");
    CHECK(server.calls[2].rfind("upload ", 0) == 0);
    // the newest first, with its name and gzip
    const auto& h = server.upload_headers[0];
    CHECK(std::find(h.begin(), h.end(), "X-Soar-Filename: second.igc") != h.end());
    CHECK(std::find(h.begin(), h.end(), "Content-Encoding: gzip") != h.end());
    CHECK(std::find(h.begin(), h.end(), "Authorization: Bearer " + Token("a", 1)) != h.end());
    // the rotated refresh token was saved
    CHECK(LoadLink(env.link_path)->refresh_token == Token("r", 1));

    server.calls.clear();
    r = RunSync(env);
    CHECK(r.nothing_to_do);
    CHECK(server.calls.empty());  // nothing pending: no network

    // by hand: the older flight goes too
    env.whole_archive = true;
    r = RunSync(env);
    CHECK(r.sent == 1);
  }

  SUBCASE("a flight the logger closed moments ago goes on the first run (problem 19)") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("just.igc", "Ajust\r\n", kNow - 5);
    SyncEnv env = Env(f, server, &clock);
    SyncReport r = RunSync(env);
    CHECK(r.nothing_to_do);  // nobody said the file is closed: it may still be written
    CHECK(r.young == 1);
    CHECK(server.calls.empty());
    env.closed_through = kNow - 5;  // the logger closed it
    r = RunSync(env);
    CHECK(r.sent == 1);
    CHECK(r.young == 0);
  }

  SUBCASE("a flight the server already has is confirmed without upload") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aknown\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    env.whole_archive = true;
    RunSync(env);
    server.calls.clear();
    // the state file is lost: the check answers that nothing is missing
    std::remove(env.state_path.c_str());
    const SyncReport r = RunSync(env);
    CHECK(r.known == 1);
    CHECK(r.sent == 0);
    CHECK(std::count_if(server.calls.begin(), server.calls.end(),
                        [](const std::string& c) { return c.rfind("upload", 0) == 0; }) == 0);
  }

  SUBCASE("a refused refresh token forgets the link and the state") {
    Folder f;
    FakeServer server;
    server.token_status = 400;
    server.token_error = "invalid_grant";
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    const SyncReport r = RunSync(env);
    CHECK(r.disconnected);
    CHECK_FALSE(LoadLink(env.link_path).has_value());
    CHECK(access(env.state_path.c_str(), F_OK) != 0);
  }

  SUBCASE("a busy server stops the run until Retry-After") {
    Folder f;
    FakeServer server;
    server.upload_status = 503;
    server.retry_after = 120;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    f.Flight("b.igc", "Ab\r\n", kNow - 500);
    SyncEnv env = Env(f, server, &clock);
    SyncReport r = RunSync(env);
    CHECK(r.stopped_by == "the server is busy");
    CHECK(r.failed == 1);
    CHECK(r.left == 1);
    server.calls.clear();
    clock = kNow + 60;
    r = RunSync(env);
    CHECK(server.calls.empty());
    server.upload_status = 0;
    clock = kNow + 121;
    r = RunSync(env);
    CHECK(r.sent == 2);
  }

  SUBCASE("an answer before the body has all gone is handled as the answer") {
    // a real server refuses, or finds a duplicate, after the headers and stops reading
    std::string big;
    for (int i = 0; i < 4000; ++i) {
      big += "B" + std::to_string(100000 + i * 7) + std::to_string(4530000 + i * 13) + "N00700000EA0100001000\r\n";
    }
    Folder f;
    FakeServer server;
    server.answer_early = true;
    server.upload_status = 429;
    server.retry_after = 300;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n" + big, kNow - 600);
    f.Flight("b.igc", "Ab\r\n" + big, kNow - 500);
    SyncEnv env = Env(f, server, &clock);
    SyncReport r = RunSync(env);
    CHECK(r.stopped_by == "the server is busy");  // not mistaken for a changed file
    CHECK(r.failed == 1);
    CHECK(r.left == 1);
    SyncState state;
    REQUIRE(state.Load(env.state_path));
    CHECK(state.next_run >= kNow + 300);  // Retry-After obeyed

    server.upload_status = 200;  // already there, said before reading the body
    clock = kNow + 400;
    r = RunSync(env);
    CHECK(r.known == 2);
    server.calls.clear();
    clock = kNow + 500;
    CHECK(RunSync(env).nothing_to_do);  // confirmed: not offered again
    CHECK(server.calls.empty());
  }

  SUBCASE("a file the server refuses is not sent again") {
    Folder f;
    FakeServer server;
    server.upload_status = 400;
    server.upload_error = "invalid_igc";
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "not igc", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    SyncReport r = RunSync(env);
    CHECK(r.rejected == 1);
    server.calls.clear();
    env.whole_archive = true;
    r = RunSync(env);
    CHECK(r.nothing_to_do);
    CHECK(server.calls.empty());
  }

  SUBCASE("a network failure backs off after three tries") {
    Folder f;
    FakeServer server;
    server.upload_status = 408;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    for (int i = 0; i < 3; ++i) {
      CHECK(RunSync(env).failed == 1);
    }
    server.calls.clear();
    clock = kNow + 3600;
    CHECK(RunSync(env).nothing_to_do);  // waits a day now
    CHECK(server.calls.empty());
    clock = kNow + 86401;
    CHECK(RunSync(env).failed == 1);
  }

  SUBCASE("a discarded run writes neither the link nor the state") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    bool discarded = false;
    env.discarded = [&discarded] { return discarded; };
    // the pilot disconnects while the refresh is on its way
    env.http = [&](const std::string& url, const std::vector<std::string>& h, const std::string& b,
                   const std::string& t, long s) {
      discarded = true;
      std::remove(env.link_path.c_str());
      std::remove(env.state_path.c_str());
      return server.Call()(url, h, b, t, s);
    };
    const SyncReport r = RunSync(env);
    CHECK(r.sent == 0);
    CHECK_FALSE(LoadLink(env.link_path).has_value());
    CHECK(access(env.state_path.c_str(), F_OK) != 0);
  }

  SUBCASE("a stopped run keeps what it learnt") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    f.Flight("b.igc", "Ab\r\n", kNow - 500);
    SyncEnv env = Env(f, server, &clock);
    int uploads = 0;
    env.stopped = [&uploads] { return uploads >= 1; };  // take-off after the first upload
    env.upload = [&](const std::string& url, const std::vector<std::string>& h, const BodyReader& b,
                     const std::string& t, long s) {
      ++uploads;
      return server.Upload()(url, h, b, t, s);
    };
    SyncReport r = RunSync(env);
    CHECK(r.sent == 1);
    CHECK(r.left == 1);
    env.stopped = [] { return false; };
    server.calls.clear();
    r = RunSync(env);
    CHECK(r.sent == 1);  // only the other one
  }

  SUBCASE("a server error stops the run, server text is not logged, waits are bounded") {
    Folder f;
    FakeServer server;
    server.upload_status = 500;
    server.upload_error = "secret\nforged line";
    server.retry_after = 99999999;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    f.Flight("b.igc", "Ab\r\n", kNow - 500);
    SyncEnv env = Env(f, server, &clock);
    std::string log;
    env.log = [&log](const std::string& line) { log += line + "\n"; };
    SyncReport r = RunSync(env);
    CHECK(r.failed == 1);
    CHECK(r.left == 1);
    CHECK(log.find("secret") == std::string::npos);
    CHECK(log.find("status 500 other") != std::string::npos);
    SyncState state;
    REQUIRE(state.Load(env.state_path));
    CHECK(state.next_run <= kNow + kMaxWaitS + 30);
  }

  SUBCASE("tokens of the wrong shape are not stored") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    env.http = [&](const std::string& url, const std::vector<std::string>& h, const std::string& b,
                   const std::string& t, long s) {
      HttpAnswer a = server.Call()(url, h, b, t, s);
      if (url.find(kTokenPath) != std::string::npos) {
        a.body = nlohmann::json{{"access_token", "sst_a_x\r\nX-Evil: 1"}, {"refresh_token", "short"}}.dump();
      }
      return a;
    };
    const SyncReport r = RunSync(env);
    CHECK(r.sent == 0);
    CHECK(LoadLink(env.link_path)->refresh_token == Token("r", 0));
  }

  SUBCASE("the whole archive goes only on Wi-Fi; on mobile data the new flights still go") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    f.Flight("old.igc", "Aold\r\n", kNow - 7200);
    Pair(f, kNow - 3600);
    f.Flight("new.igc", "Anew\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    bool wifi = false;
    env.on_wifi = [&wifi] { return wifi; };
    env.whole_archive = true;
    SyncReport r = RunSync(env);
    CHECK(r.sent == 1);
    CHECK(r.note == "older flights wait for Wi-Fi");
    CHECK(r.stopped_by.empty());
    wifi = true;
    r = RunSync(env);
    CHECK(r.sent == 1);  // the old one, now
    CHECK(r.known == 1);  // the new one checked again
    CHECK(r.stopped_by.empty());
  }

  SUBCASE("every 90 days, on Wi-Fi, a file the server lost is sent again") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    bool wifi = false;
    env.on_wifi = [&wifi] { return wifi; };
    CHECK(RunSync(env).sent == 1);
    server.stored.clear();  // the server lost it
    server.calls.clear();
    clock = kNow + kFullCheckEveryS + 10;
    CHECK(RunSync(env).nothing_to_do);  // on mobile data: no whole check
    CHECK(server.calls.empty());
    wifi = true;
    CHECK(RunSync(env).sent == 1);
    server.calls.clear();
    clock += 3600;
    CHECK(RunSync(env).nothing_to_do);  // the next whole check is 90 days later
    CHECK(server.calls.empty());
  }

  SUBCASE("a file changed after it was hashed is not stored as it was") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    env.upload = [&](const std::string& url, const std::vector<std::string>& h, const BodyReader& b,
                     const std::string& t, long s) {
      f.Flight("a.igc", "Achanged\r\n", kNow - 600);  // rewritten while it goes
      return server.Upload()(url, h, b, t, s);
    };
    const SyncReport r = RunSync(env);
    CHECK(r.sent == 0);
    CHECK(r.left == 1);
    CHECK(server.stored.empty());
  }

  SUBCASE("an automatic run hashes only files recorded after pairing") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    f.Flight("old.igc", "Aold\r\n", kNow - 7200);
    Pair(f, kNow - 3600);
    SyncEnv env = Env(f, server, &clock);
    CHECK(RunSync(env).nothing_to_do);
    HashCache cache;
    cache.Load(env.cache_path);
    CHECK(cache.Size() == 0);
  }
}
#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
