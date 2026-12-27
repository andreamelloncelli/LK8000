/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

#include "FlightIndex.h"

#ifndef UNICODE

#include <sys/stat.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include "utils/filesystem.h"
#include "utils/hmac_sha2.h"

namespace soarsync {

namespace {

constexpr size_t kChunk = 64 * 1024;

struct FileCloser {
  void operator()(FILE* f) const {
    if (f) {
      fclose(f);
    }
  }
};

bool IsHex64(const std::string& s) {
  return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

}  // namespace

std::string ToHex(const unsigned char* digest, size_t size) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(size * 2);
  for (size_t i = 0; i < size; ++i) {
    out.push_back(kDigits[digest[i] >> 4]);
    out.push_back(kDigits[digest[i] & 0x0F]);
  }
  return out;
}

std::string Sha256Text(const std::string& bytes) {
  sha256_ctx ctx;
  sha256_init(&ctx);
  sha256_update(&ctx, reinterpret_cast<const unsigned char*>(bytes.data()), static_cast<unsigned int>(bytes.size()));
  unsigned char digest[SHA256_DIGEST_SIZE];
  sha256_final(&ctx, digest);
  return ToHex(digest, SHA256_DIGEST_SIZE);
}

std::optional<std::string> Sha256File(const std::string& path) {
  std::unique_ptr<FILE, FileCloser> file(fopen(path.c_str(), "rb"));
  if (!file) {
    return std::nullopt;
  }
  sha256_ctx ctx;
  sha256_init(&ctx);
  std::vector<unsigned char> buffer(kChunk);
  size_t read = 0;
  while ((read = fread(buffer.data(), 1, buffer.size(), file.get())) > 0) {
    sha256_update(&ctx, buffer.data(), static_cast<unsigned int>(read));
  }
  if (ferror(file.get())) {
    return std::nullopt;
  }
  unsigned char digest[SHA256_DIGEST_SIZE];
  sha256_final(&ctx, digest);
  return ToHex(digest, SHA256_DIGEST_SIZE);
}

bool IsIgcName(const std::string& name) {
  if (name.size() < 5) {
    return false;
  }
  std::string ext = name.substr(name.size() - 4);
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
  return ext == ".igc";
}

void HashCache::Parse(const std::string& text) {
  entries.clear();
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream fields(line);
    FlightFile f;
    std::string size, mtime;
    if (!std::getline(fields, f.name, '\t') || !std::getline(fields, size, '\t') ||
        !std::getline(fields, mtime, '\t') || !std::getline(fields, f.sha256)) {
      continue;
    }
    if (f.name.empty() || !IsHex64(f.sha256)) {
      continue;
    }
    try {
      f.size = std::stoull(size);
      f.mtime = std::stoll(mtime);
    }
    catch (...) {
      continue;
    }
    entries[f.name] = f;
  }
}

std::string HashCache::Serialise() const {
  std::ostringstream out;
  for (const auto& [name, f] : entries) {
    out << f.name << '\t' << f.size << '\t' << f.mtime << '\t' << f.sha256 << '\n';
  }
  return out.str();
}

bool HashCache::Load(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  std::ostringstream text;
  text << in.rdbuf();
  Parse(text.str());
  return true;
}

bool HashCache::Save(const std::string& path) const {
  if (path.empty()) {
    return false;  // a kind without a cache (aircraft): nothing written, never a stray file
  }
  // Written to a temporary file then renamed, so a crash never leaves half a cache.
  const std::string tmp = path + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      return false;
    }
    out << Serialise();
    if (!out) {
      return false;
    }
  }
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

const FlightFile* HashCache::Find(const std::string& name, uint64_t size, int64_t mtime) const {
  auto it = entries.find(name);
  if (it == entries.end() || it->second.size != size || it->second.mtime != mtime) {
    return nullptr;
  }
  return &it->second;
}

void HashCache::Put(const FlightFile& file) {
  entries[file.name] = file;
}

void HashCache::KeepOnly(const std::vector<std::string>& names) {
  const std::set<std::string> keep(names.begin(), names.end());
  for (auto it = entries.begin(); it != entries.end();) {
    it = keep.count(it->first) ? std::next(it) : entries.erase(it);
  }
}

std::vector<FlightFile> ScanFlights(const std::string& folder, HashCache& cache, int64_t now, size_t* hashed,
                                    const ScanOptions& options) {
  std::vector<FlightFile> out;
  std::vector<std::string> seen;
  size_t count = 0;
  const std::string pattern = folder + "/*.igc";  // matched without regard to letter case
  for (lk::filesystem::directory_iterator it(pattern.c_str()); it; ++it) {
    if (options.stopped && options.stopped()) {
      break;
    }
    if (it.isDirectory() || !IsIgcName(it.getName())) {
      continue;
    }
    const std::string name = it.getName();
    const std::string path = folder + "/" + name;
    struct stat st = {};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
      continue;  // a pipe or a device would block the hashing
    }
    const int64_t mtime = static_cast<int64_t>(st.st_mtime);
    const int64_t age = now - mtime;
    if (age >= 0 && age < kSettleSeconds && mtime > options.closed_through) {
      if (options.young) {
        ++*options.young;
      }
      continue;  // probably still being written
    }
    seen.push_back(name);
    const uint64_t size = static_cast<uint64_t>(st.st_size);
    if (size > kMaxScannedBytes || mtime < options.listed_from) {
      continue;
    }
    if (const FlightFile* known = cache.Find(name, size, mtime)) {
      out.push_back(*known);
      continue;
    }
    auto sha = Sha256File(path);
    if (!sha) {
      continue;
    }
    FlightFile f{name, size, mtime, *sha, false, {}};
    cache.Put(f);
    out.push_back(f);
    ++count;
  }
  if (!(options.stopped && options.stopped())) {
    cache.KeepOnly(seen);  // a scan that ended early has not seen every file
  }
  std::sort(out.begin(), out.end(), [](const FlightFile& a, const FlightFile& b) { return a.name < b.name; });
  if (hashed) {
    *hashed = count;
  }
  return out;
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <cstdlib>
#include <ctime>
#include <unistd.h>
#include <utime.h>

