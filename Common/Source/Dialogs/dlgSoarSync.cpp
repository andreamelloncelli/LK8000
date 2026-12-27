/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio panel of the Tracking profile screen: server address, status, the code,
// its QR and a button that opens the link; the pilot confirms on the website. The
// pairing runs in the background (SoarSync/PairingSession), so the panel only reads
// its state.

#include "dlgSoarSync.h"

#ifndef UNICODE

#include <memory>
#include <optional>
#include "externs.h"
#include "WindowControls.h"
#include "dlgTools.h"
#include "Dialogs.h"
#include "resource.h"
#include "LKLanguage.h"
#include "LKObjects.h"
#include "SoarSync/DevicePairing.h"
#include "SoarSync/FlightSync.h"
#include "SoarSync/Jobs.h"
#include "SoarSync/PairingSession.h"
#include "SoarSync/QrMatrix.h"
#include "SoarSync/TokenStore.h"
#ifdef ANDROID
#include "Android/LK8000Activity.h"
#include "Android/Main.hpp"
#include "Android/NativeView.hpp"
#endif

using namespace soarsync;
using State = DevicePairing::State;

namespace {

// Owned by the job list (SoarSync/Jobs), which joins it only once it has ended:
// the screen never waits for the network, and shutdown stops it.
std::shared_ptr<PairingSession> session;

std::string server_address;
std::string link_path;           // where the device's link is kept, found once per screen
std::optional<StoredLink> stored;  // cached: read from disk on open and after each change; reset on close
std::optional<QrMatrix> qr;      // drawn once per new code, e-ink friendly
std::string shown_link;
bool reloaded_after_pairing = false;
std::string shown_status;
std::string shown_code;
bool shown_connected = false;

std::string DeviceName() {
#if defined(ANDROID)
  return std::string("LK8000 ") + (native_view ? native_view->GetProduct() : "Android");
#elif defined(KOBO)
  return "LK8000 Kobo";
#else
  return "LK8000";
#endif
}

void RevokeInBackground(const StoredLink& link) {
  // Best effort, never blocks the screen; the token is already forgotten locally.
  Adopt(std::make_shared<RevokeJob>(link.origin, link.refresh_token));
}

void ReloadLink() {
  stored = LinkFor(link_path, server_address);
}

// Repaints only what changed: an e-ink screen flashes on every refresh.
void SetText(WndForm* form, const TCHAR* name, const std::string& text, std::string& shown) {
  if (text == shown) {
    return;
  }
  shown = text;
  // FindByName<WndProperty> asserts on a frame: look the control up, then ask what it is
  WindowControl* w = form->FindByName(name);
  if (auto* wp = dynamic_cast<WndProperty*>(w)) {
    wp->SetText(to_tstring(text).c_str());
    wp->RefreshDisplay();
  } else if (w) {
    w->SetCaption(to_tstring(text).c_str());  // a frame: wraps long text over its lines
  }
}

std::string shown_server;

// A frame wraps only at spaces, and an address has none: break it before dots so the
// whole address shows, on lines of at most `width` characters where the parts allow.
std::string WrapAddress(const std::string& address, size_t width) {
  constexpr std::string_view scheme = "https://";
  const bool has_scheme = address.rfind(scheme, 0) == 0;
  std::string rest = has_scheme ? address.substr(scheme.size()) : address;
  std::string text = has_scheme ? std::string(scheme) + "\n" : std::string();
  std::string line;
  while (!rest.empty()) {
    const size_t dot = rest.find('.', 1);
    const std::string part = rest.substr(0, dot);
    rest = (dot == std::string::npos) ? std::string() : rest.substr(dot);
    if (!line.empty() && line.size() + part.size() > width) {
      text += line + "\n";
      line.clear();
    }
    line += part;
  }
  return text + line;
}

void ShowServer(WndForm* form) {
  SetText(form, _T("frmServer"), to_utf8(MsgToken<2528>()) + ": " + WrapAddress(server_address, 34), shown_server);
}

void SetCaption(WndForm* form, const TCHAR* name, const TCHAR* caption) {
  if (auto* w = form->FindByName(name)) {
    w->SetCaption(caption);
  }
}

// The words of the status line, from the language file; plain strings so the rules below can be tested.
struct StatusLabels {
  std::string waiting, connected, denied, expired, network, failed, contacting, not_connected;
};

std::string WithSync(std::string text, const std::string& sync) {
  if (!sync.empty()) {
    text += "\n" + sync;
  }
  return text;
}

// The status lines: the pairing's state, or the stored link and the last sync result.
std::string StatusLines(const PairingSession::View& view, const StatusLabels& l,
                        const std::optional<std::string>& linked_account, const std::string& sync) {
  switch (view.state) {
    case State::WaitingForPilot:
      return l.waiting;
    case State::Connected:
      // the pairing of this visit has just finished: the link is stored, and the sync result follows it
      return WithSync(l.connected + " " + view.account_name, sync);
    case State::Denied:
      return l.denied;
    case State::Expired:
      return l.expired;
    case State::Failed:
      if (view.reason == "network") {
        // the transport's reason, for example a certificate or name error, helps tell causes apart
        // the field is short: the reason goes first
        return view.failure.empty() ? l.network : "Error: " + view.failure;
      }
      return l.failed;
    case State::Idle:
    default:
      break;
  }
  if (view.contacting) {
    return l.contacting;
  }
  if (!linked_account) {
    return l.not_connected;
  }
  return WithSync(l.connected + " " + *linked_account, sync);
}

std::string StatusText(const PairingSession::View& view) {
  const StatusLabels labels{to_utf8(MsgToken<2534>()), to_utf8(MsgToken<2535>()), to_utf8(MsgToken<2536>()),
                            to_utf8(MsgToken<2537>()), to_utf8(MsgToken<2538>()), to_utf8(MsgToken<2540>()),
                            to_utf8(MsgToken<2533>()), to_utf8(MsgToken<2532>())};
  const std::optional<std::string> account = stored ? std::optional<std::string>(stored->account_name) : std::nullopt;
  return StatusLines(view, labels, account, soarsync::SyncStatus());
}

// Height of the status frame: above the code while a code is shown; down to the panel's bottom otherwise,
// so every result line (flights, aircraft) shows (problem 20).
int StatusHeight(bool code_shown, int status_top, int height_with_code, int panel_bottom) {
  if (code_shown || panel_bottom <= status_top + height_with_code) {
    return height_with_code;
  }
  return panel_bottom - status_top;
}

// The panel's layout as the dialog file draws it, read once per visit: the status frame grows over the
// code and QR rows when they are hidden.
struct Layout {
  bool known = false;
  int status_top = 0;
  int status_height = 0;
  int panel_bottom = 0;
  bool code_shown = true;
};
Layout layout;

void LayOut(WndForm* form, bool code_shown) {
  WindowControl* status = form->FindByName(_T("frmStatus"));
  WindowControl* code = form->FindByName(_T("prpCode"));
  WindowControl* qr_frame = form->FindByName(_T("frmQr"));
  if (!status || !code || !qr_frame) {
    return;
  }
  if (!layout.known) {
    layout.known = true;
    layout.status_top = status->GetTop();
    layout.status_height = status->GetHeight();
    layout.panel_bottom = qr_frame->GetBottom();
    layout.code_shown = !code_shown;  // the opposite of the truth: the first call lays the panel out
  }
  if (code_shown == layout.code_shown) {
    return;  // nothing changed: an e-ink screen flashes on every redraw
  }
  layout.code_shown = code_shown;
  code->SetVisible(code_shown);
  qr_frame->SetVisible(code_shown);
  status->SetHeight(StatusHeight(code_shown, layout.status_top, layout.status_height, layout.panel_bottom));
  status->Redraw();
}

void Update(WndForm* form) {
  ReapFinished();
  const PairingSession::View view = session ? session->Snapshot() : PairingSession::View{};
  if (view.state == State::Connected && !stored && !reloaded_after_pairing) {
    reloaded_after_pairing = true;  // the pairing just saved the link: read it once
    ReloadLink();
  }
  const bool waiting = view.state == State::WaitingForPilot && !view.user_code.empty();

  LayOut(form, waiting);
  SetText(form, _T("frmStatus"), StatusText(view), shown_status);
  SetText(form, _T("prpCode"), waiting ? view.user_code : std::string(), shown_code);

  const bool connected = stored.has_value();
  if (connected != shown_connected) {
    shown_connected = connected;
    SetCaption(form, _T("cmdConnect"), connected ? MsgToken<2530>() : MsgToken<2529>());
  }

  if (auto* send = form->FindByName(_T("cmdSend"))) {
    send->SetVisible(connected);
    send->Enable(!soarsync::SyncRunning());
  }

  if (auto* open = form->FindByName(_T("cmdOpen"))) {
#ifdef ANDROID
    open->SetVisible(waiting);
#else
    open->SetVisible(false);  // no browser here: scan the QR with a phone or type the code
#endif
  }

  const std::string link = waiting ? view.link : std::string();
  if (link != shown_link) {
    shown_link = link;
    qr = link.empty() ? std::nullopt : MakeQr(link);
    if (auto* frame = form->FindByName(_T("frmQr"))) {
      frame->Redraw();
    }
  }
}

}  // namespace

