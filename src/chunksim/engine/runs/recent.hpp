// What a long-lived server has worked out lately, so asking again is a lookup.
//
// Deriving a map takes about 45 ms and pricing one about as long again, which a
// command can afford every time and a window cannot: opening a tab, then
// another, then a tooltip asks three questions of one world. So the GUI keeps
// the last few answers. **Nothing here is written down**: a program that runs
// once has nobody to remember for, and what was stored on disk cost a new batch
// more to write than it ever saved.
//
// **An answer is filed under what it was worked out from**, never under a map's
// name, so a map that is fetched, edited or ticked is a different question rather
// than a stale answer. The export is the exception: an `Answers` is for one, and
// goes when it does. Reference data is told apart by *which object* it is, since
// a changed file is read into a new one, and an entry holds on to its own so
// that the address cannot come round again.
//
// **Whoever asks second waits for the first.** A page opening asks half a dozen
// questions at once, and each would otherwise derive the same world.
#pragma once
#include <functional>
#include <future>
#include <list>
#include <mutex>

#include "costing/estimate.hpp"

namespace chunksim::runs {

// The last few of one kind of answer, the longest unasked-for dropped first.
template <class T>
class Recent {
 public:
  using Answer = std::shared_ptr<const T>;
  explicit Recent(std::size_t most) : most_(most) {}

  // A failure reaches everybody waiting on it and is then forgotten.
  Answer get(const std::string& key, const std::function<Answer()>& make) {
    std::promise<Answer> promised;
    {
      std::unique_lock lock(guard_);
      for (auto held = held_.begin(); held != held_.end(); ++held)
        if (held->first == key) {
          held_.splice(held_.begin(), held_, held);
          const std::shared_future<Answer> answer = held->second;
          lock.unlock();
          return answer.get();
        }
      held_.emplace_front(key, promised.get_future().share());
      if (held_.size() > most_) held_.pop_back();
    }
    try {
      Answer made = make();
      promised.set_value(made);
      return made;
    } catch (...) {
      promised.set_exception(std::current_exception());
      const std::scoped_lock lock(guard_);
      held_.remove_if([&](const auto& entry) { return entry.first == key; });
      throw;
    }
  }

 private:
  const std::size_t most_;
  std::mutex guard_;
  std::list<std::pair<std::string, std::shared_future<Answer>>> held_;  // newest first
};

// Everything `derive` reads of a map, less the export it is read against.
std::string state_key(const MapState& state, const Dict& unlocked);

class Answers {
 public:
  // A few maps' worth, and enough of a run to step back and forth over. A world
  // is some 5 MB, so this is what a window costs in memory for being quick.
  explicit Answers(std::size_t worlds = 16, std::size_t prices = 8) : derived_(worlds), priced_(prices) {}

  std::shared_ptr<const Derived> derive(const MapState& state, const Dict& unlocked);
  // `derived` is this state's own. The fights are not kept.
  std::shared_ptr<const costing::PricedState> price(const std::shared_ptr<const costing::Reference>& reference, const MapState& state,
                                                    const Dict& unlocked, const Derived& derived,
                                                    const costing::dps_bridge::Spread& spread = {});

 private:
  Recent<Derived> derived_;
  Recent<costing::PricedState> priced_;
};

}  // namespace chunksim::runs