TEST_CASE("SoarSync flight index") {
  using namespace soarsync;

  SUBCASE("sha256 of a known text") {
    unsigned char digest[SHA256_DIGEST_SIZE];
    const char* text = "abc";
    sha256(reinterpret_cast<const unsigned char*>(text), 3, digest);
    CHECK(ToHex(digest, SHA256_DIGEST_SIZE) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  }

  SUBCASE("igc names") {
    CHECK(IsIgcName("2026-04-16-NAV-000001-01.IGC"));
    CHECK(IsIgcName("flight.igc"));
    CHECK_FALSE(IsIgcName("flight.igc.tmp"));
    CHECK_FALSE(IsIgcName(".igc"));
  }

  SUBCASE("cache round trip, change detection and bad lines") {
    HashCache cache;
    const std::string hash(64, 'a');
    cache.Put({"a.igc", 10, 100, hash, false, {}});
    HashCache again;
    again.Parse(cache.Serialise() + "broken line\nb.igc\tx\t1\t" + hash + "\nc.igc\t1\t1\tnothex\n");
    CHECK(again.Size() == 1);
    CHECK(again.Find("a.igc", 10, 100) != nullptr);
    CHECK(again.Find("a.igc", 11, 100) == nullptr);
    CHECK(again.Find("a.igc", 10, 101) == nullptr);
    again.KeepOnly({});
    CHECK(again.Size() == 0);
  }

  SUBCASE("scan hashes new closed files once and skips young ones") {
    char tmpl[] = "/tmp/soarsync-XXXXXX";
    REQUIRE(mkdtemp(tmpl) != nullptr);
    const std::string dir = tmpl;
    const auto write = [&](const std::string& name, const std::string& text) {
      std::ofstream(dir + "/" + name, std::ios::binary) << text;
    };
    write("old.igc", "abc");
    write("notes.txt", "x");
    const int64_t later = static_cast<int64_t>(time(nullptr)) + 3600;
    HashCache cache;
    size_t hashed = 0;
    auto files = ScanFlights(dir, cache, later, &hashed);
    REQUIRE(files.size() == 1);
    CHECK(files[0].sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hashed == 1);
    files = ScanFlights(dir, cache, later, &hashed);
    CHECK(hashed == 0);
    // A file written just now is left for the next scan.
    files = ScanFlights(dir, cache, static_cast<int64_t>(time(nullptr)), &hashed);
    CHECK(files.empty());
    CHECK(cache.Save(dir + "/cache.tsv"));
    HashCache loaded;
    CHECK(loaded.Load(dir + "/cache.tsv"));
    CHECK(loaded.Size() == 0);  // the scan above kept only settled files: none
    std::remove((dir + "/old.igc").c_str());
    std::remove((dir + "/notes.txt").c_str());
    std::remove((dir + "/cache.tsv").c_str());
    rmdir(dir.c_str());
  }

  SUBCASE("a file the logger has closed is listed at once; a younger one waits and is counted (problem 19)") {
    char tmpl[] = "/tmp/soarsync-XXXXXX";
    REQUIRE(mkdtemp(tmpl) != nullptr);
    const std::string dir = tmpl;
    const int64_t t = static_cast<int64_t>(time(nullptr)) - 30;
    const auto write = [&](const std::string& name, const std::string& text, int64_t mtime) {
      std::ofstream(dir + "/" + name, std::ios::binary) << text;
      struct utimbuf times = {static_cast<time_t>(mtime), static_cast<time_t>(mtime)};
      utime((dir + "/" + name).c_str(), &times);
    };
    write("closed.igc", "abc", t);      // closed by the logger at t
    write("after.igc", "def", t + 5);   // written after the close: may still be written
    HashCache cache;
    size_t young = 0;
    ScanOptions options;
    options.closed_through = t;
    options.young = &young;
    const auto files = ScanFlights(dir, cache, t + 10, nullptr, options);
    REQUIRE(files.size() == 1);
    CHECK(files[0].name == "closed.igc");
    CHECK(young == 1);
    // without a known close, both are too young, and both are counted
    young = 0;
    ScanOptions plain;
    plain.young = &young;
    CHECK(ScanFlights(dir, cache, t + 10, nullptr, plain).empty());
    CHECK(young == 2);
    std::remove((dir + "/closed.igc").c_str());
    std::remove((dir + "/after.igc").c_str());
    rmdir(dir.c_str());
  }
}
#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
