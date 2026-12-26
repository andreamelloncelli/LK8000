/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: sending the logger's flights, see FlightSync.h.

#include "FlightSync.h"

#ifndef UNICODE

#include <sys/stat.h>
#include <zlib.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <sstream>
#include <nlohmann/json.hpp>
#include "DevicePairing.h"
#include "FlightIndex.h"
#include "Jobs.h"
#include "SessionLog.h"
#include "TokenStore.h"
#include "Tracking/http_session.h"
#include "utils/hmac_sha2.h"
#include "../../Header/Defines.h"
#include "LocalPath.h"
#ifdef ANDROID
#include "Android/NetUtil.h"
#include "Java/Global.hxx"
#endif

namespace soarsync {

namespace {

constexpr long kUploadTimeoutS = 300;
constexpr long kSmallTimeoutS = 15;
constexpr int kTriesPerFile = 3;
constexpr int kFailuresInARow = 2;  // then the run stops: the server or the network is not well

// Every change to the link file or the sync state, by a job or by the panel, happens under this lock.
std::mutex files_mutex;

const char* KindCode(SyncState::Kind k) {
  return k == SyncState::Kind::Confirmed ? "c" : k == SyncState::Kind::Rejected ? "r" : "p";
}

void Line(SyncEnv& env, const std::string& text) {
  if (env.log) {
    env.log(text);
  }
}

bool IsAsciiAlnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// The shape Soar Studio issues: the prefix and 43 base64url characters. Anything else is not
// stored, not sent in a header, and cannot slip past the log scrubber.
bool LooksLikeToken(const std::string& token, std::string_view prefix) {
  if (token.size() != prefix.size() + 43 || token.compare(0, prefix.size(), prefix) != 0) {
    return false;
  }
  return std::all_of(token.begin() + prefix.size(), token.end(),
                     [](char c) { return IsAsciiAlnum(c) || c == '-' || c == '_'; });
}

constexpr size_t kPiece = 64 * 1024;

// A file sent piece by piece (64 KB), compressed on the fly when `level` > 0, hashed as it is read. Memory: two
// buffers and the deflate state, whatever the file's size. Its `Reader` is what the transport pulls from.
class FileStream {
 public:
  FileStream(const std::string& path, int level, uint64_t cap) : cap(cap), zip(level > 0) {
    struct stat st = {};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
      return;
    }
    if (static_cast<uint64_t>(st.st_size) > cap) {
      too_large = true;
      return;
    }
    file = std::fopen(path.c_str(), "rb");
    if (file && zip) {
      // 16 + 13: a gzip header and an 8 KB window; memLevel 6 keeps memory small on e-readers
      zip_ready = deflateInit2(&z, level, Z_DEFLATED, 16 + 13, 6, Z_DEFAULT_STRATEGY) == Z_OK;
      if (!zip_ready) {
        std::fclose(file);
        file = nullptr;
      }
    }
    sha256_init(&ctx);
  }
  ~FileStream() {
    if (zip_ready) {
      deflateEnd(&z);
    }
    if (file) {
      std::fclose(file);
    }
  }
  FileStream(const FileStream&) = delete;
  FileStream& operator=(const FileStream&) = delete;

  bool Opened() const { return file != nullptr; }
  bool TooLarge() const { return too_large; }
  uint64_t RawBytes() const { return raw; }
  uint64_t SentBytes() const { return sent; }
  // The whole file was read and sent; only then can its bytes be compared with the hash.
  bool Finished() const { return done && !failed; }
  // Reading failed (a read error, or the file grew past the cap while it went).
  bool Failed() const { return failed; }
  // Whether the whole file went and its bytes are the ones hashed before: false when it changed meanwhile.
  bool Matches(const std::string& sha256) {
    if (!done || failed) {
      return false;
    }
    unsigned char digest[SHA256_DIGEST_SIZE];
    sha256_final(&ctx, digest);
    return ToHex(digest, SHA256_DIGEST_SIZE) == sha256;
  }

  long Read(char* buffer, size_t size) {
    while (out_pos == out_len) {
      if (done) {
        return 0;
      }
      if (!Refill()) {
        failed = true;
        return -1;
      }
    }
    const size_t n = std::min(size, out_len - out_pos);
    std::memcpy(buffer, out + out_pos, n);
    out_pos += n;
    sent += n;
    return static_cast<long>(n);
  }