namespace soarsync_panel {

void OnPaintQr(WndOwnerDrawFrame* sender, LKSurface& surface) {
  const RECT rc = sender->GetClientRect();
  surface.FillRect(&rc, LKBrush_White);
  if (!qr) {
    return;
  }
  const int side = std::min(rc.right - rc.left, rc.bottom - rc.top);
  const int px = ModulePixels(*qr, side);
  if (px <= 0) {
    return;
  }
  // Black on white whatever the colour scheme, whole pixels per module, quiet zone included.
  const int total = (qr->size + 2 * kQrQuietZone) * px;
  const int left = rc.left + (rc.right - rc.left - total) / 2 + kQrQuietZone * px;
  const int top = rc.top + (rc.bottom - rc.top - total) / 2 + kQrQuietZone * px;
  for (int y = 0; y < qr->size; ++y) {
    for (int x = 0; x < qr->size; ++x) {
      if (qr->IsDark(x, y)) {
        const RECT m = {left + x * px, top + y * px, left + (x + 1) * px, top + (y + 1) * px};
        surface.FillRect(&m, LKBrush_Black);
      }
    }
  }
}

// The address is shown whole in a frame; this button edits it.
void OnServerClicked(WndButton* button) {
  WndForm* form = button->GetParentWndForm();
  TCHAR text[200];
  lk::strcpy(text, to_tstring(server_address).c_str());
  dlgTextEntryShowModal(text, std::size(text));
  server_address = to_utf8(text);
  ReloadLink();  // a link belongs to one server
  ShowServer(form);
  Update(form);
}

void OnConnectClicked(WndButton* button) {
  WndForm* form = button->GetParentWndForm();
  const std::string path = link_path;

  if (stored) {
    soarsync::ForgetSyncState();  // first: a running sync must not write the link back
    ForgetLink(path);
    RevokeInBackground(*stored);
    stored.reset();
    session.reset();
    Update(form);
    return;
  }

  auto server = NormaliseServer(server_address);
  if (!server || path.empty()) {
    SetText(form, _T("frmStatus"), to_utf8(MsgToken<2539>()), shown_status);
    return;
  }
  server_address = *server;
  SaveServer(server_address);

  if (session) {
    session->Cancel();  // the job list joins it once it has ended
  }
  // A link to another server is replaced: only one account and server at a time.
  soarsync::ForgetSyncState();  // a new link starts with nothing sent; first, so no sync writes the old link back
  if (auto old = LoadLink(path)) {
    ForgetLink(path);
    RevokeInBackground(*old);
  }
  session = std::make_shared<PairingSession>(
      *server, DeviceName(),
      [path](const std::string& origin, const Tokens& tokens) {
        return SaveLink(path, {origin, tokens.refresh_token, tokens.account_name});
      },
      [path](const Tokens& tokens) {
        // only the link this pairing wrote: never one saved by a newer pairing
        auto link = LoadLink(path);
        if (link && link->refresh_token == tokens.refresh_token) {
          ForgetLink(path);
        }
      });
  reloaded_after_pairing = false;
  Adopt(session);
  Update(form);
}

void OnOpenClicked(WndButton*) {
#ifdef ANDROID
  if (session && LK8000Activity::Get()) {
    const auto view = session->Snapshot();
    // The link was checked against the configured server when it arrived.
    if (view.state == State::WaitingForPilot) {
      LK8000Activity::Get()->OpenUrl(view.link);
    }
  }
#endif
}

// Sends every flight in the logger folder that the server lacks, older ones too.
void OnSendClicked(WndButton* button) {
  if (!stored || soarsync::SyncRunning()) {
    return;
  }
  soarsync::RequestSync(static_cast<int64_t>(time(nullptr)), true);
  Update(button->GetParentWndForm());
}

void Open(WndForm* form) {
  server_address = LoadServer();
  link_path = LinkPath();
  ReloadLink();
  shown_link.clear();
  shown_status = "-";
  shown_server = "-";
  shown_code = "-";
  shown_connected = !stored.has_value();  // the opposite of the truth: the first Update sets the caption
  qr.reset();
  layout = Layout{};  // read again from the dialog of this visit
  ShowServer(form);
  Update(form);
}

bool Linked(std::string& origin, std::string& account) {
  auto link = LoadLink(LinkPath());
  if (!link) {
    return false;
  }
  origin = link->origin;
  account = link->account_name;
  return true;
}

void Disconnect() {
  const std::string path = LinkPath();
  if (auto link = LoadLink(path)) {
    soarsync::ForgetSyncState();  // first: a running sync must not write the link back
    ForgetLink(path);
    RevokeInBackground(*link);
  }
  ReapFinished();
}

void Tick(WndForm* form) {
  Update(form);
}

void Close() {
  // Closing the screen ends a pairing that has not finished; nothing is stored.
  if (session && session->Snapshot().state != State::Connected) {
    session->Cancel();
  }
  session.reset();
  stored.reset();  // the refresh token leaves memory with the screen
  ReapFinished();
}

}  // namespace soarsync_panel

