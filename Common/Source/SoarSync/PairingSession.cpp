/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: pairing worker, see PairingSession.h.

#include "PairingSession.h"
#include "Tracking/http_session.h"

namespace soarsync {

PairingSession::PairingSession(std::string origin, std::string device_name, OnConnected on_connected,
                               std::optional<Transport> transport)
    : Thread("SoarSyncPairing"),
      origin(std::move(origin)),
      device_name(std::move(device_name)),
      on_connected(std::move(on_connected)),
      transport(std::move(transport)),
      pairing(this->origin) {}

PairingSession::~PairingSession() {
  StopAndJoin();
}

void PairingSession::Cancel() {
  WithLock(mtx, [&]() {
    stop = true;
  });
  cv.notify_all();
}

void PairingSession::StopAndJoin() {
  Cancel();
  Join();
}

PairingSession::View PairingSession::Snapshot() const {
  return WithLock(mtx, [&]() {
    return view;
  });
}

void PairingSession::Publish() {
  View next{pairing.state(), pairing.user_code(), pairing.link(), pairing.tokens().account_name, pairing.reason()};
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
  const std::string url = origin + std::string(path);
  if (transport) {
    return (*transport)(url, body);
  }
  static thread_local std::optional<http_session> session;
  if (!session) {
    session.emplace();
    session->set_strict(true);
  }
  return session->post(url, body, std::string("application/x-www-form-urlencoded"));
}

void PairingSession::Run() {
  pairing.OnAuthorizeAnswer(Post(kAuthorizePath, AuthorizeBody(device_name)), Clock::now());
  Publish();
  while (pairing.state() == DevicePairing::State::WaitingForPilot) {
    if (!WaitUntil(pairing.next_poll())) {
      return;  // cancelled while waiting: the grant just expires on the server
    }
    pairing.OnPollAnswer(Post(kTokenPath, TokenBody(pairing.device_code())), Clock::now());
    Publish();
  }
  if (pairing.state() != DevicePairing::State::Connected) {
    return;
  }
  const bool cancelled = WithLock(mtx, [&]() {
    return stop;
  });
  if (cancelled) {
    // tokens arrived after Cancel: give them back, keep nothing
    Post(kRevokePath, "token=" + FormEncode(pairing.tokens().refresh_token));
    return;
  }
  if (on_connected) {
    on_connected(origin, pairing.tokens());
  }
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <atomic>
#include <thread>
#include <vector>

using namespace soarsync;

namespace {

const std::string kServer = "https://soar.example.org";

std::string AuthorizeAnswer(int interval) {
  return R"({"device_code":"dc","user_code":"BCDF-GHJK","verification_uri_complete":"https://soar.example.org/#/device?code=BCDF-GHJK","expires_in":600,"interval":)" +
         std::to_string(interval) + "}";
}

template <typename Predicate>
bool Eventually(Predicate done) {
  for (int i = 0; i < 400 && !done(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return done();
}

}  // namespace

TEST_CASE("SoarSync pairing session") {
  std::vector<std::string> calls;
  Mutex calls_mtx;
  std::atomic<int> polls{0};
  std::atomic<bool> stored{false};

  SUBCASE("connected after one pending poll, tokens handed over once") {
    PairingSession::Transport fake = [&](const std::string& url, const std::string& body) -> std::string {
      WithLock(calls_mtx, [&]() { calls.push_back(url); });
      if (url == kServer + std::string(kAuthorizePath)) {
        CHECK(body.find("device_name=Kobo+Clara") != std::string::npos);
        return AuthorizeAnswer(1);
      }
      return ++polls < 2 ? R"({"error":"authorization_pending"})"
                         : R"({"access_token":"a","refresh_token":"r","account_name":"pilot-01"})";
    };
    PairingSession session(kServer, "Kobo Clara", [&](const std::string& origin, const Tokens& tokens) {
      CHECK(origin == kServer);
      CHECK(tokens.refresh_token == "r");
      stored = true;
    }, fake);
    session.Start();
    CHECK(Eventually([&]() { return session.Snapshot().state == DevicePairing::State::Connected; }));
    CHECK(Eventually([&]() { return stored.load(); }));
    CHECK(session.Snapshot().account_name == "pilot-01");
    session.StopAndJoin();
  }

  SUBCASE("cancel returns at once and stores nothing") {
    PairingSession::Transport fake = [&](const std::string& url, const std::string&) -> std::string {
      if (url == kServer + std::string(kAuthorizePath)) {
        return AuthorizeAnswer(60);
      }
      ++polls;
      return R"({"error":"authorization_pending"})";
    };
    PairingSession session(kServer, "x", [&](const std::string&, const Tokens&) { stored = true; }, fake);
    session.Start();
    CHECK(Eventually([&]() { return session.Snapshot().state == DevicePairing::State::WaitingForPilot; }));
    CHECK(session.Snapshot().user_code == "BCDF-GHJK");
    const auto before = Clock::now();
    session.StopAndJoin();
    CHECK(Clock::now() - before < std::chrono::seconds(1));
    CHECK(polls == 0);
    CHECK_FALSE(stored.load());
  }

  SUBCASE("tokens arriving after cancel are revoked") {
    std::atomic<bool> revoked{false};
    PairingSession* self = nullptr;
    PairingSession::Transport fake = [&](const std::string& url, const std::string& body) -> std::string {
      if (url == kServer + std::string(kAuthorizePath)) {
        return AuthorizeAnswer(1);
      }
      if (url == kServer + std::string(kRevokePath)) {
        CHECK(body == "token=r");
        revoked = true;
        return "{}";
      }
      self->Cancel();  // pilot cancels while the successful poll is in flight
      return R"({"access_token":"a","refresh_token":"r","account_name":"pilot-01"})";
    };
    PairingSession session(kServer, "x", [&](const std::string&, const Tokens&) { stored = true; }, fake);
    self = &session;
    session.Start();
    CHECK(Eventually([&]() { return revoked.load(); }));
    session.StopAndJoin();
    CHECK_FALSE(stored.load());
  }
}

#endif  // DOCTEST_CONFIG_DISABLE
