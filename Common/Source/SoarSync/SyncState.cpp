/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: the state file of a folder, see SyncState.h. Its format is fixed: a phone that updates
// LK8000 must not hash or check its archive again (file-sync.md, Kept apart per kind).

#include "SyncState.h"

#ifndef UNICODE

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

namespace soarsync {

namespace {

const char* KindCode(SyncState::Kind k) {
  return k == SyncState::Kind::Confirmed ? "c" : k == SyncState::Kind::Rejected ? "r" : "p";
}

}  // namespace

void SyncState::Parse(const std::string& text) {
  entries.clear();
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    std::istringstream fields(line);
    std::string first;
    fields >> first;
    if (first == "since") {
      fields >> since;
    } else if (first == "next") {
      fields >> next_run;
    } else if (first == "full") {
      fields >> full_check;
    } else if (first == "scope") {
      int refused = 0;
      fields >> refused;
      scope_refused = refused == 1;
    } else if (first.size() == 64) {
      std::string kind;
      Entry e;
      if (fields >> kind >> e.failures >> e.next_try) {
        e.kind = kind == "c" ? Kind::Confirmed : kind == "r" ? Kind::Rejected : Kind::Pending;
        entries[first] = e;
      }
    }
  }
}

std::string SyncState::Serialise() const {
  std::ostringstream out;
  out << "since " << since << "\nnext " << next_run << "\nfull " << full_check << "\n";
  if (scope_refused) {
    out << "scope 1\n";
  }
  for (const auto& [sha, e] : entries) {
    out << sha << ' ' << KindCode(e.kind) << ' ' << e.failures << ' ' << e.next_try << '\n';
  }
  return out.str();
}

bool SyncState::Load(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    return false;
  }
  std::stringstream text;
  text << in.rdbuf();
  Parse(text.str());
  return true;
}

bool SyncState::Save(const std::string& path) const {
  if (path.empty()) {
    return false;
  }
  const std::string tmp = path + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    out << Serialise();
    if (!out) {
      return false;
    }
  }
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

SyncState::Entry SyncState::Get(const std::string& sha256) const {
  auto it = entries.find(sha256);
  return it == entries.end() ? Entry{} : it->second;
}

void SyncState::KeepOnly(const std::vector<std::string>& hashes) {
  std::set<std::string> keep(hashes.begin(), hashes.end());
  for (auto it = entries.begin(); it != entries.end();) {
    it = keep.count(it->first) ? std::next(it) : entries.erase(it);
  }
}

void SyncState::ClampWaits(int64_t now) {
  full_check = std::min(full_check, now);  // a check done under a clock far ahead must not block the next one
  next_run = std::min(next_run, now + kMaxWaitS);
  for (auto& [sha, e] : entries) {
    e.next_try = std::min(e.next_try, now + kMaxWaitS);
  }
}

}  // namespace soarsync

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

using namespace soarsync;

TEST_CASE("SoarSync state file") {
  SUBCASE("state file round trip ignores broken lines") {
    SyncState state;
    state.since = 10;
    state.next_run = 20;
    state.Set(std::string(64, 'a'), {SyncState::Kind::Confirmed, 0, 0});
    state.Set(std::string(64, 'b'), {SyncState::Kind::Pending, 2, 99});
    SyncState again;
    again.Parse(state.Serialise() + "garbage\nshort p 1 1\n");
    CHECK(again.since == 10);
    CHECK(again.next_run == 20);
    CHECK(again.Get(std::string(64, 'a')).kind == SyncState::Kind::Confirmed);
    CHECK(again.Get(std::string(64, 'b')).failures == 2);
    CHECK(again.Get(std::string(64, 'b')).next_try == 99);
    CHECK(again.Serialise() == state.Serialise());
  }


  SUBCASE("a state file written by the flight sync before the split reads the same") {
    // as written by 786b4dfd7 (feature/soar-sync, 2026-12-26): the format must never change
    const std::string old = "since 1900000000\nnext 0\nfull 1900000100\n" + std::string(64, 'a') + " c 0 0\n" +
                            std::string(64, 'b') + " r 0 0\n" + std::string(64, 'c') + " p 2 1900000200\n";
    SyncState state;
    state.Parse(old);
    CHECK(state.since == 1900000000);
    CHECK(state.full_check == 1900000100);
    CHECK(state.Get(std::string(64, 'a')).kind == SyncState::Kind::Confirmed);
    CHECK(state.Get(std::string(64, 'b')).kind == SyncState::Kind::Rejected);
    CHECK(state.Get(std::string(64, 'c')).failures == 2);
    CHECK(state.Get(std::string(64, 'c')).next_try == 1900000200);
    CHECK(state.Serialise() == old);
  }
}
#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
