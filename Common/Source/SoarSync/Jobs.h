/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: owns every background job (pairing, revoke), so the screen
// never joins a thread that may be waiting on the network, nothing is left
// detached, and all jobs are stopped and joined at shutdown.

#ifndef SOARSYNC_JOBS_H
#define SOARSYNC_JOBS_H

#include <atomic>
#include <memory>
#include "Thread/Thread.hpp"

namespace soarsync {

class Job : public Thread {
 public:
  using Thread::Thread;

  // Asks the job to end soon; returns at once.
  virtual void Cancel() {}

  bool Finished() const { return finished.load(std::memory_order_acquire); }

 protected:
  virtual void Work() = 0;

 private:
  void Run() final {
    try {
      Work();
    }
    catch (...) {
      // a failed sync must never take the flight computer down
    }
    finished.store(true, std::memory_order_release);
  }

  std::atomic<bool> finished{false};
};

// Adopt, ReapFinished and StopAll are called from the UI thread only
// (Thread::Join must be called by the thread that started the job).

// Starts the job and keeps it until it has finished and been joined.
void Adopt(std::shared_ptr<Job> job);

// Joins the jobs that have finished; never waits for a running one.
void ReapFinished();

// Cancels and joins every job; for shutdown and tests.
void StopAll();

}  // namespace soarsync

#endif  // SOARSYNC_JOBS_H
