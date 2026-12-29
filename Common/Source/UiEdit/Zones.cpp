/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): the zone registry, double-buffered per frame, and the
// draw thread's current zone.

#include "Zones.h"
#include <algorithm>
#include <mutex>

namespace UiEdit {

void ZoneRect::Extend(int x, int y, int cx, int cy) {
  if (cx <= 0 || cy <= 0) {
    return;
  }
  if (!valid) {
    *this = {true, x, y, x + cx, y + cy};
    return;
  }
  left = std::min(left, x);
  top = std::min(top, y);
  right = std::max(right, x + cx);
  bottom = std::max(bottom, y + cy);
}

bool ZoneRect::Contains(int x, int y, int margin) const {
  return valid && x >= left - margin && x < right + margin && y >= top - margin && y < bottom + margin;
}

void ZoneRegistry::StartFrame() {
  building = {};
}

void ZoneRegistry::EndFrame() {
  const std::lock_guard lock(mutex);
  published = building;
}

void ZoneRegistry::Record(Zone zone, int x, int y, int cx, int cy, const ClipBox* clip) {
  if (zone == Zone::None || zone >= Zone::Count) {
    return;
  }
  int left = x, top = y, right = x + cx, bottom = y + cy;
  if (clip) {
    left = std::max(left, clip->left);
    top = std::max(top, clip->top);
    right = std::min(right, clip->right);
    bottom = std::min(bottom, clip->bottom);
  }
  building[static_cast<size_t>(zone)].Extend(left, top, right - left, bottom - top);
}

Zone ZoneRegistry::Hit(int x, int y, int margin) const {
  const std::lock_guard lock(mutex);
  if (published[static_cast<size_t>(Zone::StripeName)].Contains(x, y, margin)) {
    return Zone::StripeName;
  }
  Zone best = Zone::None;
  long best_area = 0;
  for (size_t i = 0; i < published.size(); ++i) {
    const ZoneRect& r = published[i];
    if (r.Contains(x, y, margin) && (best == Zone::None || r.Area() < best_area)) {
      best = static_cast<Zone>(i);
      best_area = r.Area();
    }
  }
  return best;
}

ZoneRegistry& Registry() {
  static ZoneRegistry registry;
  return registry;
}

FrameScope::FrameScope() {
  Registry().StartFrame();
}

FrameScope::~FrameScope() {
  Registry().EndFrame();
}

namespace {
thread_local Zone current_zone = Zone::None;
}

void SetZone(Zone zone) {
  current_zone = zone;
}

Zone CurrentZone() {
  return current_zone;
}

ZoneScope::ZoneScope(Zone zone) : saved(current_zone) {
  current_zone = zone;
}

ZoneScope::~ZoneScope() {
  current_zone = saved;
}

}  // namespace UiEdit

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

using UiEdit::Zone;

TEST_CASE("UiEdit zone registry") {
  UiEdit::ZoneRegistry reg;

  SUBCASE("only an ended frame is hit, and a new frame keeps the old one until it ends") {
    reg.StartFrame();
    reg.Record(Zone::TopLeft, 10, 10, 100, 20);
    CHECK(reg.Hit(50, 20, 0) == Zone::None);  // frame not ended yet
    reg.EndFrame();
    CHECK(reg.Hit(50, 20, 0) == Zone::TopLeft);
    CHECK(reg.Hit(200, 20, 0) == Zone::None);
    CHECK(reg.Hit(112, 20, 4) == Zone::TopLeft);  // finger margin
    reg.StartFrame();  // drawing: the touch still sees the last whole frame
    CHECK(reg.Hit(50, 20, 0) == Zone::TopLeft);
    reg.EndFrame();  // nothing recorded in this frame
    CHECK(reg.Hit(50, 20, 0) == Zone::None);
  }

  SUBCASE("texts of one zone grow its rectangle") {
    reg.StartFrame();
    reg.Record(Zone::RightTop, 300, 100, 50, 30);
    reg.Record(Zone::RightTop, 280, 130, 20, 10);
    reg.EndFrame();
    CHECK(reg.Hit(285, 135, 0) == Zone::RightTop);
    CHECK(reg.Hit(345, 105, 0) == Zone::RightTop);
  }

  SUBCASE("a clipped text records only its visible part") {
    const UiEdit::ClipBox clip = {10, 10, 60, 30};
    reg.StartFrame();
    reg.Record(Zone::TopLeft, 10, 10, 200, 20, &clip);
    reg.Record(Zone::TopRight, 300, 10, 50, 20, &clip);  // fully clipped away
    reg.EndFrame();
    CHECK(reg.Hit(30, 20, 0) == Zone::TopLeft);
    CHECK(reg.Hit(100, 20, 0) == Zone::None);
    CHECK(reg.Hit(320, 20, 0) == Zone::None);
  }

  SUBCASE("stripe name wins, then the smallest rectangle") {
    reg.StartFrame();
    reg.Record(Zone::RightBottom, 200, 200, 200, 100);
    reg.Record(Zone::StripeName, 300, 280, 100, 40);
    reg.Record(Zone::RightMid, 250, 210, 30, 20);
    reg.EndFrame();
    CHECK(reg.Hit(350, 290, 0) == Zone::StripeName);
    CHECK(reg.Hit(260, 220, 0) == Zone::RightMid);
    CHECK(reg.Hit(220, 260, 0) == Zone::RightBottom);
  }

  SUBCASE("no zone records nothing; scope restores") {
    reg.StartFrame();
    reg.Record(Zone::None, 0, 0, 50, 50);
    reg.EndFrame();
    CHECK(reg.Hit(10, 10, 0) == Zone::None);
    {
      UiEdit::ZoneScope scope(Zone::LeftMid);
      CHECK(UiEdit::CurrentZone() == Zone::LeftMid);
      UiEdit::SetZone(Zone::LeftDown);
    }
    CHECK(UiEdit::CurrentZone() == Zone::None);
  }
}

TEST_CASE("UiEdit settings lock") {
  CHECK_FALSE(UiEdit::SettingsLocked(false, false));
  CHECK_FALSE(UiEdit::SettingsLocked(false, true));
  CHECK_FALSE(UiEdit::SettingsLocked(true, false));
  CHECK(UiEdit::SettingsLocked(true, true));
}

#endif  // DOCTEST_CONFIG_DISABLE
