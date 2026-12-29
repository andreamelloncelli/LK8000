/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// UiEdit (edit mode), pure part: maps a bottom-bar box to its setup page and
// field, mirroring GetInfoboxIndex and GetInfoboxType in Utils.cpp.

#include "Targets.h"

namespace UiEdit {

namespace {

constexpr int kInfoBoxFields = 8;  // prpInfoBox<Page>0..7

struct InfoBoxPage {
  const TCHAR* frame;
  const TCHAR* prefix;
};

constexpr InfoBoxPage kCruise = {_T("frmInfoBoxCruise"), _T("prpInfoBoxCruise")};
constexpr InfoBoxPage kCircling = {_T("frmInfoBoxCircling"), _T("prpInfoBoxCircling")};
constexpr InfoBoxPage kFinalGlide = {_T("frmInfoBoxFinalGlide"), _T("prpInfoBoxFinalGlide")};
constexpr InfoBoxPage kAuxiliary = {_T("frmInfoBoxAuxiliary"), _T("prpInfoBoxAux")};

const InfoBoxPage& PageForFly(Fly fly) {
  switch (fly) {
    case Fly::Circling:
      return kCircling;
    case Fly::Cruise:
      return kCruise;
    case Fly::FinalGlide:
      return kFinalGlide;
    default:
      return kAuxiliary;  // GetInfoboxType shows auxiliaries in this case
  }
}

// field < 0: open the page without focusing a field.
Target InfoBoxTarget(const InfoBoxPage& page, int field) {
  Target t;
  t.dialog = Dialog::Configuration;
  t.form = _T("frmConfiguration");
  t.frame = page.frame;
  if (field >= 0 && field < kInfoBoxFields) {
    t.control = tstring(page.prefix) + to_tstring(field);
    t.open_list = true;
  }
  return t;
}

}  // namespace

Target TargetForBottomBox(int stripe, int box, Fly fly) {
  if (box < 0 || stripe < 0 || stripe > Stripe::LAST) {
    return {};
  }
  // Boxes 9 and 10 of TRM, CRU and FIN have no setting (GetInfoboxIndex
  // accepts positions 1-8 only): open the page without a field.
  const int field = box < kInfoBoxFields ? box : -1;
  switch (stripe) {
    case Stripe::TRM:
      return InfoBoxTarget(kCircling, field);
    case Stripe::CUS2:
      return InfoBoxTarget(kCruise, field);
    case Stripe::CUS3:
      return InfoBoxTarget(kFinalGlide, field);
    case Stripe::CUS:
      // GetInfoboxType: positions 1-8 are auxiliaries, 9 and 10 are the
      // first two fields of the current flight mode.
      if (box < kInfoBoxFields) {
        return InfoBoxTarget(kAuxiliary, box);
      }
      return InfoBoxTarget(PageForFly(fly), box - kInfoBoxFields);
    default: {
      // Fixed stripes: their values are not configurable. The stripe itself
      // is set from its name above the bar (TargetForStripeName).
      Target t;
      t.dialog = Dialog::FixedStripeHint;
      return t;
    }
  }
}

Target TargetForStripeName(int stripe) {
  if (stripe < 0 || stripe > Stripe::LAST) {
    return {};
  }
  Target t;
  t.dialog = Dialog::BottomBar;
  t.form = _T("frmSetBottomBar");
  t.control = _T("prpConfBB") + to_tstring(stripe);  // on/off: focus only
  return t;
}

Target TargetForOverlay(Zone zone) {
  const TCHAR* control = nullptr;
  switch (zone) {
    case Zone::TopLeft: control = _T("prpTopLeft"); break;
    case Zone::TopMid: control = _T("prpTopMid"); break;
    case Zone::TopRight: control = _T("prpTopRight"); break;
    case Zone::RightTop: control = _T("prpRightTop"); break;
    case Zone::RightMid: control = _T("prpRightMid"); break;
    case Zone::RightBottom: control = _T("prpRightBottom"); break;
    case Zone::LeftTop: control = _T("prpLeftTop"); break;
    case Zone::LeftMid: control = _T("prpLeftMid"); break;
    case Zone::LeftBottom: control = _T("prpLeftBottom"); break;
    case Zone::LeftDown: control = _T("prpLeftDown"); break;
    default: return {};
  }
  Target t;
  t.dialog = Dialog::Overlays;
  t.form = _T("frmSetOverlays");
  t.control = control;
  // The three top items are on/off switches in dlgOverlays: a click would
  // toggle them, so they get the focus only.
  t.open_list = zone != Zone::TopLeft && zone != Zone::TopMid && zone != Zone::TopRight;
  return t;
}

}  // namespace UiEdit

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>
#include <utility>

using UiEdit::Dialog;
using UiEdit::Fly;
using UiEdit::TargetForBottomBox;
namespace Stripe = UiEdit::Stripe;