 private:
  // Reads the next piece of the file and, when compressing, deflates it; false on a read error or a file that grew
  // past the cap.
  bool Refill() {
    out_pos = out_len = 0;
    if (!zip) {
      const size_t n = std::fread(in, 1, kPiece, file);
      if (n == 0) {
        done = true;
        return !std::ferror(file);
      }
      if (!Take(n)) {
        return false;
      }
      std::memcpy(out, in, n);
      out_len = n;
      return true;
    }
    if (z.avail_in == 0 && !in_end) {
      const size_t n = std::fread(in, 1, kPiece, file);
      if (std::ferror(file) || (n > 0 && !Take(n))) {
        return false;
      }
      in_end = n == 0 || std::feof(file);
      z.next_in = in;
      z.avail_in = static_cast<uInt>(n);
    }
    z.next_out = out;
    z.avail_out = static_cast<uInt>(kPiece);
    const int result = deflate(&z, in_end ? Z_FINISH : Z_NO_FLUSH);
    if (result == Z_STREAM_ERROR) {
      return false;
    }
    out_len = kPiece - z.avail_out;
    done = result == Z_STREAM_END;
    return true;
  }

  bool Take(size_t n) {
    raw += n;
    if (raw > cap) {
      return false;
    }
    sha256_update(&ctx, in, static_cast<unsigned int>(n));
    return true;
  }

  const uint64_t cap;
  const bool zip;
  std::FILE* file = nullptr;
  bool too_large = false;
  bool zip_ready = false;
  z_stream z = {};
  sha256_ctx ctx = {};
  unsigned char in[kPiece];
  unsigned char out[kPiece];
  size_t out_pos = 0;
  size_t out_len = 0;
  bool in_end = false;
  bool done = false;
  bool failed = false;
  uint64_t raw = 0;
  uint64_t sent = 0;
};

std::string ErrorOf(const std::string& body) {
  auto json = nlohmann::json::parse(body, nullptr, false);
  if (json.is_object() && json.contains("error") && json["error"].is_string()) {
    return json["error"].get<std::string>();
  }
  return {};
}

std::string RefreshBody(std::string_view refresh_token) {
  return "grant_type=refresh_token&refresh_token=" + FormEncode(refresh_token) + "&client_id=" + std::string(kClientId);
}

std::vector<std::string> Bearer(const std::string& access) {
  return {"Authorization: Bearer " + access};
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
        std::lock_guard<std::mutex> lock(files_mutex);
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
    std::lock_guard<std::mutex> lock(files_mutex);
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
    std::lock_guard<std::mutex> lock(files_mutex);
    if (!env.discarded()) {
      state.Save(env.state_path);
    }
  };
  if (state.since == 0) {
    // automatic runs send flights closed after the device was connected; older ones only by hand.
    // The link file is still the one the pairing wrote: no refresh has rewritten it yet.
    struct stat st = {};
    state.since = stat(env.link_path.c_str(), &st) == 0 ? static_cast<int64_t>(st.st_mtime) : start;
    save();  // before any refresh moves the link file's time
  }
  if (state.full_check == 0) {
    state.full_check = start;  // the first whole check is 90 days after the first run
  }
  if (!env.whole_archive && start < state.next_run) {
    report.stopped_by = "waiting for the server";
    return report;
  }
  // The whole archive, every file checked again: by hand, or by itself every 90 days; on Wi-Fi only.
  // By itself it never sends an older flight for the first time: only the pilot asks for that (rule 6).
  const bool wants_archive = env.whole_archive || start - state.full_check >= kFullCheckEveryS;
  const bool archive = wants_archive && env.on_wifi();
  const bool by_hand = archive && env.whole_archive;

  const auto ending = [&] { return env.stopped() || env.discarded(); };
  HashCache cache;
  cache.Load(env.cache_path);
  ScanOptions options;
  options.listed_from = archive ? INT64_MIN : state.since;
  options.stopped = ending;
  const std::vector<FlightFile> files = ScanFlights(env.logger_folder, cache, start, nullptr, options);
  cache.Save(env.cache_path);
  if (ending()) {
    report.stopped_by = "stopped";
    save();
    return report;
  }
  if (archive) {
    std::vector<std::string> all;
    for (const auto& f : files) {
      all.push_back(f.sha256);
    }
    state.KeepOnly(all);  // only a scan of the whole folder knows which files are gone
  }

  // pending files; on a whole check the sent ones too, so a file the server lost goes again (rule 8)
  const auto is_new = [&state](const FlightFile& f) {
    return f.mtime >= state.since && state.Get(f.sha256).kind == SyncState::Kind::Pending;
  };
  std::vector<FlightFile> pending;
  int waiting = 0;  // wanted, but failed too often to be tried now
  for (const auto& f : files) {
    const auto e = state.Get(f.sha256);
    const bool wanted = is_new(f) || (archive && e.kind == SyncState::Kind::Confirmed) ||
                        (by_hand && e.kind == SyncState::Kind::Pending);
    if (!wanted) {
      continue;
    }
    if (by_hand || e.next_try <= start) {
      pending.push_back(f);
    } else {
      ++waiting;
    }
  }
  // every file had its turn: the next whole check in 90 days, or in a day while some file still fails
  const auto whole_check_done = [&](bool all_well) {
    state.full_check = all_well ? start : start - kFullCheckEveryS + kMaxWaitS;
  };
  if (env.whole_archive && !archive) {
    report.note = "older flights wait for Wi-Fi";
    Line(env, "whole archive asked on a metered network: new flights only");
  }
  if (pending.empty()) {
    report.nothing_to_do = true;
    if (archive) {
      whole_check_done(waiting == 0);
    }
    save();
    return report;  // nothing pending: no network at all
  }
  std::sort(pending.begin(), pending.end(), [](const FlightFile& a, const FlightFile& b) { return a.mtime > b.mtime; });
  const int total = static_cast<int>(pending.size());
  Line(env, std::to_string(total) + " flights pending" + (archive ? " (whole archive, every file checked again)" : ""));

