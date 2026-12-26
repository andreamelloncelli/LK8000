/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync, tests only: a pretend Soar Studio that answers by path and records every call, a temporary
// folder with files of chosen times, and a SyncEnv wired to both. Included by the doctests of FileSync.cpp.

#ifndef SOARSYNC_SYNCTESTSUPPORT_H
#define SOARSYNC_SYNCTESTSUPPORT_H

#include <doctest/doctest.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include <zlib.h>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "DevicePairing.h"
#include "AircraftSync.h"
#include "FlightSync.h"
#include "TokenStore.h"
#include "utils/hmac_sha2.h"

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
  // aircraft (aircraft.md, The wire): name -> content kept per device; a flights:write token is refused
  std::string scope = "files:write";
  std::map<std::string, std::string> aircraft;  // name -> bytes

  static std::string PercentDecode(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '%' && i + 2 < text.size()) {
        out.push_back(static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16)));
        i += 2;
      } else {
        out.push_back(text[i]);
      }
    }
    return out;
  }

  HttpAnswer Refused() const {
    HttpAnswer a;
    a.status = 403;
    a.body = nlohmann::json{{"error", "insufficient_scope"}, {"message", "pair again"}}.dump();
    return a;
  }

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
      if (url.find(kAircraftCheckPath) != std::string::npos) {
        calls.push_back("aircraft check");
        if (scope != "files:write") {
          return Refused();
        }
        auto json = nlohmann::json::parse(body);
        nlohmann::json missing = nlohmann::json::array();
        for (const auto& f : json["files"]) {
          auto it = aircraft.find(f["name"].get<std::string>());
          if (it == aircraft.end() || Sha256Hex(it->second) != f["sha256"].get<std::string>()) {
            missing.push_back(f);
          }
        }
        a.status = 200;
        a.body = nlohmann::json{{"missing", missing}}.dump();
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
    return [this](const std::string& url, const std::vector<std::string>& headers, const BodyReader& body, const std::string&,
                  long) {
      HttpAnswer a;
      std::string sha;
      std::string name;
      bool gzip = false;
      for (const auto& h : headers) {
        if (h.rfind("X-Soar-Sha256: ", 0) == 0) {
          sha = h.substr(15);
        }
        if (h.rfind("X-Soar-Name: ", 0) == 0) {
          name = PercentDecode(h.substr(13));
        }
        gzip = gzip || h == "Content-Encoding: gzip";
      }
      if (url.size() >= kAircraftUploadPath.size() && url.compare(url.size() - kAircraftUploadPath.size(), std::string::npos, kAircraftUploadPath) == 0) {
        std::string bytes;
        char piece[1000];
        for (long n; (n = body(piece, sizeof(piece))) > 0;) {
          bytes.append(piece, static_cast<size_t>(n));
        }
        calls.push_back("aircraft upload " + name);
        upload_headers.push_back(headers);
        if (scope != "files:write") {
          return Refused();
        }
        if (name.empty() || Sha256Hex(bytes) != sha) {
          a.status = name.empty() ? 400 : 422;
          return a;
        }
        const bool same = aircraft.count(name) && aircraft[name] == bytes;
        aircraft[name] = bytes;
        a.status = same ? 200 : 201;
        return a;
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
  env.kind = &FlightKind();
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

#endif  // SOARSYNC_SYNCTESTSUPPORT_H
