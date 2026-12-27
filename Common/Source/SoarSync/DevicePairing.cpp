/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, pairing logic: see DevicePairing.h.

#include "DevicePairing.h"
#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>

namespace soarsync {

namespace {

// ASCII only, whatever the locale.
bool IsAsciiAlnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool IsNameChar(char c) {
  return IsAsciiAlnum(c) || c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == ')';
}

// Host name or IPv4 with an optional port, or a bracketed IPv6 address with an optional port.
bool IsValidHost(std::string_view host) {
  std::string_view name = host;
  std::string_view port;
  if (!host.empty() && host.front() == '[') {
    size_t end = host.find(']');
    if (end == std::string_view::npos || end == 1) {
      return false;
    }
    for (char c : host.substr(1, end - 1)) {
      const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
      if (!(hex || c == ':' || c == '.')) {
        return false;
      }
    }
    std::string_view rest = host.substr(end + 1);
    if (rest.empty()) {
      return true;
    }
    if (rest.front() != ':') {
      return false;
    }
    port = rest.substr(1);
    name = {};
  }
  else if (size_t colon = host.find(':'); colon != std::string_view::npos) {
    name = host.substr(0, colon);
    port = host.substr(colon + 1);
    if (port.empty()) {
      return false;
    }
  }
  for (char c : name) {
    if (!(IsAsciiAlnum(c) || c == '.' || c == '-')) {
      return false;
    }
  }
  if (port.size() > 5) {
    return false;
  }
  for (char c : port) {
    if (c < '0' || c > '9') {
      return false;
    }
  }
  return host.front() == '[' || !name.empty();
}

std::string Text(const nlohmann::json& json, const char* key) {
  auto it = json.find(key);
  if (it != json.end() && it->is_string()) {
    return it->get<std::string>();
  }
  return {};
}

std::optional<int64_t> Number(const nlohmann::json& json, const char* key) {
  auto it = json.find(key);
  if (it != json.end() && it->is_number_integer()) {
    return it->get<int64_t>();
  }
  return std::nullopt;
}

std::optional<nlohmann::json> ParseObject(std::string_view body) {
  auto json = nlohmann::json::parse(body.begin(), body.end(), nullptr, false);
  if (json.is_discarded() || !json.is_object()) {
    return std::nullopt;
  }
  return json;
}

}  // namespace

std::optional<std::string> NormaliseServer(std::string_view address) {
  while (!address.empty() && std::isspace(static_cast<unsigned char>(address.back()))) {
    address.remove_suffix(1);
  }
  while (!address.empty() && std::isspace(static_cast<unsigned char>(address.front()))) {
    address.remove_prefix(1);
  }
  std::string text(address);
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  constexpr std::string_view scheme = "https://";
  if (text.rfind(scheme, 0) != 0) {
    return std::nullopt;
  }
  std::string host = text.substr(scheme.size());
  host = host.substr(0, host.find_first_of("/?#"));
  if (host.empty() || !IsValidHost(host)) {
    return std::nullopt;
  }
  return std::string(scheme) + host;
}

bool HasOrigin(std::string_view url, std::string_view origin) {
  if (origin.empty() || url.substr(0, origin.size()) != origin) {
    return false;
  }
  if (url.size() == origin.size()) {
    return true;
  }
  char next = url[origin.size()];
  return next == '/' || next == '#' || next == '?';
}

std::string CleanDeviceName(std::string_view raw) {
  std::string name;
  for (char c : raw) {
    if (IsNameChar(c)) {
      name += c;
    }
  }
  size_t first = name.find_first_not_of(' ');
  if (first == std::string::npos) {
    return "LK8000";
  }
  name = name.substr(first, kMaxDeviceName);
  name.erase(name.find_last_not_of(' ') + 1);
  return name;
}

std::string FormEncode(std::string_view value) {
  static const char hex[] = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : value) {
    if (IsAsciiAlnum(static_cast<char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += static_cast<char>(c);
    }
    else if (c == ' ') {
      out += '+';
    }
    else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 0x0F];
    }
  }
  return out;
}

std::string AuthorizeBody(std::string_view device_name) {
  return "client_id=" + FormEncode(kClientId) + "&scope=" + FormEncode(kScope) +
         "&device_name=" + FormEncode(CleanDeviceName(device_name));
}

std::string TokenBody(std::string_view device_code) {
  return "grant_type=" + FormEncode("urn:ietf:params:oauth:grant-type:device_code") +
         "&device_code=" + FormEncode(device_code) + "&client_id=" + FormEncode(kClientId);
}