  std::string access;
  if (RefreshTokens(env, state, start, access, report) != Refresh::Ok) {
    report.left = total;
    if (!report.disconnected) {
      save();  // a forgotten link takes its state with it
    }
    return report;
  }

  // which of them the server lacks, 500 at a time
  std::set<std::string> missing;
  for (size_t at = 0; at < pending.size(); at += kMaxCheckHashes) {
    nlohmann::json hashes = nlohmann::json::array();
    for (size_t i = at; i < std::min(pending.size(), at + kMaxCheckHashes); ++i) {
      hashes.push_back(pending[i].sha256);
    }
    const std::string body = nlohmann::json{{"hashes", hashes}}.dump();
    HttpAnswer a = env.http(env.origin + std::string(kCheckPath), Bearer(access), body, "application/json", kSmallTimeoutS);
    Line(env, "check " + std::to_string(hashes.size()) + " -> status " + std::to_string(a.status));
    if (a.status == 200) {
      auto json = nlohmann::json::parse(a.body, nullptr, false);
      if (json.is_object() && json.contains("missing") && json["missing"].is_array()) {
        for (const auto& h : json["missing"]) {
          if (h.is_string()) {
            missing.insert(h.get<std::string>());
          }
        }
        continue;
      }
    }
    if (a.status == 429 || a.status == 503) {
      Stop(state, a, start, 60, report, "the server is busy");
    } else {
      report.stopped_by = a.status == 0 ? "no answer from the server" : "the check failed";
    }
    report.left = total;
    save();
    return report;
  }
  for (const auto& f : pending) {
    if (!missing.count(f.sha256)) {
      state.Set(f.sha256, {SyncState::Kind::Confirmed, 0, 0});  // stored or deleted: never asked again
      report.known += 1;
    }
  }

