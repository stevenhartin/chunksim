#include "runs/pool.hpp"

#include <algorithm>

#ifdef __linux__
#include <sched.h>
#endif

namespace chunksim::runs {

unsigned available_cores() {
#ifdef __linux__
  cpu_set_t allowed;
  if (sched_getaffinity(0, sizeof allowed, &allowed) == 0) return static_cast<unsigned>(std::max(1, CPU_COUNT(&allowed)));
#endif
  return std::max(1u, std::thread::hardware_concurrency());
}

Pool::Pool(unsigned workers) {
  for (unsigned i = 1; i < workers; ++i) threads_.emplace_back([this] { serve(); });
}

Pool::~Pool() {
  {
    const std::scoped_lock lock(guard_);
    closing_ = true;
  }
  wake_.notify_all();
  for (std::thread& thread : threads_) thread.join();
}

unsigned Pool::idle() const {
  const std::scoped_lock lock(guard_);
  return groups_.empty() ? idle_ : 0;
}

void Pool::run_one(Group& group, std::unique_lock<std::mutex>& lock) {
  const std::size_t index = group.next++;
  ++group.running;
  if (group.next == group.count) std::erase_if(groups_, [&](const auto& held) { return held.get() == &group; });
  lock.unlock();
  std::exception_ptr failed;
  try {
    (*group.work)(index);
  } catch (...) {
    failed = std::current_exception();
  }
  lock.lock();
  if (failed) {
    if (!group.failed) group.failed = failed;
    group.next = group.count;
    std::erase_if(groups_, [&](const auto& held) { return held.get() == &group; });
  }
  if (--group.running == 0 && group.next == group.count) settled_.notify_all();
}

void Pool::serve() {
  std::unique_lock lock(guard_);
  while (true) {
    ++idle_;
    wake_.wait(lock, [&] { return closing_ || !groups_.empty(); });
    --idle_;
    if (groups_.empty()) return;
    const std::shared_ptr<Group> group = groups_.front();
    run_one(*group, lock);
  }
}

void Pool::each(std::size_t count, const std::function<void(std::size_t)>& work) {
  if (count == 0) return;
  const auto group = std::make_shared<Group>();
  group->work = &work;
  group->count = count;
  std::unique_lock lock(guard_);
  groups_.push_front(group);
  if (count > 1) wake_.notify_all();
  while (group->next < group->count) run_one(*group, lock);
  settled_.wait(lock, [&] { return group->running == 0; });
  if (group->failed) std::rethrow_exception(group->failed);
}

}  // namespace chunksim::runs
