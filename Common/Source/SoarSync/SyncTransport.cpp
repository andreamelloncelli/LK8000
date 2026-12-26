/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: the strict transport and what may leave the device or reach the log, see SyncTransport.h.

#include "SyncTransport.h"

#ifndef UNICODE

#include <algorithm>
#include <memory>
#include <set>
#include <nlohmann/json.hpp>
#include "Tracking/http_session.h"

namespace soarsync {

namespace {

bool IsAsciiAlnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

}  // namespace

bool LooksLikeToken(const std::string& token, std::string_view prefix) {
  if (token.size() != prefix.size() + 43 || token.compare(0, prefix.size(), prefix) != 0) {
    return false;
  }
  return std::all_of(token.begin() + prefix.size(), token.end(),
                     [](char c) { return IsAsciiAlnum(c) || c == '-' || c == '_'; });
}

std::string ErrorOf(const std::string& body) {
  auto json = nlohmann::json::parse(body, nullptr, false);
  if (json.is_object() && json.contains("error") && json["error"].is_string()) {
    return json["error"].get<std::string>();
  }
  return {};
}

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

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

using namespace soarsync;

TEST_CASE("SoarSync transport") {
  SUBCASE("display names keep safe characters only") {
    CHECK(DisplayName("2026-12-25-LK8-XXX-01.IGC") == "2026-12-25-LK8-XXX-01.IGC");
    CHECK(DisplayName("a\r\nX-Evil: 1.igc").empty());
    CHECK(DisplayName("").empty());
    CHECK(DisplayName(std::string(101, 'a')).empty());
  }

}
#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
