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
  return groups_.empty() && idle_ > posted_.size() ? idle_ - static_cast<unsigned>(posted_.size()) : 0;
}

void Pool::withdraw(const Group& group) {
  const auto is_it = [&](const auto& held) { return held.get() == &group; };
  std::erase_if(groups_, is_it);
  std::erase_if(posted_, is_it);
}

void Pool::run_one(Group& group, std::unique_lock<std::mutex>& lock) {
  const std::size_t index = group.next++;
  ++group.running;
  if (group.next == group.count) withdraw(group);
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
    withdraw(group);
  }
  if (--group.running == 0 && group.next == group.count) settled_.notify_all();
}

void Pool::serve() {
  std::unique_lock lock(guard_);
  while (true) {
    ++idle_;
    wake_.wait(lock, [&] { return closing_ || !groups_.empty() || !posted_.empty(); });
    --idle_;
    if (groups_.empty() && posted_.empty()) return;
    const std::shared_ptr<Group> group = posted_.empty() ? groups_.front() : posted_.front();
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
  settle(*group, lock);
  if (group->failed) std::rethrow_exception(group->failed);
}

void Pool::settle(Group& group, std::unique_lock<std::mutex>& lock) {
  while (group.next < group.count) run_one(group, lock);
  settled_.wait(lock, [&] { return group.running == 0; });
}

// --- work posted ahead ---------------------------------------------------------

struct Pool::Ticket::Work {
  std::function<void()> once;
  std::function<void(std::size_t)> indexed = [this](std::size_t) { once(); };
  Group group;
};

Pool::Ticket Pool::post(std::function<void()> work) {
  Ticket out;
  out.pool_ = this;
  out.group_ = std::make_shared<Ticket::Work>();
  out.group_->once = std::move(work);
  out.group_->group.work = &out.group_->indexed;
  out.group_->group.count = 1;
  const std::scoped_lock lock(guard_);
  posted_.emplace_back(out.group_, &out.group_->group);
  wake_.notify_one();
  return out;
}
bool Pool::Ticket::done() const {
  if (pool_ == nullptr) return true;
  const std::scoped_lock lock(pool_->guard_);
  return group_->group.next == group_->group.count && group_->group.running == 0;
}
void Pool::Ticket::finish() {
  if (pool_ == nullptr) return;
  std::unique_lock lock(pool_->guard_);
  pool_->settle(group_->group, lock);
  if (group_->group.failed) std::rethrow_exception(group_->group.failed);
}
Pool::Ticket::~Ticket() {
  if (pool_ == nullptr) return;
  std::unique_lock lock(pool_->guard_);
  Group& group = group_->group;
  pool_->withdraw(group);
  group.next = group.count;
  pool_->settled_.wait(lock, [&] { return group.running == 0; });
}

}  // namespace chunksim::runs
