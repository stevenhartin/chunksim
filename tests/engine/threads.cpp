// What several threads do to the engine at once, as `engine.threads`: a race is
// lost inside one call, so the threads have to be started on this side.
#include "reflect.hpp"

#include <atomic>
#include <random>
#include <unordered_map>

#include "model/flat.hpp"
#include "model/value.hpp"
#include "runs/pool.hpp"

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

}  // namespace threads

namespace {
constexpr const char* stem_threads = std::define_static_string("threads");
void fill_threads(reflected::Module& into) { reflected::walk<^^threads, ^^stem_threads, true>(into); }
const reflected::Register registered_threads{"threads", &fill_threads};
}  // namespace