void DevicePairing::Fail(std::string reason) {
  state_ = State::Failed;
  reason_ = std::move(reason);
  device_code_.clear();
}

void DevicePairing::OnAuthorizeAnswer(std::string_view body, Clock::time_point now) {
  cancelled_ = false;
  auto json = ParseObject(body);
  if (!json) {
    Fail("network");
    return;
  }
  if (!Text(*json, "error").empty()) {
    Fail(Text(*json, "error"));
    return;
  }
  device_code_ = Text(*json, "device_code");
  user_code_ = Text(*json, "user_code");
  link_ = Text(*json, "verification_uri_complete");
  auto expires = Number(*json, "expires_in");
  auto interval = Number(*json, "interval").value_or(5);
  if (device_code_.empty() || user_code_.empty() || !expires || *expires <= 0) {
    Fail("bad_answer");
    return;
  }
  // The link opens a browser: it must lead to the configured server only.
  if (!HasOrigin(link_, origin_)) {
    Fail("wrong_server");
    return;
  }
  interval_ = std::chrono::seconds(std::clamp<int64_t>(interval, 1, 60));
  // The server says 600 s; an absurd value must not overflow the clock.
  deadline_ = now + std::chrono::seconds(std::min<int64_t>(*expires, 1800));
  next_poll_ = now + interval_;
  state_ = State::WaitingForPilot;
}

void DevicePairing::OnPollAnswer(std::string_view body, Clock::time_point now) {
  if (state_ != State::WaitingForPilot) {
    return;
  }
  next_poll_ = now + interval_;
  auto json = ParseObject(body);
  if (!json) {
    Tick(now);  // network error: try again at the next slot until the code expires
    return;
  }
  const std::string error = Text(*json, "error");
  if (error == "authorization_pending") {
  }
  else if (error == "slow_down") {
    interval_ = std::min(interval_ + std::chrono::seconds(5), std::chrono::seconds(60));
    next_poll_ = now + interval_;
  }
  else if (error == "access_denied") {
    state_ = State::Denied;
    device_code_.clear();
  }
  else if (error == "expired_token") {
    state_ = State::Expired;
    device_code_.clear();
  }
  else if (!error.empty()) {
    Fail(error);
  }
  else {
    Tokens tokens{Text(*json, "access_token"), Text(*json, "refresh_token"), Text(*json, "account_name")};
    if (tokens.access_token.empty() || tokens.refresh_token.empty()) {
      Fail("bad_answer");
      return;
    }
    tokens_ = std::move(tokens);
    device_code_.clear();
    state_ = State::Connected;
    return;
  }
  Tick(now);
}

void DevicePairing::Tick(Clock::time_point now) {
  if (state_ == State::WaitingForPilot && now >= deadline_) {
    state_ = State::Expired;
    device_code_.clear();
  }
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

using namespace soarsync;
using std::chrono::seconds;

namespace {
const std::string kOrigin = "https://soar.example.org";
const std::string kAuthorize = R"({"device_code":"dc-1","user_code":"BCDF-GHJK",
  "verification_uri":"https://soar.example.org/#/device",
  "verification_uri_complete":"https://soar.example.org/#/device?code=BCDF-GHJK",
  "expires_in":600,"interval":5})";
}  // namespace

TEST_CASE("SoarSync server address") {
  CHECK(NormaliseServer(" HTTPS://Soar.Example.org/path/ ") == "https://soar.example.org");
  CHECK(NormaliseServer("https://host:8443") == "https://host:8443");
  CHECK_FALSE(NormaliseServer("http://soar.example.org"));
  CHECK_FALSE(NormaliseServer("https://"));
  CHECK_FALSE(NormaliseServer("https://user@evil.example"));
  CHECK_FALSE(NormaliseServer("https://ex%61mple.org"));
  CHECK_FALSE(NormaliseServer("https://host:"));
  CHECK_FALSE(NormaliseServer("https://host:12x"));
  CHECK(NormaliseServer("https://[::1]:8443") == "https://[::1]:8443");
  CHECK(NormaliseServer("https://192.168.1.10") == "https://192.168.1.10");
  CHECK(HasOrigin("https://soar.example.org/#/device?code=X", kOrigin));
  CHECK_FALSE(HasOrigin("https://soar.example.org.evil.example/", kOrigin));
}

