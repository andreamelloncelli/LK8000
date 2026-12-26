/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   http_session.cpp
 * Author: Bruno de Lacheisserie
 *
 * Created on February 18, 2024
 */
#include "http_session.h"
#include <mutex>
#include <cstring>
#include <stdexcept>
#include <format>
#include "../../../Header/Defines.h"

#ifdef ANDROID
#include <android/log.h>
#include <dirent.h>
#include <fstream>
#include <iterator>
#endif
#ifdef KOBO
#include <unistd.h>
#endif

http_session::http_session() {
  // Once per process: sessions now live on several threads (tracking, SoarSync),
  // and init/cleanup are not thread safe on every libcurl build.
  static std::once_flag curl_init;
  std::call_once(curl_init, []() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
  });
}

http_session::~http_session() = default;

namespace {

size_t data_write_to_string(void* buf, size_t size, size_t nmemb, void* userp) {
  if(userp) {
    auto& data = *static_cast<std::string*>(userp);

    using char_type = std::string::traits_type::char_type;
    size_t char_size = sizeof(char_type);
    size_t string_size = (size * nmemb) / char_size;
    data.append(static_cast<char_type*>(buf), string_size);
    return string_size;
  }
  return 0;
}

#ifdef ANDROID
// The system store holds one PEM file per authority, named by an old OpenSSL
// hash that the OpenSSL bundled with the app does not look up: read them all
// once into a single bundle. Since Android 14 the up-to-date store is the
// Conscrypt module's; the old folder is read too, for older versions.
struct CaBundle {
  std::string pem;
  std::string summary;  // for the connection log: where the authorities came from
};

const CaBundle& android_ca_bundle() {
  static const CaBundle bundle = []() {
    CaBundle out;
    for (const std::string folder : {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
      DIR* dir = opendir(folder.c_str());
      if (!dir) {
        out.summary += folder + ": not readable; ";
        continue;
      }
      int files = 0;
      while (dirent* entry = readdir(dir)) {
        if (entry->d_name[0] == '.') {
          continue;
        }
        std::ifstream in(folder + "/" + entry->d_name, std::ios::binary);
        out.pem.append(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        out.pem += '\n';
        ++files;
      }
      closedir(dir);
      out.summary += folder + ": " + std::to_string(files) + " files; ";
    }
    out.summary += std::to_string(out.pem.size()) + " bytes";
    return out;
  }();
  return bundle;
}
#endif

#ifdef KOBO
// curl for Kobo is built without a certificate store: use the first bundle found.
const char* kobo_ca_file() {
  static const char* file = []() -> const char* {
    for (const char* path : {"/etc/ssl/certs/ca-certificates.crt", "/etc/ssl/cert.pem",
                             // last: on the USB partition, so whoever holds the e-reader can change it
      "/mnt/onboard/LK8000/_System/cacert.pem"}) {
      if (access(path, R_OK) == 0) {
        return path;
      }
    }
    return nullptr;
  }();
  return file;
}
#endif

// Strict mode: stop the transfer past 64 KB, also for answers without Content-Length.
constexpr size_t strict_max_answer = 64 * 1024;

size_t data_write_to_string_capped(void* buf, size_t size, size_t nmemb, void* userp) {
  auto& data = *static_cast<std::string*>(userp);
  const size_t bytes = size * nmemb;
  if (data.size() + bytes > strict_max_answer) {
    return 0;  // makes curl abort with CURLE_WRITE_ERROR
  }
  data.append(static_cast<char*>(buf), bytes);
  return bytes;
}

// Strict-mode trace: only curl's informational lines that start with one of these, so no
// header, body, cookie, proxy credential or full URL can reach the connection log.
constexpr const char* trace_prefixes[] = {
    "Trying", "Connected to", "connect to", "Failed to connect", "Could not resolve", "Host ",
    "ALPN", "SSL", "TLS", "successfully set certificate", "CAfile", "CApath", "Server certificate",
    "subject:", "issuer:", "start date", "expire date", "subjectAltName", "common name", "Operation timed out",
    "Connection timed out", "Recv failure", "Send failure", "OpenSSL", "schannel", "mbedTLS", "BoringSSL", "Closing",
};
constexpr size_t max_trace = 8 * 1024;

int trace_text(CURL*, curl_infotype type, char* data, size_t size, void* userp) {
  if (type != CURLINFO_TEXT) {
    return 0;  // never headers, bodies or raw TLS bytes
  }
  auto& trace = *static_cast<std::string*>(userp);
  std::string_view line(data, size);
  while (!line.empty() && (line.front() == ' ' || line.front() == '*')) {
    line.remove_prefix(1);
  }
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
    line.remove_suffix(1);
  }
  for (const char* prefix : trace_prefixes) {
    if (line.substr(0, std::strlen(prefix)) == prefix) {
      if (trace.size() + line.size() + 1 <= max_trace) {
        trace.append(line).append("\n");
      }
      break;
    }
  }
  return 0;
}

size_t read_from_stream(char* buffer, size_t size, size_t count, void* reader) {
  const long got = (*static_cast<const http_session::body_reader*>(reader))(buffer, size * count);
  return got < 0 ? CURL_READFUNC_ABORT : static_cast<size_t>(got);
}

int abort_when_asked(void* flag, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<const std::atomic<bool>*>(flag)->load() ? 1 : 0;
}

double info_ms(CURL* curl, CURLINFO what) {
  curl_off_t us = 0;
  curl_easy_getinfo(curl, what, &us);
  return static_cast<double>(us) / 1000.0;
}

// One line after a strict request: what failed where, and how long each phase took.
std::string request_summary(CURL* curl, CURLcode res, const char* errbuf) {
  long http = 0, verify = 0, os_errno = 0;
  char* ip = nullptr;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http);
  curl_easy_getinfo(curl, CURLINFO_SSL_VERIFYRESULT, &verify);
  curl_easy_getinfo(curl, CURLINFO_OS_ERRNO, &os_errno);
  curl_easy_getinfo(curl, CURLINFO_PRIMARY_IP, &ip);
  return std::format("result: curl {} ({}{}{}) http {} verify {} errno {} ip {} dns {:.0f} ms connect {:.0f} ms tls {:.0f} ms total {:.0f} ms\n",
                     static_cast<int>(res), curl_easy_strerror(res), errbuf[0] ? ": " : "", errbuf, http, verify,
                     os_errno, ip ? ip : "-", info_ms(curl, CURLINFO_NAMELOOKUP_TIME_T),
                     info_ms(curl, CURLINFO_CONNECT_TIME_T), info_ms(curl, CURLINFO_APPCONNECT_TIME_T),
                     info_ms(curl, CURLINFO_TOTAL_TIME_T));
}

bool curl_version_ssl() {
  curl_version_info_data *data = curl_version_info(CURLVERSION_NOW);
  return data->features & CURL_VERSION_SSL;
}

} // namespace