  // uploads, newest first, one at a time
  bool refreshed_again = false;
  int in_a_row = 0;
  int done = report.known;
  for (const FlightFile& f : pending) {
    if (!missing.count(f.sha256)) {
      continue;
    }
    const bool stopped_early = !report.stopped_by.empty();
    if (ending() || stopped_early || (!by_hand && env.now() - start > env.budget_s)) {
      report.left += 1;
      continue;
    }
    // asked again before each file: the phone may have left the Wi-Fi since the run started
    if (archive && !is_new(f) && !env.on_wifi()) {
      report.left += 1;
      if (report.note.empty()) {
        report.note = "older flights wait for Wi-Fi";
        Line(env, "the network is metered now: new flights only");
      }
      continue;
    }
    if (env.progress) {
      env.progress(done, total);
    }
    ++done;
    try {
      std::vector<std::string> headers = Bearer(access);
      headers.push_back("X-Soar-Sha256: " + f.sha256);
      if (auto name = DisplayName(f.name); !name.empty()) {
        headers.push_back("X-Soar-Filename: " + name);
      }
      if (env.gzip_level > 0) {
        headers.push_back("Content-Encoding: gzip");
      }
      const std::string path = env.logger_folder + "/" + f.name;

      HttpAnswer a;
      bool changed = false;
      for (int attempt = 0; attempt < 2; ++attempt) {
        // each try reads the file again from the start, 64 KB at a time
        auto stream = std::make_unique<FileStream>(path, env.gzip_level, kMaxFlightBytes);
        if (stream->TooLarge()) {
          a = HttpAnswer{};
          a.status = 413;
          Line(env, f.name + ": too large, not sent");
          break;
        }
        if (!stream->Opened()) {
          changed = true;
          break;
        }
        const BodyReader reader = [&stream](char* buffer, size_t size) { return stream->Read(buffer, size); };
        a = env.upload(env.origin + std::string(kUploadPath), headers, reader, "application/octet-stream", kUploadTimeoutS);
        const std::string error = LoggableError(a.body);
        Line(env, f.name + " (" + std::to_string(stream->RawBytes()) + " bytes, " + std::to_string(stream->SentBytes()) +
                      " sent) -> status " + std::to_string(a.status) + (error.empty() ? "" : " " + error));
        // A server may answer before the body has all gone (busy, refused, already there): then nothing can be
        // said of the bytes, and the answer is handled as it is. Only a body sent whole is compared with the hash.
        if (stream->Failed() || (stream->Finished() && !stream->Matches(f.sha256))) {
          changed = true;  // unreadable, or changed since it was hashed: the next scan hashes it again
          break;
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
        state.Set(f.sha256, {SyncState::Kind::Confirmed, 0, 0});
        (a.status == 201 ? report.sent : report.known) += 1;
        in_a_row = 0;
      } else if ((a.status == 400 && error == "invalid_igc") || a.status == 413 || a.status == 415) {
        state.Set(f.sha256, {SyncState::Kind::Rejected, 0, 0});
        report.rejected += 1;
        in_a_row = 0;
      } else if (a.status == 429 || a.status == 503) {
        Failed(state, f.sha256, start, report);
        Stop(state, a, start, 60, report, "the server is busy");
      } else if (a.status == 507) {
        Failed(state, f.sha256, start, report);
        Stop(state, a, start, kMaxWaitS, report, "the account or the server is full");
      } else if (report.disconnected) {
        report.left += 1;
      } else if (a.status == 401 || a.status == 403) {
        Failed(state, f.sha256, start, report);
        if (report.stopped_by.empty()) {
          report.stopped_by = "the server refused this device";
        }
      } else if (a.status >= 500) {
        Failed(state, f.sha256, start, report);
        Stop(state, a, start, 300, report, "server error");
      } else {
        Failed(state, f.sha256, start, report);
        if (++in_a_row >= kFailuresInARow || a.status == 0) {
          report.stopped_by = a.status == 0 ? "no answer from the server" : "uploads keep failing";
        }
      }
    } catch (const std::bad_alloc&) {
      Failed(state, f.sha256, start, report);  // not enough memory for this one: the others still go
      Line(env, f.name + ": not enough memory");
    }
  }
  if (archive && report.left == 0 && report.stopped_by.empty()) {
    whole_check_done(report.failed == 0 && waiting == 0);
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

StrictCalls StrictTransport(const std::atomic<bool>* abort) {
  auto http = std::make_shared<http_session>();  // one handle: the connection is kept between calls
  http->set_strict(true);
  http->set_abort_flag(abort);
  const auto answer = [http]() {
    HttpAnswer a;
    a.status = http->status();
    a.retry_after = http->retry_after();
    a.failure = http->failure();
    a.trace = http->trace();
    http->set_headers({});  // the token leaves the session with the call
    return a;
  };
  StrictCalls calls;
  calls.http = [http, abort, answer](const std::string& url, const std::vector<std::string>& headers, const std::string& body,
                                     const std::string& content_type, long timeout_s) {
    if (abort && abort->load()) {
      return HttpAnswer{};
    }
    http->set_headers(headers);
    http->set_timeout(timeout_s);
    std::string text = http->post(url, body, content_type);
    HttpAnswer a = answer();
    a.body = std::move(text);
    return a;
  };
  calls.upload = [http, abort, answer](const std::string& url, const std::vector<std::string>& headers, const BodyReader& body,
                                       const std::string& content_type, long timeout_s) {
    if (abort && abort->load()) {
      return HttpAnswer{};
    }
    http->set_headers(headers);
    http->set_timeout(timeout_s);
    std::string text = http->post_stream(url, body, content_type);
    HttpAnswer a = answer();
    a.body = std::move(text);
    return a;
  };
  return calls;
}

void SyncState::Parse(const std::string& text) {
  entries.clear();
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream fields(line);
    std::string first;
    fields >> first;
    if (first == "since") {
      fields >> since;
    } else if (first == "next") {
      fields >> next_run;
    } else if (first == "full") {
      fields >> full_check;
    } else if (first.size() == 64) {
      std::string kind;
      Entry e;
      if (fields >> kind >> e.failures >> e.next_try) {
        e.kind = kind == "c" ? Kind::Confirmed : kind == "r" ? Kind::Rejected : Kind::Pending;
        entries[first] = e;
      }
    }
  }
}

std::string SyncState::Serialise() const {
  std::ostringstream out;
  out << "since " << since << "\nnext " << next_run << "\nfull " << full_check << "\n";
  for (const auto& [sha, e] : entries) {
    out << sha << ' ' << KindCode(e.kind) << ' ' << e.failures << ' ' << e.next_try << '\n';
  }
  return out.str();
}

bool SyncState::Load(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    return false;
  }
  std::stringstream text;
  text << in.rdbuf();
  Parse(text.str());
  return true;
}

bool SyncState::Save(const std::string& path) const {
  if (path.empty()) {
    return false;
  }
  const std::string tmp = path + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    out << Serialise();
    if (!out) {
      return false;
    }
  }
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

SyncState::Entry SyncState::Get(const std::string& sha256) const {
  auto it = entries.find(sha256);
  return it == entries.end() ? Entry{} : it->second;
}

void SyncState::KeepOnly(const std::vector<std::string>& hashes) {
  std::set<std::string> keep(hashes.begin(), hashes.end());
  for (auto it = entries.begin(); it != entries.end();) {
    it = keep.count(it->first) ? std::next(it) : entries.erase(it);
  }
}

void SyncState::ClampWaits(int64_t now) {
  full_check = std::min(full_check, now);  // a check done under a clock far ahead must not block the next one
  next_run = std::min(next_run, now + kMaxWaitS);
  for (auto& [sha, e] : entries) {
    e.next_try = std::min(e.next_try, now + kMaxWaitS);
  }
}

std::string DisplayName(std::string_view name) {
  if (name.empty() || name.size() > 100) {
    return {};
  }
  for (char c : name) {
    if (!(IsAsciiAlnum(c) || c == '.' || c == '_' || c == ' ' || c == '-')) {
      return {};
    }
  }
  return std::string(name);
}

std::string LoggableError(const std::string& body) {
  static const std::set<std::string> known = {
      "invalid_igc", "too_large", "unsupported", "hash_mismatch", "invalid", "invalid_token",
      "insufficient_scope", "rate_limited", "busy", "timeout", "quota_exceeded", "storage_full",
      "sync_unavailable", "invalid_grant", "invalid_request", "invalid_client", "slow_down"};
  const std::string error = ErrorOf(body);
  if (error.empty()) {
    return {};
  }
  return known.count(error) ? error : "other";  // server text never reaches the log as such
}

SyncReport RunSync(SyncEnv& env) {
  try {
    return RunSyncImpl(env);
  } catch (...) {
    SyncReport report;
    report.stopped_by = "internal error";
    return report;
  }
}

// ---- the background job and its scheduling ----
//
// Requests: 60 s after start (RequestSync, earliest wins) and 75 s after the logger closes a file
// (RequestSyncAfterLanding, latest wins, so a file closed later is never left out). A request waits
// while `hold` is true; a run that is going when the glider takes off (or the logger starts) is
// stopped, keeps what it learnt, and its request comes back for after the landing.

namespace {

std::mutex status_mutex;
std::string status_text;

void SetStatus(std::string text) {
  std::lock_guard<std::mutex> lock(status_mutex);
  status_text = std::move(text);
}

std::string Describe(const SyncReport& r) {
  if (r.disconnected) {
    return "Soar Studio: this device is no longer connected";
  }
  if (r.nothing_to_do && r.stopped_by.empty()) {
    return "Flights: nothing new to send";
  }
  std::string text = "Flights: " + std::to_string(r.sent) + " sent";
  if (r.known) {
    text += ", " + std::to_string(r.known) + " already there";
  }
  if (r.rejected) {
    text += ", " + std::to_string(r.rejected) + " not accepted";
  }
  if (r.failed + r.left) {
    text += ", " + std::to_string(r.failed + r.left) + " later";
  }
  if (!r.stopped_by.empty() || !r.note.empty()) {
    text += " (" + (r.stopped_by.empty() ? r.note : r.stopped_by) + ")";
  }
  return text;
}

class FlightSyncJob final : public Job {
 public:
  explicit FlightSyncJob(bool whole) : Job("SoarSyncFlights"), whole_archive(whole) {}
  // shutdown or take-off: ends soon, keeps what it learnt
  void Cancel() override { stop.store(true); }
  // the link changed: ends soon, writes nothing more
  void Discard() {
    discard.store(true);
    stop.store(true);
  }
  bool WholeArchive() const { return whole_archive; }

