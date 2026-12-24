// Threads for a batch, shared by its runs and by the work inside each.
//
// A run is one task, and so is each piece a run splits off. **Pieces go first**,
// so a free thread finishes what is under way before it opens another run, and
// the last run standing gets every thread the drained queue leaves idle. A
// caller waiting on its own pieces works on them rather than sleeping, and never
// picks up anybody else's: that could be a whole run, begun on this one's stack.
//
// `post` is for work whose caller has something better to do than wait: a grind
// prices one roll while it takes the next. **Posted work is only ever a head
// start.** Whoever wants the answer and finds it not begun does it there and
// then, so a pool with nothing spare costs nothing but the asking.
#pragma once
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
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
  // The same, for something that knows nothing of pools to call.
  std::function<void(std::size_t, const std::function<void(std::size_t)>&)> spread() {
    return [this](std::size_t count, const std::function<void(std::size_t)>& work) { each(count, work); };
  }

  // One piece of work, owned by whoever posted it. Letting go of one that has
  // not begun forgets it; letting go of one that has waits for it, so the work
  // may point at anything that outlives the ticket.
  class Ticket {
   public:
    Ticket() = default;
    Ticket(Ticket&& other) noexcept { *this = std::move(other); }
    Ticket& operator=(Ticket&& other) noexcept {
      std::swap(pool_, other.pool_);
      std::swap(group_, other.group_);
      return *this;
    }
    ~Ticket();
    bool done() const;  // nothing left to wait for
    void finish();      // does it, or waits for it; rethrows what it threw

   private:
    friend class Pool;
    struct Work;
    Pool* pool_ = nullptr;
    std::shared_ptr<Work> group_;
  };
  Ticket post(std::function<void()> work);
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
  void settle(Group& group, std::unique_lock<std::mutex>& lock);
  void withdraw(const Group& group);
  void serve();

  mutable std::mutex guard_;
  std::condition_variable wake_, settled_;
  std::deque<std::shared_ptr<Group>> groups_;  // newest first
  std::deque<std::shared_ptr<Group>> posted_;  // oldest first, and ahead of those
  std::vector<std::thread> threads_;
  unsigned idle_ = 0;
  bool closing_ = false;
};

}  // namespace chunksim::runs