std::string http_session::transport_info() {
  const curl_version_info_data* v = curl_version_info(CURLVERSION_NOW);
  std::string info = std::string("libcurl ") + v->version + ", " + (v->ssl_version ? v->ssl_version : "no TLS");
#ifdef ANDROID
  info += ", CA: " + android_ca_bundle().summary;
#elif defined(KOBO)
  info += std::string(", CA: ") + (kobo_ca_file() ? kobo_ca_file() : "none found");
#else
  info += ", CA: libcurl default";
#endif
  return info;
}

bool http_session::ssl_available_impl() {
  static bool ssl = curl_version_ssl(); // thread safe since C++11
  return ssl;
}

std::string http_session::request_impl(const std::string& url, const optional_string& post_data, const optional_string& content_type) const {
  static constexpr char protocols[] = "http,https";
  static constexpr char strict_protocols[] = "https";
  last_status = 0;
  last_retry_after = 0;
  try {
    curl.setopt(CURLOPT_URL, url.c_str());
    curl.setopt(CURLOPT_IPRESOLVE, CURL_IPRESOLVE_WHATEVER);

    struct curl_slist* headers = nullptr;
    if (post_data) {
        curl.setopt(CURLOPT_POST, 1L);
        if (strict() && body_stream) {
            // the body comes piece by piece from the reader, chunked: never whole in memory
            curl.setopt(CURLOPT_POSTFIELDS, nullptr);
            curl.setopt(CURLOPT_POSTFIELDSIZE, -1L);
            curl.setopt(CURLOPT_READFUNCTION, read_from_stream);
            curl.setopt(CURLOPT_READDATA, const_cast<body_reader*>(body_stream));
        } else {
            curl.setopt(CURLOPT_POSTFIELDS, post_data->c_str());
            curl.setopt(CURLOPT_POSTFIELDSIZE, static_cast<long>(post_data->size()));
        }
        if (content_type) {
            std::string ct = "Content-Type: ";
            ct += *content_type;
            headers = curl_slist_append(headers, ct.c_str());
        }
    } else {
        curl.setopt(CURLOPT_HTTPGET, 1L);
    }
    if (strict()) {
      for (const auto& h : extra_headers) {
        if (h.find_first_of("\r\n") != std::string::npos) {
          curl_slist_free_all(headers);
          throw std::runtime_error("bad header");  // never a second header smuggled in
        }
        headers = curl_slist_append(headers, h.c_str());
      }
      // curl would add "Expect: 100-continue" to a large body and wait for the server
      headers = curl_slist_append(headers, "Expect:");
    }
    curl.setopt(CURLOPT_HTTPHEADER, headers);
    
    curl.setopt(CURLOPT_FOLLOWLOCATION, strict() ? 0L : 1L);
    curl.setopt(CURLOPT_PROTOCOLS_STR, strict() ? strict_protocols : protocols);
    curl.setopt(CURLOPT_REDIR_PROTOCOLS_STR, strict() ? strict_protocols : protocols);
    curl.setopt(CURLOPT_USERAGENT, LKFORK "/" LKVERSION "." LKRELEASE);
    curl.setopt(CURLOPT_MAXREDIRS, 5L);

#ifndef NDEBUG
    // the verbose log would print request headers and bodies
    curl.setopt(CURLOPT_VERBOSE, strict() ? 0L : 1L);
#endif

#ifdef KOBO
    /* no TLS certificate validation because Kobos usually don't
	   have the correct date/time in the real-time clock, which
	   causes the certificate validation to fail */
    curl.setopt(CURLOPT_SSL_VERIFYPEER, 0L);
#endif
    if (strict()) {
      // also on Kobo: a wrong clock makes the request fail, never pass unverified
      curl.setopt(CURLOPT_SSL_VERIFYPEER, 1L);
      curl.setopt(CURLOPT_SSL_VERIFYHOST, 2L);
      // answers of the sync API are small
      curl.setopt(CURLOPT_MAXFILESIZE, static_cast<long>(strict_max_answer));
      // no SIGALRM for DNS timeouts: several threads use curl, and Kobo's has no threaded resolver
      curl.setopt(CURLOPT_NOSIGNAL, 1L);
#ifdef ANDROID
      const std::string& bundle = android_ca_bundle().pem;
      curl_blob blob = {const_cast<char*>(bundle.data()), bundle.size(), CURL_BLOB_COPY};
      curl.setopt(CURLOPT_CAINFO_BLOB, &blob);
#endif
#ifdef KOBO
      const char* ca_file = kobo_ca_file();
      if (!ca_file) {
        curl.setopt(CURLOPT_HTTPHEADER, nullptr);  // the handle is reused: no pointer to freed memory
        curl_slist_free_all(headers);  // it may hold a bearer token
        throw std::runtime_error("no certificate store");  // fails closed, never unverified
      }
      curl.setopt(CURLOPT_CAINFO, ca_file);
#endif
    }

    char errbuf[CURL_ERROR_SIZE] = "";
    if (strict()) {
      curl.setopt(CURLOPT_ERRORBUFFER, errbuf);
      curl.setopt(CURLOPT_DEBUGFUNCTION, trace_text);
      curl.setopt(CURLOPT_DEBUGDATA, &last_trace);
      curl.setopt(CURLOPT_VERBOSE, 1L);  // goes only to trace_text, which keeps the allowlisted lines
    }

    std::string response;
    curl.setopt(CURLOPT_WRITEFUNCTION, strict() ? data_write_to_string_capped : data_write_to_string);
    curl.setopt(CURLOPT_WRITEDATA, &response);

    // Set timeout to prevent indefinite hangs during shutdown
    // 30 seconds total timeout; 15 in strict mode, so jobs end quickly at shutdown
    curl.setopt(CURLOPT_TIMEOUT, strict() ? (timeout_s > 0 ? timeout_s : 15L) : 30L);
    if (strict() && abort_flag) {
      curl.setopt(CURLOPT_NOPROGRESS, 0L);
      curl.setopt(CURLOPT_XFERINFOFUNCTION, abort_when_asked);
      curl.setopt(CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(abort_flag));
    }
    if (strict()) {
      // an upload that stays under about 1 KB/s for 30 s is given up (docs/specs/flight-sync.md, rule 7);
      // set on every request, as the handle is reused: 0 turns it off for the short ones
      const bool upload = timeout_s > 15;
      curl.setopt(CURLOPT_LOW_SPEED_LIMIT, upload ? 1000L : 0L);
      curl.setopt(CURLOPT_LOW_SPEED_TIME, upload ? 30L : 0L);
    }
    curl.setopt(CURLOPT_CONNECTTIMEOUT, 10L);  // 10 seconds connection timeout

    CURLcode res = curl.perform();

    if (strict()) {
      curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &last_status);
      curl_off_t retry = 0;
      curl_easy_getinfo(curl.get(), CURLINFO_RETRY_AFTER, &retry);
      last_retry_after = static_cast<long>(retry);
      last_trace += request_summary(curl.get(), res, errbuf);
      // the handle is reused: drop pointers to this frame
      curl.setopt(CURLOPT_READFUNCTION, nullptr);
      curl.setopt(CURLOPT_READDATA, nullptr);
      curl.setopt(CURLOPT_NOPROGRESS, 1L);
      curl.setopt(CURLOPT_XFERINFOFUNCTION, nullptr);
      curl.setopt(CURLOPT_XFERINFODATA, nullptr);
      curl.setopt(CURLOPT_VERBOSE, 0L);
      curl.setopt(CURLOPT_DEBUGFUNCTION, nullptr);
      curl.setopt(CURLOPT_DEBUGDATA, nullptr);
      curl.setopt(CURLOPT_ERRORBUFFER, nullptr);
    }

    if (headers) {
      curl.setopt(CURLOPT_HTTPHEADER, nullptr);
      curl_slist_free_all(headers);
    }

    if (res != CURLE_OK) {
      throw std::runtime_error(errbuf[0] ? errbuf : curl_easy_strerror(res));
    }

    return response;
  }
  catch (std::exception& e) {
    // a throw before the transfer leaves the reused handle pointing at this call's reader: drop it
    curl.setopt(CURLOPT_READFUNCTION, nullptr);
    curl.setopt(CURLOPT_READDATA, nullptr);
    last_failure = e.what();
    if (last_error != e.what()) {
      last_error = e.what();
      auto error = std::format("request failed: <{}> : {}\n", url, e.what());
#ifdef ANDROID
      __android_log_print(ANDROID_LOG_ERROR, "LK8000", "%s", error.c_str());
#else
      fprintf(stderr, "%s", error.c_str());
#endif
    }
  }
  return {};
}
