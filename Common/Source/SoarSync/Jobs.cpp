/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Soar Studio sync: job list, see Jobs.h.

#include "Jobs.h"
#include <algorithm>
#include <vector>
#include "Thread/Mutex.hpp"

namespace soarsync {

namespace {

Mutex jobs_mtx;
std::vector<std::shared_ptr<Job>> jobs;

}  // namespace

void Adopt(std::shared_ptr<Job> job) {
  ReapFinished();
  if (job && job->Start()) {
    WithLock(jobs_mtx, [&]() {
      jobs.push_back(std::move(job));
    });
  }
}

void ReapFinished() {
  std::vector<std::shared_ptr<Job>> done;
  WithLock(jobs_mtx, [&]() {
    auto it = std::stable_partition(jobs.begin(), jobs.end(), [](const auto& job) {
      return !job->Finished();
    });
    done.assign(std::make_move_iterator(it), std::make_move_iterator(jobs.end()));
    jobs.erase(it, jobs.end());
  });
  for (auto& job : done) {
    job->Join();  // already out of Run(): returns at once
  }
}

void StopAll() {
  std::vector<std::shared_ptr<Job>> all;
  WithLock(jobs_mtx, [&]() {
    all.swap(jobs);
  });
  for (auto& job : all) {
    job->Cancel();
  }
  for (auto& job : all) {
    job->Join();
  }
}

}  // namespace soarsync