TEST_CASE("UiEdit bottom-bar targets") {
  SUBCASE("configurable stripes open their InfoBox page with the list") {
    auto t = TargetForBottomBox(Stripe::CUS2, 2, Fly::Other);
    CHECK(t.dialog == Dialog::Configuration);
    CHECK(t.form == _T("frmConfiguration"));
    CHECK(t.frame == _T("frmInfoBoxCruise"));
    CHECK(t.control == _T("prpInfoBoxCruise2"));
    CHECK(t.open_list);

    t = TargetForBottomBox(Stripe::TRM, 6, Fly::Cruise);
    CHECK(t.frame == _T("frmInfoBoxCircling"));
    CHECK(t.control == _T("prpInfoBoxCircling6"));

    t = TargetForBottomBox(Stripe::CUS3, 0, Fly::Cruise);
    CHECK(t.frame == _T("frmInfoBoxFinalGlide"));
    CHECK(t.control == _T("prpInfoBoxFinalGlide0"));

    t = TargetForBottomBox(Stripe::CUS, 7, Fly::Circling);
    CHECK(t.frame == _T("frmInfoBoxAuxiliary"));
    CHECK(t.control == _T("prpInfoBoxAux7"));
  }

  SUBCASE("boxes 9 and 10 without a setting open the page only") {
    for (int stripe : {Stripe::TRM, Stripe::CUS2, Stripe::CUS3}) {
      for (int box : {8, 9}) {
        auto t = TargetForBottomBox(stripe, box, Fly::Cruise);
        CHECK(t.dialog == Dialog::Configuration);
        CHECK_FALSE(t.frame.empty());
        CHECK(t.control.empty());
        CHECK_FALSE(t.open_list);
      }
    }
  }

  SUBCASE("AUX boxes 9 and 10 follow the flight mode") {
    CHECK(TargetForBottomBox(Stripe::CUS, 8, Fly::Cruise).control == _T("prpInfoBoxCruise0"));
    CHECK(TargetForBottomBox(Stripe::CUS, 9, Fly::Circling).control == _T("prpInfoBoxCircling1"));
    CHECK(TargetForBottomBox(Stripe::CUS, 8, Fly::FinalGlide).control == _T("prpInfoBoxFinalGlide0"));
    CHECK(TargetForBottomBox(Stripe::CUS, 9, Fly::Other).control == _T("prpInfoBoxAux1"));
  }

  SUBCASE("fixed-stripe boxes give the hint, no dialog") {
    for (int stripe = Stripe::CRU_FIXED; stripe <= Stripe::SYS; ++stripe) {
      auto t = TargetForBottomBox(stripe, 3, Fly::Cruise);
      CHECK(t.dialog == Dialog::FixedStripeHint);
      CHECK(t.form.empty());
    }
  }

  SUBCASE("stripe name opens the bottom bar dialog on that stripe, focus only") {
    for (int stripe = 0; stripe <= Stripe::LAST; ++stripe) {
      auto t = UiEdit::TargetForStripeName(stripe);
      CHECK(t.dialog == Dialog::BottomBar);
      CHECK(t.form == _T("frmSetBottomBar"));
      CHECK(t.control == _T("prpConfBB") + to_tstring(stripe));
      CHECK_FALSE(t.open_list);
    }
    CHECK(UiEdit::TargetForStripeName(Stripe::LAST + 1).dialog == Dialog::None);
  }

  SUBCASE("overlay zones open the overlays dialog, list open except on/off switches") {
    using UiEdit::Zone;
    const std::pair<Zone, const TCHAR*> table[] = {
        {Zone::TopLeft, _T("prpTopLeft")},       {Zone::TopMid, _T("prpTopMid")},
        {Zone::TopRight, _T("prpTopRight")},     {Zone::RightTop, _T("prpRightTop")},
        {Zone::RightMid, _T("prpRightMid")},     {Zone::RightBottom, _T("prpRightBottom")},
        {Zone::LeftTop, _T("prpLeftTop")},       {Zone::LeftMid, _T("prpLeftMid")},
        {Zone::LeftBottom, _T("prpLeftBottom")}, {Zone::LeftDown, _T("prpLeftDown")},
    };
    for (const auto& [zone, control] : table) {
      auto t = UiEdit::TargetForOverlay(zone);
      CHECK(t.dialog == Dialog::Overlays);
      CHECK(t.form == _T("frmSetOverlays"));
      CHECK(t.control == control);
      const bool on_off = zone == Zone::TopLeft || zone == Zone::TopMid || zone == Zone::TopRight;
      CHECK(t.open_list == !on_off);
    }
    CHECK(UiEdit::TargetForOverlay(Zone::None).dialog == Dialog::None);
    CHECK(UiEdit::TargetForOverlay(Zone::StripeName).dialog == Dialog::None);
  }

  SUBCASE("outside the bar or unknown stripe: no target") {
    CHECK(TargetForBottomBox(Stripe::CUS2, -1, Fly::Cruise).dialog == Dialog::None);
    CHECK(TargetForBottomBox(-1, 0, Fly::Cruise).dialog == Dialog::None);
    CHECK(TargetForBottomBox(Stripe::LAST + 1, 0, Fly::Cruise).dialog == Dialog::None);
  }
}

#endif  // DOCTEST_CONFIG_DISABLE