 protected:
  void Work() override {
    auto link = LoadLink(LinkPath());
    if (!link) {
      return;
    }
    SetStatus("Flights: looking for new flights...");
    std::unique_ptr<SessionLog> log;  // opened at the first line: a run with nothing to send leaves no file
    const std::string first = "LK8000 " LKVERSION "." LKRELEASE ", server " + link->origin;
    TCHAR folder[MAX_PATH];
    LocalPath(folder, _T(LKD_LOGS));
    SyncEnv env;
    env.origin = link->origin;
    env.link_path = LinkPath();
    env.state_path = SyncStatePath();
    env.cache_path = PrivatePath("soarsync-hashes.txt");
    env.logger_folder = folder;
    const StrictCalls calls = StrictTransport(&stop);
    env.http = calls.http;
    env.upload = calls.upload;
#ifdef ANDROID
    // unknown counts as metered: the whole archive waits for a network known not to be
    env.on_wifi = [] { return NetUtil::isMetered(Java::GetEnv()) == 0; };
#endif
    env.now = [] { return static_cast<int64_t>(time(nullptr)); };
    env.stopped = [this] { return stop.load(); };
    env.discarded = [this] { return discard.load(); };
    env.log = [&log, &first](const std::string& text) {
      if (!log) {
        log = std::make_unique<SessionLog>(SessionLogFolder(), "sync");
        log->Line(first + ", transport: " + http_session::transport_info());
      }
      log->Line(text);
    };
    env.progress = [](int done, int total) {
      SetStatus("Flights: sending " + std::to_string(done + 1) + " of " + std::to_string(total) + "...");
    };
#ifdef KOBO
    env.gzip_level = 1;
#else
    env.gzip_level = 6;
#endif
    env.whole_archive = whole_archive;
    const SyncReport report = RunSync(env);
    if (!discard.load()) {
      SetStatus(stop.load() ? "Flights: paused, the rest after landing" : Describe(report));
    }
  }

