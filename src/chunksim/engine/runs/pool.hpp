// Threads for a batch, shared by its runs and by the work inside each.
//
// A run is one task, and so is each piece a run splits off. **Pieces go first**,
// so a free thread finishes what is under way before it opens another run, and
// the last run standing gets every thread the drained queue leaves idle. A
// caller waiting on its own pieces works on them rather than sleeping, and never
// picks up anybody else's: that could be a whole run, begun on this one's stack.
#pragma once
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace chunksim::runs {

// The processors this process may use.
unsigned available_cores();

class Pool {
 public:
  explicit Pool(unsigned workers);  // the caller counts as one of them
  ~Pool();
  Pool(const Pool&) = delete;
  Pool& operator=(const Pool&) = delete;

  // `work(0)` to `work(count - 1)`, in any order, returning when all are done.
  // The first exception is rethrown, and pieces not yet begun are skipped.
  void each(std::size_t count, const std::function<void(std::size_t)>& work);
  unsigned workers() const { return static_cast<unsigned>(threads_.size()) + 1; }
  // Threads with nothing to do at this moment: a hint, never a promise.
  unsigned idle() const;

 private:
  struct Group {
    const std::function<void(std::size_t)>* work = nullptr;
    std::size_t next = 0, count = 0, running = 0;
    std::exception_ptr failed;
  };
  void run_one(Group& group, std::unique_lock<std::mutex>& lock);
  void serve();

  mutable std::mutex guard_;
  std::condition_variable wake_, settled_;
  std::deque<std::shared_ptr<Group>> groups_;  // newest first
  std::vector<std::thread> threads_;
  unsigned idle_ = 0;
  bool closing_ = false;
};

}  // namespace chunksim::runs