#ifndef DOCTEST_CONFIG_DISABLE
#include <doctest/doctest.h>

TEST_CASE("Soar Studio panel shows the sync result, also right after a pairing (problem 12)") {
  const StatusLabels l{"Confirm", "Connected to", "Denied", "Expired", "Network", "Failed", "Contacting", "Not connected"};
  PairingSession::View view;
  view.state = State::Connected;  // the pairing of this visit to the panel has just finished
  view.account_name = "Pilot";
  CHECK(StatusLines(view, l, std::string("Pilot"), "Flights: 3 sent\nAircraft: 1 sent") ==
        "Connected to Pilot\nFlights: 3 sent\nAircraft: 1 sent");
  CHECK(StatusLines(view, l, std::string("Pilot"), "") == "Connected to Pilot");
  PairingSession::View idle;  // the panel opened again: the stored link
  CHECK(StatusLines(idle, l, std::string("Pilot"), "Flights: 3 sent") == "Connected to Pilot\nFlights: 3 sent");
  CHECK(StatusLines(idle, l, std::nullopt, "Flights: 3 sent") == "Not connected");
}

TEST_CASE("Soar Studio panel: without a code the status reaches the bottom (problem 20)") {
  CHECK(StatusHeight(true, 144, 54, 400) == 54);    // the code and its QR below
  CHECK(StatusHeight(false, 144, 54, 400) == 256);  // no code: every result line has room
}

TEST_CASE("Soar Studio panel wraps the server address before dots") {
  CHECK(WrapAddress("https://soar-studio-development-74a1f5a9.up.railway.app", 34) ==
        "https://\nsoar-studio-development-74a1f5a9\n.up.railway.app");
  CHECK(WrapAddress("https://soar.example.org", 34) == "https://\nsoar.example.org");
  CHECK(WrapAddress("https://web-soar-studio-pr-10.up.railway.app", 34) == "https://\nweb-soar-studio-pr-10.up.railway\n.app");
}
#endif  // DOCTEST_CONFIG_DISABLE

#endif  // UNICODE
