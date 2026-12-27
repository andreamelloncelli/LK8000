/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, pairing logic: OAuth 2.0 device authorization grant (RFC 8628).
// Builds the requests, reads the answers and keeps the pairing state; no network,
// no user interface, no logging of codes or tokens.

#ifndef SOARSYNC_DEVICEPAIRING_H
#define SOARSYNC_DEVICEPAIRING_H

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace soarsync {

using Clock = std::chrono::steady_clock;

// Paths and fixed parameters of the Soar Studio device API, kept in one place.
constexpr std::string_view kAuthorizePath = "/api/v1/device/authorize";
constexpr std::string_view kTokenPath = "/api/v1/device/token";
constexpr std::string_view kRevokePath = "/api/v1/device/revoke";
constexpr std::string_view kClientId = "lk8000";
// files:write sends flights and aircraft (file-sync.md, Token scope); a device paired earlier with flights:write
// keeps its link and sends flights only, until the pilot pairs it again.
constexpr std::string_view kScope = "files:write";
constexpr size_t kMaxDeviceName = 60;
// Soar Studio's two environments. The debug APK, built from the production branch, defines
// SOAR_SERVER_PRODUCTION (gradle -PsoarServer=production, android-studio/app/build.gradle); every other build
// talks to develop.
// The pilot can still change the address in the panel.
constexpr std::string_view kDevelopServer = "https://soar-studio-development-74a1f5a9.up.railway.app";
constexpr std::string_view kProductionServer = "https://soar-studio.up.railway.app";
#ifdef SOAR_SERVER_PRODUCTION
constexpr bool kBuiltForProduction = true;
#else
constexpr bool kBuiltForProduction = false;
#endif
constexpr std::string_view kDefaultServer = kBuiltForProduction ? kProductionServer : kDevelopServer;

// "https://host[:port]" in lowercase without path or final slash; empty unless https.
std::optional<std::string> NormaliseServer(std::string_view address);

// True when url starts with origin followed by '/', '#', '?' or nothing.
bool HasOrigin(std::string_view url, std::string_view origin);

// Keeps ASCII letters, digits, space and -_.(), trims, caps at 60; "LK8000" if nothing is left.
std::string CleanDeviceName(std::string_view raw);

// application/x-www-form-urlencoded value.
std::string FormEncode(std::string_view value);

std::string AuthorizeBody(std::string_view device_name);
std::string TokenBody(std::string_view device_code);

struct Tokens {
  std::string access_token;
  std::string refresh_token;
  std::string account_name;
};

class DevicePairing {
 public:
  enum class State { Idle, WaitingForPilot, Connected, Denied, Expired, Failed };

  explicit DevicePairing(std::string origin) : origin_(std::move(origin)) {}

  // Answer of the authorize request; an empty body is a network failure.
  void OnAuthorizeAnswer(std::string_view body, Clock::time_point now);

  // Answer of one poll; an empty or unreadable body is a network error: keep polling.
  void OnPollAnswer(std::string_view body, Clock::time_point now);

  // Expiry is checked here as well, so a pairing ends even without answers.
  void Tick(Clock::time_point now);

  // Pilot pressed Cancel: nothing will be stored, and tokens that still arrive must be revoked.
  void Cancel() { cancelled_ = true; state_ = State::Idle; }

  bool PollDue(Clock::time_point now) const { return state_ == State::WaitingForPilot && now >= next_poll_; }

  State state() const { return state_; }
  bool cancelled() const { return cancelled_; }
  const std::string& user_code() const { return user_code_; }
  const std::string& link() const { return link_; }
  const std::string& device_code() const { return device_code_; }
  const std::string& reason() const { return reason_; }
  const Tokens& tokens() const { return tokens_; }
  // Once the tokens are saved (or given back), they leave memory.
  void ClearTokens() { tokens_ = Tokens{"", "", tokens_.account_name}; }
  std::chrono::seconds interval() const { return interval_; }
  Clock::time_point next_poll() const { return next_poll_; }

 // Ends the pairing with a reason, also for failures outside this class (storage).
  void Fail(std::string reason);

 private:

  std::string origin_;
  State state_ = State::Idle;
  bool cancelled_ = false;
  std::string device_code_;
  std::string user_code_;
  std::string link_;
  std::string reason_;
  Tokens tokens_;
  std::chrono::seconds interval_{5};
  Clock::time_point deadline_;
  Clock::time_point next_poll_;
};

}  // namespace soarsync

#endif  // SOARSYNC_DEVICEPAIRING_H
