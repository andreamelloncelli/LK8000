/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: runs one pairing in a background thread, so the screen
// never waits for the network. The screen reads a snapshot; Cancel returns at
// once. Requests go through http_session in strict mode, or through a
// transport given by tests.

#ifndef SOARSYNC_PAIRINGSESSION_H
#define SOARSYNC_PAIRINGSESSION_H

#include <functional>
#include <optional>
#include <string>
#include "DevicePairing.h"
#include "Thread/Cond.hpp"
#include "Thread/Mutex.hpp"
#include "Thread/Thread.hpp"

namespace soarsync {

class PairingSession : public Thread {
 public:
  // POST of a form body to a full URL; returns the answer body, empty on failure.
  using Transport = std::function<std::string(const std::string& url, const std::string& body)>;
  // Called from the worker thread once, with tokens to keep; not called after Cancel.
  using OnConnected = std::function<void(const std::string& origin, const Tokens& tokens)>;

  struct View {
    DevicePairing::State state = DevicePairing::State::Idle;
    std::string user_code;
    std::string link;
    std::string account_name;
    std::string reason;
  };

  PairingSession(std::string origin, std::string device_name, OnConnected on_connected,
                 std::optional<Transport> transport = std::nullopt);
  ~PairingSession() override;

  // Pilot pressed Cancel or closed the screen: returns at once, the worker ends
  // after its current request and revokes tokens that still arrive.
  void Cancel();

  // Waits for the worker to end; for shutdown and tests.
  void StopAndJoin();

  View Snapshot() const;

 protected:
  void Run() override;

 private:
  std::string Post(std::string_view path, const std::string& body);
  void Publish();
  bool WaitUntil(Clock::time_point when);

  const std::string origin;
  const std::string device_name;
  const OnConnected on_connected;
  std::optional<Transport> transport;
  std::optional<std::function<std::string(const std::string&, const std::string&)>> http;

  DevicePairing pairing;  // touched only by the worker

  mutable Mutex mtx;
  Cond cv;
  bool stop = false;
  View view;
};

}  // namespace soarsync

#endif  // SOARSYNC_PAIRINGSESSION_H
