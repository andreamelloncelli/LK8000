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
// once into a single bundle.
const std::string& android_ca_bundle() {
  static const std::string bundle = []() {
    std::string pem;
    if (DIR* dir = opendir("/system/etc/security/cacerts")) {
      while (dirent* entry = readdir(dir)) {
        if (entry->d_name[0] == '.') {
          continue;
        }
        std::ifstream in(std::string("/system/etc/security/cacerts/") + entry->d_name, std::ios::binary);
        pem.append(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        pem += '\n';
      }
      closedir(dir);
    }
    return pem;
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

bool curl_version_ssl() {
  curl_version_info_data *data = curl_version_info(CURLVERSION_NOW);
  return data->features & CURL_VERSION_SSL;
}

} // namespace

bool http_session::ssl_available_impl() {
  static bool ssl = curl_version_ssl(); // thread safe since C++11
  return ssl;
}

std::string http_session::request_impl(const std::string& url, const optional_string& post_data, const optional_string& content_type) const {
  static constexpr char protocols[] = "http,https";
  static constexpr char strict_protocols[] = "https";
  try {
    curl.setopt(CURLOPT_URL, url.c_str());
    curl.setopt(CURLOPT_IPRESOLVE, CURL_IPRESOLVE_WHATEVER);

    struct curl_slist* headers = nullptr;
    if (post_data) {
        curl.setopt(CURLOPT_POST, 1L);
        curl.setopt(CURLOPT_POSTFIELDS, post_data->c_str());
        curl.setopt(CURLOPT_POSTFIELDSIZE, static_cast<long>(post_data->size()));
        if (content_type) {
            std::string ct = "Content-Type: ";
            ct += *content_type;
            headers = curl_slist_append(headers, ct.c_str());
        }
    } else {
        curl.setopt(CURLOPT_HTTPGET, 1L);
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
      const std::string& bundle = android_ca_bundle();
      curl_blob blob = {const_cast<char*>(bundle.data()), bundle.size(), CURL_BLOB_COPY};
      curl.setopt(CURLOPT_CAINFO_BLOB, &blob);
#endif
#ifdef KOBO
      const char* ca_file = kobo_ca_file();
      if (!ca_file) {
        throw std::runtime_error("no certificate store");  // fails closed, never unverified
      }
      curl.setopt(CURLOPT_CAINFO, ca_file);
#endif
    }

    std::string response;
    curl.setopt(CURLOPT_WRITEFUNCTION, strict() ? data_write_to_string_capped : data_write_to_string);
    curl.setopt(CURLOPT_WRITEDATA, &response);

    // Set timeout to prevent indefinite hangs during shutdown
    // 30 seconds total timeout; 15 in strict mode, so jobs end quickly at shutdown
    curl.setopt(CURLOPT_TIMEOUT, strict() ? 15L : 30L);
    curl.setopt(CURLOPT_CONNECTTIMEOUT, 10L);  // 10 seconds connection timeout

    CURLcode res = curl.perform();

    if (headers) {
      curl.setopt(CURLOPT_HTTPHEADER, nullptr);
      curl_slist_free_all(headers);
    }

    if (res != CURLE_OK) {
      throw std::runtime_error(curl_easy_strerror(res));
    }

    return response;
  }
  catch (std::exception& e) {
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

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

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

#endif  // DOCTEST_CONFIG_DISABLE
