/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: pairing worker, see PairingSession.h.

#include "PairingSession.h"
#include <array>
#include <nlohmann/json.hpp>
#include "SessionLog.h"
#include "Tracking/http_session.h"
#include "../../Header/Defines.h"

namespace soarsync {

std::string PostForm(const std::optional<Transport>& transport, const std::string& url, const std::string& body,
                     std::string* failure, std::string* trace) {
  if (transport) {
    return (*transport)(url, body);
  }
  http_session http;
  http.set_strict(true);
  std::string answer = http.post(url, body, std::string("application/x-www-form-urlencoded"));
  if (failure) {
    *failure = http.failure();
  }
  if (trace) {
    *trace = http.trace();
  }
  return answer;
}

namespace {

// Only these OAuth error values are written; anything else from the server is "other".
std::string OutcomeOf(const std::string& answer) {
  static constexpr std::array known = {"authorization_pending", "slow_down", "access_denied", "expired_token",
                                       "invalid_grant", "invalid_client", "invalid_request",
                                       "unsupported_grant_type", "too_many_devices", "rate_limited"};
  auto json = nlohmann::json::parse(answer, nullptr, false);
  if (!json.is_object()) {
    return "not JSON";
  }
  auto error = json.find("error");
  if (error == json.end() || !error->is_string()) {
    return "ok";
  }
  const std::string value = error->get<std::string>();
  for (const char* k : known) {
    if (value == k) {
      return "error " + value;
    }
  }
  return "error other";
}

const char* StateName(DevicePairing::State state) {
  switch (state) {
    case DevicePairing::State::Idle: return "idle";
    case DevicePairing::State::WaitingForPilot: return "waiting for pilot";
    case DevicePairing::State::Connected: return "connected";
    case DevicePairing::State::Denied: return "refused";
    case DevicePairing::State::Expired: return "expired";
    case DevicePairing::State::Failed: return "failed";
  }
  return "?";
}

void LogHeader(SessionLog& log, const std::string& origin, bool real_transport) {
  log.Line("LK8000 " LKVERSION "." LKRELEASE ", server " + origin);
  if (real_transport) {
    log.Line("transport: " + http_session::transport_info());
    log.Line("TLS: strict (https only, certificate and host name verified, no redirects)");
  } else {
    log.Line("transport: test");
  }
}

}  // namespace

void LogRequest(SessionLog& log, std::string_view path, const std::string& answer, const std::string& failure,
                const std::string& trace, std::string& last, int& repeats) {
  const std::string outcome = !answer.empty() ? OutcomeOf(answer)
                              : failure.empty() ? std::string("empty answer")
                                                : "failed: " + failure;
  const std::string key = std::string(path) + " " + outcome;
  if (key == last && !answer.empty()) {
    ++repeats;
    return;
  }
  if (repeats > 0) {
    log.Line("  same answer " + std::to_string(repeats) + " more times");
    repeats = 0;
  }
  const bool first = last.empty();
  last = key;
  log.Line("POST " + std::string(path) + " -> " + outcome + " (" + std::to_string(answer.size()) + " bytes)");
  if (!trace.empty() && (first || answer.empty())) {
    size_t from = 0;
    while (from < trace.size()) {
      const size_t end = trace.find('\n', from);
      log.Line("  " + trace.substr(from, end == std::string::npos ? std::string::npos : end - from));
      from = (end == std::string::npos) ? trace.size() : end + 1;
    }
  }
}

PairingSession::PairingSession(std::string origin, std::string device_name, Save save, Forget forget,
                               std::optional<Transport> transport, std::string log_folder)
    : Job("SoarSyncPairing"),
      origin(std::move(origin)),
      device_name(std::move(device_name)),
      save(std::move(save)),
      forget(std::move(forget)),
      transport(std::move(transport)),
      pairing(this->origin) {
  this->log_folder = !log_folder.empty() ? std::move(log_folder) : (this->transport ? std::string() : SessionLogFolder());
}

PairingSession::~PairingSession() {
  Cancel();
  Join();
}

void PairingSession::Cancel() {
  WithLock(mtx, [&]() {
    stop = true;
  });
  cv.notify_all();
}

bool PairingSession::Stopped() const {
  return WithLock(mtx, [&]() {
    return stop;
  });
}

PairingSession::View PairingSession::Snapshot() const {
  return WithLock(mtx, [&]() {
    return view;
  });
}

void PairingSession::Publish(bool contacting) {
  View next{pairing.state(), contacting, pairing.user_code(), pairing.link(), pairing.tokens().account_name,
            pairing.reason(), last_failure};
  WithLock(mtx, [&]() {
    view = std::move(next);
  });
}

bool PairingSession::WaitUntil(Clock::time_point when) {
  std::unique_lock lock(mtx);
  cv.wait_until(lock, when, [&]() {
    return stop;
  });
  return !stop;
}

std::string PairingSession::Post(std::string_view path, const std::string& body) {
  std::string trace;
  std::string answer = PostForm(transport, origin + std::string(path), body, &last_failure, &trace);
  if (log) {
    LogRequest(*log, path, answer, last_failure, trace, last_outcome, repeats);
  }
  return answer;
}

void PairingSession::GiveBack() {
  Post(kRevokePath, "token=" + FormEncode(pairing.tokens().refresh_token));
  pairing.ClearTokens();
}

void PairingSession::Work() {
  SessionLog session_log(log_folder, "pairing");
  log = &session_log;
  LogHeader(session_log, origin, !transport);
  Steps();
  if (repeats > 0) {
    session_log.Line("  same answer " + std::to_string(repeats) + " more times");
  }
  session_log.Line(std::string("end: ") + StateName(pairing.state()) +
                   (pairing.reason().empty() ? "" : ", reason " + pairing.reason()) + (Stopped() ? ", cancelled" : ""));
  log = nullptr;
}

void PairingSession::Steps() {
  Publish(true);
  pairing.OnAuthorizeAnswer(Post(kAuthorizePath, AuthorizeBody(device_name)), Clock::now());
  Publish();
  while (pairing.state() == DevicePairing::State::WaitingForPilot) {
    if (!WaitUntil(pairing.next_poll())) {
      return;  // cancelled: the grant just expires on the server
    }
    pairing.OnPollAnswer(Post(kTokenPath, TokenBody(pairing.device_code())), Clock::now());
    Publish();
  }
  if (pairing.state() != DevicePairing::State::Connected) {
    return;
  }
  if (Stopped()) {
    GiveBack();  // tokens arrived after Cancel: keep nothing
    return;
  }
  if (!save || !save(origin, pairing.tokens())) {
    GiveBack();  // a token nobody can use must not stay valid on the server
    pairing.Fail("storage");
    Publish();
    return;
  }
  if (Stopped()) {
    if (forget) {
      forget(pairing.tokens());  // cancelled while saving
    }
    GiveBack();
    return;
  }
  pairing.ClearTokens();
  Publish();
}

RevokeJob::RevokeJob(std::string origin, std::string refresh_token, std::optional<Transport> transport,
                     std::string log_folder)
    : Job("SoarSyncRevoke"),
      origin(std::move(origin)),
      token(std::move(refresh_token)),
      transport(std::move(transport)),
      log_folder(!log_folder.empty() ? std::move(log_folder) : (this->transport ? std::string() : SessionLogFolder())) {}

void RevokeJob::Work() {
  SessionLog log(log_folder, "revoke");
  LogHeader(log, origin, !transport);
  std::string failure, trace, last;
  int repeats = 0;
  const std::string answer = PostForm(transport, origin + std::string(kRevokePath), "token=" + FormEncode(token),
                                      &failure, &trace);
  LogRequest(log, kRevokePath, answer, failure, trace, last, repeats);
  token.clear();
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <cstdlib>
#include <iterator>
#include <unistd.h>
#include "utils/filesystem.h"
#include <fstream>
#include <thread>
#include <atomic>
#include <thread>

using namespace soarsync;

namespace {

const std::string kServer = "https://soar.example.org";

std::string AuthorizeAnswer(int interval) {
  return R"({"device_code":"dc","user_code":"BCDF-GHJK","verification_uri_complete":"https://soar.example.org/#/device?code=BCDF-GHJK","expires_in":600,"interval":)" +
         std::to_string(interval) + "}";
}

const char* kTokens = R"({"access_token":"a","refresh_token":"r","account_name":"pilot-01"})";

template <typename Predicate>
bool Eventually(Predicate done) {
  for (int i = 0; i < 400 && !done(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return done();
}

bool IsUrl(const std::string& url, std::string_view path) {
  return url == kServer + std::string(path);
}

}  // namespace

// Here rather than in http_session.cpp: on Android that file is built in its own library without doctest.
TEST_CASE("http_session strict mode") {
  http_session http;
  CHECK_FALSE(http.strict());
  CHECK(http.allowed("http://example.org/"));

  http.set_strict(true);
  CHECK_FALSE(http.allowed("http://example.org/"));
  CHECK_FALSE(http.allowed("ftp://example.org/"));
  CHECK(http.allowed("https://example.org/") == http_session::ssl_available());
  // refused before any network access
  CHECK(http.post("http://127.0.0.1:9/", "a=b").empty());
  CHECK(http.request("http://127.0.0.1:9/").empty());
}

TEST_CASE("SoarSync pairing session") {
  std::atomic<int> polls{0};
  std::atomic<bool> stored{false};
  std::atomic<bool> revoked{false};
  auto save_ok = [&](const std::string& origin, const Tokens& tokens) {
    CHECK(origin == kServer);
    CHECK(tokens.refresh_token == "r");
    stored = true;
    return true;
  };
  auto forget = [&](const Tokens&) { stored = false; };

  SUBCASE("connected after one pending poll, tokens saved then cleared from memory") {
    Transport fake = [&](const std::string& url, const std::string& body) -> std::string {
      if (IsUrl(url, kAuthorizePath)) {
        CHECK(body.find("device_name=Kobo+Clara") != std::string::npos);
        return AuthorizeAnswer(1);
      }
      return ++polls < 2 ? R"({"error":"authorization_pending"})" : kTokens;
    };
    auto session = std::make_shared<PairingSession>(kServer, "Kobo Clara", save_ok, forget, fake);
    Adopt(session);
    CHECK(Eventually([&]() { return session->Finished(); }));
    CHECK(stored.load());
    CHECK(session->Snapshot().state == DevicePairing::State::Connected);
    CHECK(session->Snapshot().account_name == "pilot-01");
    ReapFinished();
  }

  SUBCASE("cancel returns at once and stores nothing") {
    Transport fake = [&](const std::string& url, const std::string&) -> std::string {
      if (IsUrl(url, kAuthorizePath)) {
        return AuthorizeAnswer(60);
      }
      ++polls;
      return R"({"error":"authorization_pending"})";
    };
    auto session = std::make_shared<PairingSession>(kServer, "x", save_ok, forget, fake);
    Adopt(session);
    CHECK(Eventually([&]() { return session->Snapshot().state == DevicePairing::State::WaitingForPilot; }));
    CHECK(session->Snapshot().user_code == "BCDF-GHJK");
    const auto before = Clock::now();
    session->Cancel();
    CHECK(Clock::now() - before < std::chrono::milliseconds(100));
    CHECK(Eventually([&]() { return session->Finished(); }));
    StopAll();
    CHECK(polls == 0);
    CHECK_FALSE(stored.load());
  }

  SUBCASE("tokens arriving after cancel are given back") {
    PairingSession* self = nullptr;
    Transport fake = [&](const std::string& url, const std::string& body) -> std::string {
      if (IsUrl(url, kAuthorizePath)) {
        return AuthorizeAnswer(1);
      }
      if (IsUrl(url, kRevokePath)) {
        CHECK(body == "token=r");
        revoked = true;
        return "{}";
      }
      self->Cancel();  // the pilot cancels while the successful poll is in flight
      return kTokens;
    };
    auto session = std::make_shared<PairingSession>(kServer, "x", save_ok, forget, fake);
    self = session.get();
    Adopt(session);
    CHECK(Eventually([&]() { return session->Finished(); }));
    StopAll();
    CHECK(revoked.load());
    CHECK_FALSE(stored.load());
  }

  SUBCASE("a token that cannot be stored is given back and the pairing fails") {
    Transport fake = [&](const std::string& url, const std::string&) -> std::string {
      if (IsUrl(url, kAuthorizePath)) {
        return AuthorizeAnswer(1);
      }
      if (IsUrl(url, kRevokePath)) {
        revoked = true;
        return "{}";
      }
      return kTokens;
    };
    auto session = std::make_shared<PairingSession>(
        kServer, "x", [](const std::string&, const Tokens&) { return false; }, forget, fake);
    Adopt(session);
    CHECK(Eventually([&]() { return session->Finished(); }));
    StopAll();
    CHECK(revoked.load());
    CHECK(session->Snapshot().state == DevicePairing::State::Failed);
    CHECK(session->Snapshot().reason == "storage");
  }

  SUBCASE("revoke job sends the token once") {
    std::atomic<int> calls{0};
    Transport fake = [&](const std::string& url, const std::string& body) -> std::string {
      CHECK(IsUrl(url, kRevokePath));
      CHECK(body == "token=sst_r_1");
      ++calls;
      return "{}";
    };
    Adopt(std::make_shared<RevokeJob>(kServer, "sst_r_1", fake));
    StopAll();
    CHECK(calls == 1);
  }
}

// Also run when a debug build starts: on a device (no /tmp, and three seconds of polling) it skips.
#if defined(ANDROID) || defined(KOBO)
constexpr bool kOnDevice = true;
#else
constexpr bool kOnDevice = false;
#endif

TEST_CASE("SoarSync session log keeps no secrets" * doctest::skip(kOnDevice)) {
  char tmpl[] = "/tmp/soarsync-pairlog-XXXXXX";
  REQUIRE(mkdtemp(tmpl) != nullptr);
  const std::string folder = tmpl;
  std::atomic<int> polls{0};
  Transport fake = [&](const std::string& url, const std::string&) -> std::string {
    if (IsUrl(url, kAuthorizePath)) {
      return AuthorizeAnswer(1);
    }
    return ++polls < 4 ? R"({"error":"authorization_pending","error_description":"free text BCDF-GHJK"})"
                       : R"({"access_token":"sst_a_secretA","refresh_token":"sst_r_secretR","account_name":"pilot-01"})";
  };
  auto session = std::make_shared<PairingSession>(kServer, "Kobo", [](const std::string&, const Tokens&) { return true; },
                                                  [](const Tokens&) {}, fake, folder);
  Adopt(session);
  for (int i = 0; i < 100 && !session->Finished(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // three polls one second apart
  }
  CHECK(session->Finished());
  ReapFinished();
  std::string text;
  for (lk::filesystem::directory_iterator it((folder + "/*.log").c_str()); it; ++it) {
    std::ifstream in(folder + "/" + it.getName());
    text.append(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  INFO(text);
  CHECK(text.find("POST /api/v1/device/authorize -> ok") != std::string::npos);
  CHECK(text.find("error authorization_pending") != std::string::npos);
  CHECK(text.find("same answer 2 more times") != std::string::npos);
  CHECK(text.find("end: connected") != std::string::npos);
  CHECK(text.find("sst_") == std::string::npos);
  CHECK(text.find("BCDF-GHJK") == std::string::npos);
  CHECK(text.find("free text") == std::string::npos);
  CHECK(text.find("device_code") == std::string::npos);
}

// Runs only with SOARSYNC_E2E=<https origin of a running Soar Studio>: real strict
// transport, real server. The user code goes to SOARSYNC_E2E_CODE_FILE so a script can
// approve it on the website side; then the refresh token is given back with RevokeJob.
#include "AircraftSync.h"
#include "FlightSync.h"
#include "TokenStore.h"
#include <sys/stat.h>

TEST_CASE("SoarSync end to end with a live server" * doctest::skip(std::getenv("SOARSYNC_E2E") == nullptr)) {
  const std::string origin = std::getenv("SOARSYNC_E2E");
  const char* code_file = std::getenv("SOARSYNC_E2E_CODE_FILE");
  REQUIRE(code_file != nullptr);
  std::string refresh;
  auto save = [&](const std::string& o, const Tokens& tokens) {
    CHECK(o == origin);
    refresh = tokens.refresh_token;
    return !refresh.empty();
  };
  char tmpl[] = "/tmp/soarsync-e2e-XXXXXX";
  REQUIRE(mkdtemp(tmpl) != nullptr);
  const std::string log_folder = tmpl;  // the home folder is not set up in test runs
  auto session = std::make_shared<PairingSession>(origin, "LK8000 e2e", save, [](const Tokens&) {}, std::nullopt, log_folder);
  Adopt(session);
  const auto wait = [&](auto done, int seconds) {
    for (int i = 0; i < seconds * 10 && !done(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return done();
  };
  REQUIRE_MESSAGE(wait([&]() { return session->Snapshot().state == DevicePairing::State::WaitingForPilot; }, 20),
                  "no user code; failure: " << session->Snapshot().failure);
  const auto view = session->Snapshot();
  CHECK(view.link.rfind(origin + "/", 0) == 0);
  {
    std::ofstream out(code_file);
    out << view.user_code << "\n";
  }
  REQUIRE_MESSAGE(wait([&]() { return session->Finished(); }, 120), "never approved");
  CHECK(session->Snapshot().state == DevicePairing::State::Connected);
  CHECK_FALSE(session->Snapshot().account_name.empty());
  CHECK(refresh.rfind("sst_r_", 0) == 0);
  MESSAGE("connected to account: " << session->Snapshot().account_name);
  // With SOARSYNC_E2E_IGC=<a valid IGC file the account does not have>: the flight goes up, streamed; a second run
  // checks it again and sends nothing.
  if (const char* igc = std::getenv("SOARSYNC_E2E_IGC")) {
    const std::string folder = log_folder + "/logger";
    REQUIRE(mkdir(folder.c_str(), 0700) == 0);
    {
      std::ifstream in(igc, std::ios::binary);
      REQUIRE(in.good());
      std::ofstream(folder + "/flight-01.igc", std::ios::binary) << in.rdbuf();
    }
    REQUIRE(SaveLink(log_folder + "/link.txt", {origin, refresh, "e2e"}));
    SessionLog sync_log(log_folder, "sync");
    SyncEnv env;
    env.kind = &FlightKind();
    env.origin = origin;
    env.link_path = log_folder + "/link.txt";
    env.state_path = log_folder + "/flights.txt";
    env.cache_path = log_folder + "/hashes.txt";
    env.logger_folder = folder;
    const StrictCalls calls = StrictTransport();
    env.http = calls.http;
    env.upload = calls.upload;
    env.now = [] { return static_cast<int64_t>(time(nullptr)) + 120; };  // past the settle time
    env.log = [&sync_log](const std::string& text) { sync_log.Line(text); };
    env.whole_archive = true;
    SyncReport report = RunSync(env);
    CHECK_MESSAGE(report.sent == 1, "stopped by: " << report.stopped_by);
    CHECK(report.failed == 0);
    report = RunSync(env);
    // by hand every file is checked again: the server has it, nothing is sent
    CHECK(report.sent == 0);
    CHECK(report.known == 1);
    refresh = LoadLink(env.link_path)->refresh_token;  // rotated by the runs
  }
  // With SOARSYNC_E2E_AIRCRAFT=<polar name LK8000 ships, e.g. ASW-19.plr>: a profile naming it goes, and the polar
  // found by LK8000's own lookup, byte for byte (a second check finds nothing missing). Copies of what was sent are
  // left in SOARSYNC_E2E_AIRCRAFT_OUT for a script to compare with the site's downloads.
  if (const char* polar = std::getenv("SOARSYNC_E2E_AIRCRAFT")) {
    const std::string conf = log_folder + "/conf";
    REQUIRE(mkdir(conf.c_str(), 0700) == 0);
    const std::string profile = std::string("### e2e\r\nAircraftCategory1=0\r\nPolarFile1=\"") + polar +
                                "\"\r\nSafteySpeed1=55560\r\nAircraftType1=\"E2E Test\"\r\nAircraftRego1=\"D-0000\"\r\n"
                                "CompetitionID1=\"T0\"\r\n";
    std::ofstream(conf + "/E2E Test.acf", std::ios::binary) << profile;
    if (!LoadLink(log_folder + "/link.txt")) {
      REQUIRE(SaveLink(log_folder + "/link.txt", {origin, refresh, "e2e"}));
    }
    SessionLog sync_log(log_folder, "sync");
    SyncEnv env;
    env.kind = &AircraftKind();
    env.origin = origin;
    env.link_path = log_folder + "/link.txt";
    env.state_path = log_folder + "/aircraft.txt";
    env.logger_folder = conf;
    const StrictCalls calls = StrictTransport();
    env.http = calls.http;
    env.upload = calls.upload;
    env.now = [] { return static_cast<int64_t>(time(nullptr)) + 120; };  // past the settle time
    env.log = [&sync_log](const std::string& text) { sync_log.Line(text); };
    SyncReport report = RunSync(env);
    CHECK_MESSAGE(report.sent == 2, "stopped by: " << report.stopped_by << ", note: " << report.note);
    CHECK(report.failed == 0);
    std::remove(env.state_path.c_str());  // forget what was sent: the server must say it has both, byte for byte
    report = RunSync(env);
    CHECK(report.sent == 0);
    CHECK(report.known == 2);
    if (const char* out = std::getenv("SOARSYNC_E2E_AIRCRAFT_OUT")) {
      for (const FlightFile& f : env.kind->scan(conf, *std::make_unique<HashCache>(), env.now(), {})) {
        std::ofstream(std::string(out) + "/" + f.name, std::ios::binary) << f.bytes;
      }
    }
    refresh = LoadLink(env.link_path)->refresh_token;
  }
  auto revoke = std::make_shared<RevokeJob>(origin, refresh, std::nullopt, log_folder);
  Adopt(revoke);
  CHECK(wait([&]() { return revoke->Finished(); }, 20));
  ReapFinished();
  std::string text;
  for (lk::filesystem::directory_iterator it((log_folder + "/*.log").c_str()); it; ++it) {
    std::ifstream in(log_folder + "/" + it.getName());
    text += std::string("== ") + it.getName() + "\n";
    text.append(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  MESSAGE("session logs:\n" << text);
  CHECK(text.find("sst_") == std::string::npos);
  CHECK(text.find(view.user_code) == std::string::npos);
}

#endif  // DOCTEST_CONFIG_DISABLE