 private:
  const bool whole_archive;
  std::atomic<bool> stop{false};
  std::atomic<bool> discard{false};
};

constexpr const char* kWaitingText = "Flights: waiting until landed and the logger stops";
std::atomic<int64_t> start_at{0};    // 0: none; the earliest wins
std::atomic<int64_t> landing_at{0};  // 0: none; the latest wins
std::atomic<bool> requested_whole{false};
std::shared_ptr<FlightSyncJob> running;  // UI thread only

bool Due(const std::atomic<int64_t>& at, int64_t now) {
  const int64_t t = at.load();
  return t != 0 && t <= now;
}

// Takes a due request; a newer request that arrives meanwhile is kept.
bool Take(std::atomic<int64_t>& at, int64_t now) {
  int64_t t = at.load();
  return t != 0 && t <= now && at.compare_exchange_strong(t, 0);
}

}  // namespace

void RequestSync(int64_t at_s, bool whole_archive) {
  if (whole_archive) {
    requested_whole.store(true);
  }
  int64_t current = start_at.load();
  while ((current == 0 || at_s < current) && !start_at.compare_exchange_weak(current, at_s)) {
  }
}

void RequestSyncAfterLanding(int64_t at_s) {
  int64_t current = landing_at.load();
  while (at_s > current && !landing_at.compare_exchange_weak(current, at_s)) {
  }
}

void SyncTick(bool hold) {
  if (running && running->Finished()) {
    running.reset();
    ReapFinished();
  }
  const int64_t now = static_cast<int64_t>(time(nullptr));
  if (running) {
    if (hold) {
      // never in flight: the run stops, and starts again after the landing
      RequestSync(now, running->WholeArchive());
      running->Cancel();
    }
    return;
  }
  if (hold) {
    if ((Due(start_at, now) || Due(landing_at, now)) && SyncStatus() != kWaitingText) {
      SetStatus(kWaitingText);  // requests wait for the landing, and the pilot sees why
    }
    return;
  }
  const bool start_due = Take(start_at, now);
  const bool landing_due = Take(landing_at, now);
  if (!start_due && !landing_due) {
    return;
  }
  if (!LoadLink(LinkPath())) {
    requested_whole.store(false);
    return;
  }
  try {
    running = std::make_shared<FlightSyncJob>(requested_whole.exchange(false));
    Adopt(running);
  } catch (...) {
    running.reset();  // no thread: the sync waits for the next request
    SetStatus("Flights: could not start");
  }
}

std::string SyncStatePath() {
  return PrivatePath("soarsync-flights.txt");
}

void ForgetSyncState() {
  std::lock_guard<std::mutex> lock(files_mutex);
  if (running) {
    running->Discard();
  }
  const std::string path = SyncStatePath();
  if (!path.empty()) {
    std::remove(path.c_str());
  }
  SetStatus({});
}

std::string SyncStatus() {
  std::lock_guard<std::mutex> lock(status_mutex);
  return status_text;
}

bool SyncRunning() {
  return running != nullptr;
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <unistd.h>
#include <utime.h>

namespace {

using namespace soarsync;

// A token of the shape Soar Studio issues.
std::string Token(const char* kind, int n) {
  std::string rest = std::to_string(n);
  return std::string("sst_") + kind + "_" + std::string(43 - rest.size(), 'A') + rest;
}

// A pretend Soar Studio: answers by path, records every call.
struct FakeServer {
  std::set<std::string> stored;
  std::vector<std::string> calls;          // "token", "check", "upload <sha>"
  std::vector<std::vector<std::string>> upload_headers;
  std::string refresh = Token("r", 0);
  int generation = 0;
  long token_status = 200;
  std::string token_error;
  long upload_status = 0;                  // 0: store it
  std::string upload_error;
  long retry_after = 0;
  bool answer_early = false;               // with upload_status: answer after the first piece, as a real server does

  HttpCall Call() {
    return [this](const std::string& url, const std::vector<std::string>& headers, const std::string& body,
                  const std::string&, long) {
      HttpAnswer a;
      if (url.find(kTokenPath) != std::string::npos) {
        calls.push_back("token");
        if (token_status != 200) {
          a.status = token_status;
          a.body = nlohmann::json{{"error", token_error}}.dump();
          return a;
        }
        CHECK(body.find("grant_type=refresh_token") != std::string::npos);
        CHECK(body.find("refresh_token=" + refresh) != std::string::npos);
        refresh = Token("r", ++generation);  // rotated
        a.status = 200;
        a.body = nlohmann::json{{"access_token", Token("a", generation)}, {"refresh_token", refresh}, {"account_name", "Pilot"}}.dump();
        return a;
      }
      if (url.find(kCheckPath) != std::string::npos) {
        calls.push_back("check");
        auto json = nlohmann::json::parse(body);
        nlohmann::json missing = nlohmann::json::array();
        for (const auto& h : json["hashes"]) {
          if (!stored.count(h.get<std::string>())) {
            missing.push_back(h);
          }
        }
        a.status = 200;
        a.body = nlohmann::json{{"missing", missing}}.dump();
        return a;
      }
      FAIL("uploads go through Upload(): " << url);
      return a;
    };
  }

  // Drains the streamed body in small pieces, unzips it, and checks it against the announced hash, as Soar Studio does.
  UploadCall Upload() {
    return [this](const std::string&, const std::vector<std::string>& headers, const BodyReader& body, const std::string&,
                  long) {
      HttpAnswer a;
      std::string sha;
      bool gzip = false;
      for (const auto& h : headers) {
        if (h.rfind("X-Soar-Sha256: ", 0) == 0) {
          sha = h.substr(15);
        }
        gzip = gzip || h == "Content-Encoding: gzip";
      }
      std::string bytes;
      char piece[1000];
      for (long n; (n = body(piece, sizeof(piece))) != 0;) {
        if (n < 0) {
          return a;  // the device stopped the transfer
        }
        bytes.append(piece, static_cast<size_t>(n));
        if (answer_early && upload_status) {
          break;
        }
      }
      calls.push_back("upload " + sha);
      upload_headers.push_back(headers);
      if (answer_early && upload_status) {
        a.status = upload_status;  // the body was not read to its end: nothing to unzip
        a.retry_after = retry_after;
        return a;
      }
      last_body = gzip ? Inflate(bytes) : bytes;
      if (upload_status) {
        a.status = upload_status;
        a.retry_after = retry_after;
        a.body = nlohmann::json{{"error", upload_error}}.dump();
        return a;
      }
      if (Sha256Hex(last_body) != sha) {
        a.status = 422;
        a.body = nlohmann::json{{"error", "hash_mismatch"}}.dump();
        return a;
      }
      stored.insert(sha);
      a.status = 201;
      return a;
    };
  }

  std::string last_body;

  static std::string Inflate(const std::string& zipped) {
    z_stream z = {};
    REQUIRE(inflateInit2(&z, 16 + 15) == Z_OK);
    std::string out;
    char buffer[4096];
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(zipped.data()));
    z.avail_in = static_cast<uInt>(zipped.size());
    int result = Z_OK;
    while (result == Z_OK) {
      z.next_out = reinterpret_cast<Bytef*>(buffer);
      z.avail_out = sizeof(buffer);
      result = inflate(&z, Z_NO_FLUSH);
      out.append(buffer, sizeof(buffer) - z.avail_out);
    }
    CHECK(result == Z_STREAM_END);
    inflateEnd(&z);
    return out;
  }

  static std::string Sha256Hex(const std::string& bytes) {
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, reinterpret_cast<const unsigned char*>(bytes.data()), static_cast<unsigned int>(bytes.size()));
    unsigned char digest[SHA256_DIGEST_SIZE];
    sha256_final(&ctx, digest);
    return ToHex(digest, SHA256_DIGEST_SIZE);
  }
};

struct Folder {
  std::string dir;
  Folder() {
    char tmpl[] = "/tmp/soarsync-sync-XXXXXX";
    const char* made = mkdtemp(tmpl);
    REQUIRE(made != nullptr);
    dir = made;
    mkdir((dir + "/logger").c_str(), 0700);
  }
  ~Folder() {
    std::string cmd = "rm -rf '" + dir + "'";
    (void)!system(cmd.c_str());
  }
  void Flight(const std::string& name, const std::string& text, int64_t mtime) {
    const std::string path = dir + "/logger/" + name;
    std::ofstream(path, std::ios::binary) << text;
    struct utimbuf times = {static_cast<time_t>(mtime), static_cast<time_t>(mtime)};
    utime(path.c_str(), &times);
  }
};

constexpr int64_t kNow = 2000000000;

SyncEnv Env(const Folder& f, FakeServer& server, int64_t* clock) {
  SyncEnv env;
  env.origin = "https://soar.example.org";
  env.link_path = f.dir + "/link.txt";
  env.state_path = f.dir + "/state.txt";
  env.cache_path = f.dir + "/cache.txt";
  env.logger_folder = f.dir + "/logger";
  env.http = server.Call();
  env.upload = server.Upload();
  env.now = [clock] { return *clock; };
  return env;
}

void Pair(const Folder& f, int64_t at) {
  REQUIRE(SaveLink(f.dir + "/link.txt", {"https://soar.example.org", Token("r", 0), "Pilot"}));
  struct utimbuf times = {static_cast<time_t>(at), static_cast<time_t>(at)};
  utime((f.dir + "/link.txt").c_str(), &times);
}

}  // namespace

