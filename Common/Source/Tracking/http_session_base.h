/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   http_session_base.h
 * Author: Bruno de Lacheisserie
 *
 * Created on June 05, 2026
 */
#ifndef _TRACKING_HTTP_SESSION_BASE_H_
#define _TRACKING_HTTP_SESSION_BASE_H_

#include <atomic>
#include <functional>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <optional>


// C++20 Concepts for string conversion
template <typename T>
concept StringConstructible = std::constructible_from<std::string, T&&>;

template <typename T>
concept ToStringConvertible = !StringConstructible<T> && requires(T v) {
  std::to_string(v);
};

template <class Derived>
class http_session_base {
 public:
  using optional_string = std::optional<std::string>;

  struct url_param {

    template <StringConstructible ValueT>
    url_param(std::string name, ValueT&& value)
        : name(std::move(name)), value(std::forward<ValueT>(value)) {}

    template <ToStringConvertible ValueT>
    url_param(std::string name, const ValueT& value)
        : name(std::move(name)), value(std::to_string(value)) {}

    const std::string name;
    const std::string value;
  };

  static bool ssl_available() {
    return Derived::ssl_available_impl();
  }

  // Strict mode, off by default: https only, certificate always verified,
  // no redirects, no verbose transfer log. Requests that cannot meet it
  // return an empty answer without touching the network.
  void set_strict(bool strict) {
    strict_mode = strict;
  }

  bool strict() const {
    return strict_mode;
  }

  // Strict mode only, for the Soar Studio sync: extra request headers (never logged), the total time
  // allowed (uploads need more than the default 15 s), a flag that stops the transfer at once (a job
  // asked to end), and the answer's status code and Retry-After. Only the libcurl transport uses
  // them; the others leave the status at 0, which callers treat as no answer.
  void set_headers(std::vector<std::string> headers) {
    extra_headers = std::move(headers);
  }
  void set_timeout(long seconds) {
    timeout_s = seconds;
  }
  void set_abort_flag(const std::atomic<bool>* flag) {
    abort_flag = flag;
  }
  long status() const {
    return last_status;
  }
  long retry_after() const {
    return last_retry_after;
  }

  // Why the last request returned an empty answer; empty after a request that got one.
  const std::string& failure() const {
    return last_failure;
  }

  // Strict mode only: connection, TLS and timing details of the last request, without
  // headers, bodies or URLs' query strings; empty where the transport gives none.
  const std::string& trace() const {
    return last_trace;
  }

  std::string get(const std::string& url) const {
    return request(url);
  }

  std::string get(const std::string& url,
                  std::initializer_list<url_param>&& args) const {
    std::string full_url = url;
    if (args.size()) {
      full_url += '?';
      for (const auto& arg : args) {
        full_url += encode_query_component(arg.name);
        full_url += '=';
        full_url += encode_query_component(arg.value);
        full_url += '&';
      }
      full_url.pop_back();
    }
    return get(full_url);
  }

  std::string post(const std::string& url, const std::string& data,
                   const optional_string& content_type = {}) const {
    if (!allowed(url)) {
      last_failure = "refused: needs https and TLS support";
      return {};
    }
    last_failure.clear();
    last_trace.clear();
    return derived().request_impl(url, data, content_type);
  }

  /**
   * The body produced piece by piece (`reader` fills the buffer, returns the bytes written, 0 at the end, -1 to stop
   * the transfer), sent with chunked transfer encoding. Strict mode only; transports without it refuse.
   */
  using body_reader = std::function<long(char*, size_t)>;
  std::string post_stream(const std::string& url, const body_reader& reader,
                          const optional_string& content_type = {}) const {
    if (!strict_mode || !allowed(url)) {
      last_failure = "refused: needs strict mode, https and TLS support";
      return {};
    }
    if constexpr (!requires { Derived::can_stream; }) {
      last_failure = "refused: this transport cannot stream a body";
      return {};
    } else {
      last_failure.clear();
      last_trace.clear();
      body_stream = &reader;
      std::string answer = derived().request_impl(url, std::string(), content_type);
      body_stream = nullptr;
      return answer;
    }
  }

  std::string request(const char* server_name, int server_port,
                      const char* query_string) const {
    if (!server_name || !query_string) {
      return {};
    }

    std::string url = (server_port == 443) ? "https://" : "http://";
    url += server_name;
    url += ':';
    url += std::to_string(server_port);
    if (query_string[0] != '/' && query_string[0] != '?') {
      url += '/';
    }
    url += query_string;
    return request(url);
  }

  std::string request(const std::string& url) const {
    if (!allowed(url)) {
      last_failure = "refused: needs https and TLS support";
      return {};
    }
    last_failure.clear();
    last_trace.clear();
    return derived().request_impl(url, {}, {});
  }

  bool allowed(std::string_view url) const {
    return !strict_mode || (url.starts_with("https://") && ssl_available());
  }

protected:
  static std::string encode_query_component(std::string_view value) {
    constexpr char hex[] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
    static_assert(std::size(hex) == 16, "Hex array must have 16 elements");

    std::string out;
    out.reserve(value.size());

    for (auto ch : value) {
      bool is_unreserved = (ch >= 'A' && ch <= 'Z') ||
                           (ch >= 'a' && ch <= 'z') ||
                           (ch >= '0' && ch <= '9') ||
                           ch == '-' || ch == '_' || ch == '.' || ch == '~';
      if (is_unreserved) {
        out.push_back(ch);
      }
      else {
        out.push_back('%');
        out.push_back(hex[(static_cast<uint8_t>(ch) >> 4) & 0x0F]);
        out.push_back(hex[static_cast<uint8_t>(ch) & 0x0F]);
      }
    }

    return out;
  }

 protected:
  mutable std::string last_failure;
  mutable std::string last_trace;
  std::vector<std::string> extra_headers;
  long timeout_s = 0;  // 0: the default
  const std::atomic<bool>* abort_flag = nullptr;
  mutable long last_status = 0;
  mutable const body_reader* body_stream = nullptr;  // set only during post_stream
  mutable long last_retry_after = 0;

 private:
  bool strict_mode = false;

  const Derived& derived() const {
    static_assert(std::is_base_of_v<http_session_base<Derived>, Derived>,
                  "Derived must inherit from http_session_base<Derived>");
    return static_cast<const Derived&>(*this);
  }
};

#endif // _TRACKING_HTTP_SESSION_BASE_H_