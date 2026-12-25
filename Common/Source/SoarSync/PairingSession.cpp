/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: pairing worker, see PairingSession.h.

#include "PairingSession.h"
#include "Tracking/http_session.h"

namespace soarsync {

std::string PostForm(const std::optional<Transport>& transport, const std::string& url, const std::string& body,
                     std::string* failure) {
  if (transport) {
    return (*transport)(url, body);
  }
  http_session http;
  http.set_strict(true);
  std::string answer = http.post(url, body, std::string("application/x-www-form-urlencoded"));
  if (failure) {
    *failure = http.failure();
  }
  return answer;
}

PairingSession::PairingSession(std::string origin, std::string device_name, Save save, Forget forget,
                               std::optional<Transport> transport)
    : Job("SoarSyncPairing"),
      origin(std::move(origin)),
      device_name(std::move(device_name)),
      save(std::move(save)),
      forget(std::move(forget)),
      transport(std::move(transport)),
      pairing(this->origin) {}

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
  return PostForm(transport, origin + std::string(path), body, &last_failure);
}

void PairingSession::GiveBack() {
  Post(kRevokePath, "token=" + FormEncode(pairing.tokens().refresh_token));
  pairing.ClearTokens();
}

void PairingSession::Work() {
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

void RevokeJob::Work() {
  PostForm(transport, origin + std::string(kRevokePath), "token=" + FormEncode(token));
  token.clear();
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <cstdlib>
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

// Runs only with SOARSYNC_E2E=<https origin of a running Soar Studio>: real strict
// transport, real server. The user code goes to SOARSYNC_E2E_CODE_FILE so a script can
// approve it on the website side; then the refresh token is given back with RevokeJob.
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
  auto session = std::make_shared<PairingSession>(origin, "LK8000 e2e", save, [](const Tokens&) {});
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
  auto revoke = std::make_shared<RevokeJob>(origin, refresh);
  Adopt(revoke);
  CHECK(wait([&]() { return revoke->Finished(); }, 20));
  ReapFinished();
}

#endif  // DOCTEST_CONFIG_DISABLE