TEST_CASE("SoarSync default server follows the build") {
  // The debug APK (built from the production branch) talks to Soar Studio production, every other build to develop.
  CHECK(kDefaultServer == (kBuiltForProduction ? kProductionServer : kDevelopServer));
  CHECK(NormaliseServer(kDevelopServer) == std::string(kDevelopServer));
  CHECK(NormaliseServer(kProductionServer) == std::string(kProductionServer));
  CHECK(kDevelopServer != kProductionServer);
}

TEST_CASE("SoarSync device name and form bodies") {
  CHECK(CleanDeviceName("  Kobo Clara HD\n\x01 (v2)  ") == "Kobo Clara HD (v2)");
  CHECK(CleanDeviceName("\xC3\xA9\xE2\x80\x8B") == "LK8000");
  CHECK(CleanDeviceName(std::string(100, 'a')).size() == kMaxDeviceName);
  CHECK(AuthorizeBody("Pixel 8") == "client_id=lk8000&scope=files%3Awrite&device_name=Pixel+8");
  CHECK(TokenBody("a/b") ==
        "grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code&device_code=a%2Fb&client_id=lk8000");
}

TEST_CASE("SoarSync pairing") {
  const auto t0 = Clock::time_point{} + seconds(1000);
  DevicePairing pairing(kOrigin);
  pairing.OnAuthorizeAnswer(kAuthorize, t0);
  REQUIRE(pairing.state() == DevicePairing::State::WaitingForPilot);
  CHECK(pairing.user_code() == "BCDF-GHJK");
  CHECK_FALSE(pairing.PollDue(t0 + seconds(4)));
  CHECK(pairing.PollDue(t0 + seconds(5)));

  SUBCASE("pending, slow down, then connected") {
    pairing.OnPollAnswer(R"({"error":"authorization_pending"})", t0 + seconds(5));
    CHECK(pairing.state() == DevicePairing::State::WaitingForPilot);
    pairing.OnPollAnswer(R"({"error":"slow_down"})", t0 + seconds(10));
    CHECK(pairing.interval() == seconds(10));
    CHECK_FALSE(pairing.PollDue(t0 + seconds(19)));
    pairing.OnPollAnswer("", t0 + seconds(20));
    CHECK(pairing.state() == DevicePairing::State::WaitingForPilot);
    pairing.OnPollAnswer(R"({"access_token":"sst_a_x","refresh_token":"sst_r_y","account_name":"pilot-01"})",
                         t0 + seconds(30));
    CHECK(pairing.state() == DevicePairing::State::Connected);
    CHECK(pairing.tokens().account_name == "pilot-01");
    CHECK(pairing.device_code().empty());
  }
  SUBCASE("refused on the website") {
    pairing.OnPollAnswer(R"({"error":"access_denied"})", t0 + seconds(5));
    CHECK(pairing.state() == DevicePairing::State::Denied);
  }
  SUBCASE("slow down never grows past a minute") {
    for (int i = 0; i < 20; ++i) {
      pairing.OnPollAnswer(R"({"error":"slow_down"})", t0 + seconds(5 + i));
    }
    CHECK(pairing.interval() == seconds(60));
  }
  SUBCASE("expires even when the network is down") {
    pairing.Tick(t0 + seconds(600));
    CHECK(pairing.state() == DevicePairing::State::Expired);
  }
  SUBCASE("cancel is remembered so late tokens get revoked") {
    pairing.Cancel();
    CHECK(pairing.cancelled());
    CHECK_FALSE(pairing.PollDue(t0 + seconds(5)));
  }
}

TEST_CASE("SoarSync authorize answer is checked") {
  const auto t0 = Clock::time_point{};
  DevicePairing pairing(kOrigin);
  SUBCASE("a link to another server is refused") {
    std::string body = kAuthorize;
    body.replace(body.find("https://soar.example.org/#/device?"), 24, "https://evil.example.com");
    pairing.OnAuthorizeAnswer(body, t0);
    CHECK(pairing.state() == DevicePairing::State::Failed);
    CHECK(pairing.reason() == "wrong_server");
  }
  SUBCASE("garbage and errors") {
    pairing.OnAuthorizeAnswer("<html>", t0);
    CHECK(pairing.reason() == "network");
    pairing.OnAuthorizeAnswer(R"({"error":"invalid_client"})", t0);
    CHECK(pairing.reason() == "invalid_client");
    pairing.OnAuthorizeAnswer(R"({"device_code":"x"})", t0);
    CHECK(pairing.reason() == "bad_answer");
  }
}

#endif  // DOCTEST_CONFIG_DISABLE
