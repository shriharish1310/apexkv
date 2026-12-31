#pragma once

#include <mutex>
#include <shared_mutex>

namespace apexkv::internal {

// A reader-writer lock that a steady stream of readers cannot starve.
//
// std::shared_mutex makes no promise about who goes next. On Linux it lets new
// readers in while a writer waits, so under constant reads a write can wait
// for minutes. Here everyone passes through a gate, and a waiting writer keeps
// the gate closed: the readers already inside finish, then the writer runs.
//
// Works with std::unique_lock and std::shared_lock.
class FairSharedMutex {
 public:
  void lock() {
    std::lock_guard gate(gate_);
    mutex_.lock();
  }
  void unlock() { mutex_.unlock(); }

  void lock_shared() {
    std::lock_guard gate(gate_);
    mutex_.lock_shared();
  }
  void unlock_shared() { mutex_.unlock_shared(); }

 private:
  std::mutex gate_;
  std::shared_mutex mutex_;
};

}  // namespace apexkv::internal
