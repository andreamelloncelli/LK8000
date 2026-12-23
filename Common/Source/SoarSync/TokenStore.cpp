/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: token store, see TokenStore.h.

#include "TokenStore.h"

#ifndef UNICODE

#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <sys/stat.h>
#include <unistd.h>
#include <nlohmann/json.hpp>

#include "LocalPath.h"
#ifdef ANDROID
#include "Android/LK8000Activity.h"
#endif

namespace soarsync {

std::string SerialiseLink(const StoredLink& link) {
  nlohmann::json json = {
      {"version", 1}, {"origin", link.origin}, {"refresh_token", link.refresh_token}, {"account_name", link.account_name}};
  return json.dump();
}

std::optional<StoredLink> ParseLink(std::string_view text) {
  auto json = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
  if (json.is_discarded() || !json.is_object()) {
    return std::nullopt;
  }
  auto text_of = [&](const char* key) {
    auto it = json.find(key);
    return (it != json.end() && it->is_string()) ? it->get<std::string>() : std::string();
  };
  StoredLink link{text_of("origin"), text_of("refresh_token"), text_of("account_name")};
  if (link.origin.rfind("https://", 0) != 0 || link.refresh_token.empty()) {
    return std::nullopt;
  }
  return link;
}

bool SaveLink(const std::string& path, const StoredLink& link) {
  const std::string tmp = path + ".tmp";
  const std::string data = SerialiseLink(link);
  // Created owner-only from the start, so the token is never readable by others, not even briefly.
  ::unlink(tmp.c_str());
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_TRUNC, S_IRUSR | S_IWUSR);
  if (fd < 0) {
    return false;
  }
  bool ok = ::write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size());
  ok = (::fsync(fd) == 0) && ok;
  ok = (::close(fd) == 0) && ok;
  if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  return true;
}

std::optional<StoredLink> LoadLink(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (text.size() > 16 * 1024) {
    return std::nullopt;
  }
  return ParseLink(text);
}

bool ForgetLink(const std::string& path) {
  return std::remove(path.c_str()) == 0;
}

std::optional<StoredLink> LinkFor(const std::string& path, std::string_view origin) {
  auto link = LoadLink(path);
  if (link && link->origin == origin) {
    return link;
  }
  return std::nullopt;
}

std::string LinkPath() {
#ifdef ANDROID
  if (auto* activity = LK8000Activity::Get()) {
    const std::string dir = activity->GetPrivateFilesDir();
    if (!dir.empty()) {
      return dir + "/soarsync-link.json";
    }
  }
  return {};
#else
  // In the LK8000 home folder, next to (not inside) _Configuration with the profiles.
  TCHAR path[1024];
  LocalPath(path, _T("soarsync-link.json"));
  return path;
#endif
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <cstdlib>

TEST_CASE("SoarSync token store") {
  using namespace soarsync;
  char tmpl[] = "/tmp/soarsync-token-XXXXXX";
  REQUIRE(mkdtemp(tmpl) != nullptr);
  const std::string path = std::string(tmpl) + "/link.json";

  const StoredLink link{"https://soar.example.org", "sst_r_abc", "pilot-01"};
  REQUIRE(SaveLink(path, link));

  struct stat st {};
  REQUIRE(::stat(path.c_str(), &st) == 0);
  CHECK((st.st_mode & 0777) == 0600);

  auto loaded = LoadLink(path);
  REQUIRE(loaded);
  CHECK(loaded->refresh_token == "sst_r_abc");
  CHECK(loaded->account_name == "pilot-01");
  CHECK(LinkFor(path, "https://soar.example.org"));
  CHECK_FALSE(LinkFor(path, "https://other.example.org"));

  CHECK_FALSE(ParseLink(R"({"origin":"http://soar.example.org","refresh_token":"x"})"));
  CHECK_FALSE(ParseLink("garbage"));

  CHECK(ForgetLink(path));
  CHECK_FALSE(LoadLink(path));
  ::rmdir(tmpl);
}

#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
