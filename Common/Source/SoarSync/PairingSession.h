/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: runs one pairing as a background job (see Jobs.h), so the
// screen never waits for the network. The screen reads a snapshot; Cancel
// returns at once. Also the revoke job. Requests go through http_session in
// strict mode, or through a transport given by tests.

#ifndef SOARSYNC_PAIRINGSESSION_H
#define SOARSYNC_PAIRINGSESSION_H

#include <functional>
#include <optional>
#include <string>
#include "DevicePairing.h"
#include "Jobs.h"
#include "Thread/Cond.hpp"
#include "Thread/Mutex.hpp"

namespace soarsync {

// POST of a form body to a full URL; returns the answer body, empty on failure.
using Transport = std::function<std::string(const std::string& url, const std::string& body)>;

// Strict http_session unless a test transport is given.
// An empty answer means the request failed; `failure`, when given, gets the reason.
std::string PostForm(const std::optional<Transport>& transport, const std::string& url, const std::string& body,
                     std::string* failure = nullptr);

class PairingSession final : public Job {
 public:
  // Called from the job's thread with tokens to keep; returns false when they could not be stored.
  using Save = std::function<bool(const std::string& origin, const Tokens& tokens)>;
  // Undoes Save when the pilot cancelled while it ran.
  using Forget = std::function<void(const Tokens& tokens)>;

  struct View {
    DevicePairing::State state = DevicePairing::State::Idle;
    bool contacting = false;  // authorize request in flight
    std::string user_code;
    std::string link;
    std::string account_name;
    std::string reason;
    std::string failure;  // transport error behind a "network" failure, shown to help diagnose
  };

  PairingSession(std::string origin, std::string device_name, Save save, Forget forget,
                 std::optional<Transport> transport = std::nullopt);
  ~PairingSession() override;

  void Cancel() override;

  View Snapshot() const;

 protected:
  void Work() override;

 private:
  std::string Post(std::string_view path, const std::string& body);
  std::string last_failure;  // worker thread only
  void Publish(bool contacting = false);
  bool WaitUntil(Clock::time_point when);
  bool Stopped() const;
  void GiveBack();

  const std::string origin;
  const std::string device_name;
  const Save save;
  const Forget forget;
  const std::optional<Transport> transport;

  DevicePairing pairing;  // touched only by the job's thread

  mutable Mutex mtx;
  Cond cv;
  bool stop = false;
  View view;
};

// Gives a refresh token back to its server; one request, then ends.
class RevokeJob final : public Job {
 public:
  RevokeJob(std::string origin, std::string refresh_token, std::optional<Transport> transport = std::nullopt)
      : Job("SoarSyncRevoke"), origin(std::move(origin)), token(std::move(refresh_token)), transport(std::move(transport)) {}
  ~RevokeJob() override { Join(); }

 protected:
  void Work() override;

 private:
  const std::string origin;
  std::string token;
  const std::optional<Transport> transport;
};

}  // namespace soarsync

#endif  // SOARSYNC_PAIRINGSESSION_H