// Uses /tmp, which devices do not have.
#if defined(ANDROID) || defined(KOBO)
constexpr bool kSyncTestsOnDevice = true;
#else
constexpr bool kSyncTestsOnDevice = false;
#endif

TEST_CASE("SoarSync flight sync" * doctest::skip(kSyncTestsOnDevice)) {
  SUBCASE("state file round trip ignores broken lines") {
    SyncState state;
    state.since = 10;
    state.next_run = 20;
    state.Set(std::string(64, 'a'), {SyncState::Kind::Confirmed, 0, 0});
    state.Set(std::string(64, 'b'), {SyncState::Kind::Pending, 2, 99});
    SyncState again;
    again.Parse(state.Serialise() + "garbage\nshort p 1 1\n");
    CHECK(again.since == 10);
    CHECK(again.next_run == 20);
    CHECK(again.Get(std::string(64, 'a')).kind == SyncState::Kind::Confirmed);
    CHECK(again.Get(std::string(64, 'b')).failures == 2);
    CHECK(again.Get(std::string(64, 'b')).next_try == 99);
    CHECK(again.Serialise() == state.Serialise());
  }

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

  SUBCASE("display names keep safe characters only") {
    CHECK(DisplayName("2026-12-25-LK8-XXX-01.IGC") == "2026-12-25-LK8-XXX-01.IGC");
    CHECK(DisplayName("a\r\nX-Evil: 1.igc").empty());
    CHECK(DisplayName("").empty());
    CHECK(DisplayName(std::string(101, 'a')).empty());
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

  SUBCASE("the 90-day check never sends older flights the pilot has not asked to send") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    f.Flight("old.igc", "Aold\r\n", kNow - 7200);
    Pair(f, kNow - 3600);
    f.Flight("new.igc", "Anew\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    CHECK(RunSync(env).sent == 1);
    server.stored.clear();
    clock = kNow + kFullCheckEveryS + 10;
    CHECK(RunSync(env).sent == 1);  // only the one it had sent
    CHECK(server.stored == std::set<std::string>{FakeServer::Sha256Hex("Anew\r\n")});
    // sent by hand once, the older flight is looked after like the others
    env.whole_archive = true;
    CHECK(RunSync(env).sent == 1);
    env.whole_archive = false;
    server.stored.clear();
    clock += kFullCheckEveryS + 10;
    CHECK(RunSync(env).sent == 2);
  }

  SUBCASE("when Wi-Fi goes during the whole archive, only the new flights still go") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    f.Flight("old1.igc", "Aold1\r\n", kNow - 7200);
    f.Flight("old2.igc", "Aold2\r\n", kNow - 7300);
    Pair(f, kNow - 3600);
    f.Flight("new1.igc", "Anew1\r\n", kNow - 600);
    f.Flight("new2.igc", "Anew2\r\n", kNow - 700);
    SyncEnv env = Env(f, server, &clock);
    env.whole_archive = true;
    env.on_wifi = [&server] { return server.stored.empty(); };  // lost after the first upload
    SyncReport r = RunSync(env);
    CHECK(r.sent == 2);
    CHECK(r.left == 2);
    CHECK(r.failed == 0);
    CHECK(r.note == "older flights wait for Wi-Fi");
    CHECK(server.stored.count(FakeServer::Sha256Hex("Anew2\r\n")) == 1);
    env.on_wifi = [] { return true; };
    CHECK(RunSync(env).sent == 2);  // the older ones, back on Wi-Fi
  }

  SUBCASE("a file that keeps failing does not repeat the 90-day check at every run") {
    Folder f;
    FakeServer server;
    int64_t clock = kNow;
    Pair(f, kNow - 3600);
    f.Flight("a.igc", "Aa\r\n", kNow - 600);
    SyncEnv env = Env(f, server, &clock);
    CHECK(RunSync(env).sent == 1);
    server.stored.clear();  // the server lost it, and now refuses it for a reason of its own
    server.upload_status = 409;
    clock = kNow + kFullCheckEveryS + 10;
    CHECK(RunSync(env).failed == 1);
    server.calls.clear();
    clock += 3600;
    CHECK(RunSync(env).nothing_to_do);
    CHECK(server.calls.empty());
    // tried again a day later, and settled when the server takes it
    clock += 86400;
    server.upload_status = 0;
    CHECK(RunSync(env).sent == 1);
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
