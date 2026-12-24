// What several threads do to the engine at once, as `engine.threads`: a race is
// lost inside one call, so the threads have to be started on this side.
#include "reflect.hpp"

#include <atomic>
#include <barrier>
#include <random>
#include <unordered_map>

#include "model/flat.hpp"
#include "model/value.hpp"
#include "runs/pool.hpp"
#include "runs/recent.hpp"

namespace threads {

// Every thread interns the same `count` names, each starting somewhere else.
// How many times two of them disagreed about one, or about what it says.
int interned_apart(int count, int threads, const std::string& prefix) {
  std::vector<std::vector<chunksim::Sym>> found(static_cast<std::size_t>(threads), std::vector<chunksim::Sym>(static_cast<std::size_t>(count)));
  std::atomic<int> wrong = 0;
  {
    std::vector<std::jthread> running;
    for (int t = 0; t < threads; ++t)
      running.emplace_back([&, t] {
        for (int i = 0; i < count; ++i) {
          const int n = (i + t * count / threads) % count;
          const std::string name = prefix + std::to_string(n);
          const chunksim::Sym id = chunksim::intern(name);
          if (chunksim::str(id) != name || chunksim::find_sym(name) != id) ++wrong;
          found[static_cast<std::size_t>(t)][static_cast<std::size_t>(n)] = id;
        }
      });
  }
  for (const auto& ids : found) wrong += ids != found.front();
  return wrong;
}

// `FlatMap` against the standard library's over the same random keys.
int flat_disagreements(int seed, int steps, int range) {
  std::mt19937_64 random(static_cast<std::uint64_t>(seed));
  chunksim::FlatMap<std::uint64_t, int, chunksim::MixHash> flat;
  std::unordered_map<std::uint64_t, int> known;
  int wrong = 0;
  for (int i = 0; i < steps; ++i) {
    const std::uint64_t key = random() % static_cast<std::uint64_t>(range);
    const int* held = flat.find(key);
    const auto at = known.find(key);
    wrong += (held == nullptr) != (at == known.end()) || (held != nullptr && *held != at->second);
    if (i % 2 == 0) {
      const auto [value, fresh] = flat.try_emplace(key, i);
      const auto [other, first] = known.try_emplace(key, i);
      wrong += fresh != first || *value != other->second;
    }
  }
  return wrong + (flat.size() != known.size());
}

// Posted work, finished newest first.
std::vector<int> posted(int workers, int count) {
  chunksim::runs::Pool pool(static_cast<unsigned>(workers));
  std::vector<int> out(static_cast<std::size_t>(count));
  std::vector<chunksim::runs::Pool::Ticket> tickets;
  for (int i = 0; i < count; ++i) tickets.push_back(pool.post([&out, i] { out[static_cast<std::size_t>(i)] = i * i; }));
  while (!tickets.empty()) {
    tickets.back().finish();
    if (!tickets.back().done()) out.push_back(-1);
    tickets.pop_back();
  }
  return out;
}
// How much of what was posted and let go of went on running afterwards.
int outlived(int workers, int count) {
  chunksim::runs::Pool pool(static_cast<unsigned>(workers));
  std::atomic<int> late = 0;
  for (int i = 0; i < count; ++i) {
    std::atomic<bool> gone = false;
    {
      const auto ticket = pool.post([&] {
        std::this_thread::yield();
        late += gone;
      });
    }
    gone = true;
  }
  return late;
}
// What a failure in posted work comes back as.
std::string failed(int workers) {
  chunksim::runs::Pool pool(static_cast<unsigned>(workers));
  auto ticket = pool.post([] { throw std::runtime_error("lost"); });
  try {
    ticket.finish();
  } catch (const std::runtime_error& error) {
    return error.what();
  }
  return "";
}

// How many times one answer was worked out when every thread wanted it together.
int worked_out(int workers) {
  chunksim::runs::Recent<int> recent(4);
  std::atomic<int> made = 0;
  std::barrier together(workers);
  std::vector<std::jthread> running;
  for (int t = 0; t < workers; ++t)
    running.emplace_back([&] {
      together.arrive_and_wait();
      recent.get("one", [&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return std::make_shared<const int>(++made);
      });
    });
  running.clear();
  return made;
}
// Which of the keys asked for in turn had to be worked out.
std::vector<int> remembered(const std::vector<int>& asked, int most) {
  chunksim::runs::Recent<int> recent(static_cast<std::size_t>(most));
  std::vector<int> made;
  for (const int key : asked)
    recent.get(std::to_string(key), [&] {
      made.push_back(key);
      return std::make_shared<const int>(key);
    });
  return made;
}
// How many threads heard of a failure; -1 where asking again did not start afresh.
int failed_then_answered(int workers) {
  chunksim::runs::Recent<int> recent(4);
  std::atomic<int> told = 0;
  {
    std::vector<std::jthread> running;
    for (int t = 0; t < workers; ++t)
      running.emplace_back([&] {
        try {
          recent.get("one", []() -> std::shared_ptr<const int> { throw std::runtime_error("lost"); });
        } catch (const std::runtime_error&) {
          ++told;
        }
      });
  }
  return *recent.get("one", [] { return std::make_shared<const int>(7); }) == 7 ? told.load() : -1;
}

}  // namespace threads

namespace {
constexpr const char* stem_threads = std::define_static_string("threads");
void fill_threads(reflected::Module& into) { reflected::walk<^^threads, ^^stem_threads, true>(into); }
const reflected::Register registered_threads{"threads", &fill_threads};
}  // namespace
