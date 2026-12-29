/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode): where the touchable items were drawn. The draw thread
// records text rectangles per zone; a touch reads the last complete frame.

#ifndef UIEDIT_ZONES_H
#define UIEDIT_ZONES_H

#include <array>
#include <cstdint>
#include "Thread/Mutex.hpp"

namespace UiEdit {

enum class Zone : uint8_t {
  None,
  StripeName,  // map scale and bottom-bar stripe name, above the bar
  TopLeft,
  TopMid,
  TopRight,
  RightTop,
  RightMid,
  RightBottom,
  LeftTop,
  LeftMid,
  LeftBottom,
  LeftDown,
  Count
};

// Visible area of a clipped text (LKWriteText's ClipRect), right/bottom exclusive.
struct ClipBox {
  int left, top, right, bottom;
};

struct ZoneRect {
  bool valid = false;
  int left = 0, top = 0, right = 0, bottom = 0;

  void Extend(int x, int y, int cx, int cy);
  bool Contains(int x, int y, int margin) const;
  long Area() const { return static_cast<long>(right - left) * (bottom - top); }
};

// Building is touched only by the drawing thread; published only under the
// mutex (EndFrame swaps it, Hit reads it).
class ZoneRegistry {
 public:
  // Starts recording a frame; touches still see the last ended frame.
  void StartFrame();
  // Publishes the frame just drawn.
  void EndFrame();
  void Record(Zone zone, int x, int y, int cx, int cy, const ClipBox* clip = nullptr);
  // StripeName wins, then the smallest rectangle; Zone::None if none.
  Zone Hit(int x, int y, int margin) const;

 private:
  using Frame = std::array<ZoneRect, static_cast<size_t>(Zone::Count)>;
  mutable Mutex mutex;
  Frame building = {};
  Frame published = {};
};

ZoneRegistry& Registry();

// Records one map frame: StartFrame on construction, EndFrame on destruction,
// so every return path of the drawing publishes what it drew.
class FrameScope {
 public:
  FrameScope();
  ~FrameScope();
  FrameScope(const FrameScope&) = delete;
  FrameScope& operator=(const FrameScope&) = delete;
};

// LockSettingsInFlight applies: no setup page may open now.
inline bool SettingsLocked(bool lock_in_flight, bool flying) {
  return lock_in_flight && flying;
}

// Zone of the texts drawn now by this thread (thread_local).
void SetZone(Zone zone);
Zone CurrentZone();

// Sets a zone for a scope and restores the previous one when it ends.
class ZoneScope {
 public:
  explicit ZoneScope(Zone zone = Zone::None);
  ~ZoneScope();
  ZoneScope(const ZoneScope&) = delete;
  ZoneScope& operator=(const ZoneScope&) = delete;

 private:
  Zone saved;
};

}  // namespace UiEdit

#endif  // UIEDIT_ZONES_H
