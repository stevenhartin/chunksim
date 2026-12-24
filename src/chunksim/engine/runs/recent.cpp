#include "runs/recent.hpp"

#include <algorithm>

#include "model/json.hpp"
#include "model/sha256.hpp"

namespace chunksim::runs {

std::string state_key(const MapState& state, const Dict& unlocked) {
  std::string material;
  for (const Dict* branch :
       {state.rules, state.settings, state.manual_sections, state.manual_areas, state.manual_monsters,
        state.manual_equipment, state.backlogged_sources, state.max_skill, state.passive_skill,
        state.completed_challenges, state.checked_challenges, state.manual_tasks, state.backlog, state.active_tasks}) {
    json::dump(material, Value::of(branch), {.sort_keys = true});
    material += ',';
  }
  material += state.construction_locked ? "locked," : "open,";
  material += state.unresolved_sections_open ? "open," : "shut,";
  if (state.slayer_locked) {
    json::quote(material, str(state.slayer_locked->monster));
    material += ':' + std::to_string(state.slayer_locked->level) + ',';
  }
  std::vector<std::string_view> held;
  for (const auto& [chunk, _] : unlocked) held.push_back(str(chunk));
  std::ranges::sort(held);
  for (const std::string_view chunk : held) material.append(chunk) += ' ';
  return sha256(material);
}

std::shared_ptr<const Derived> Answers::derive(const MapState& state, const Dict& unlocked) {
  return derived_.get(state_key(state, unlocked), [&] {
    // The answer may point into the map it came from, and outlives whoever asked.
    struct Owned {
      MapState state;
      Derived derived;
    };
    auto owned = std::make_shared<Owned>(state);
    owned->derived = chunksim::derive(owned->state, unlocked);
    return std::shared_ptr<const Derived>(owned, &owned->derived);
  });
}

std::shared_ptr<const costing::PricedState> Answers::price(const std::shared_ptr<const costing::Reference>& reference,
                                                           const MapState& state, const Dict& unlocked, const Derived& derived,
                                                           const costing::dps_bridge::Spread& spread) {
  const std::string key = std::to_string(reinterpret_cast<std::uintptr_t>(reference.get())) + ' ' + state_key(state, unlocked);
  return priced_.get(key, [&] {
    struct Owned {
      std::shared_ptr<const costing::Reference> reference;
      costing::PricedState priced;
    };
    auto owned = std::make_shared<Owned>(reference, costing::priced_heuristics(*reference, state, derived, {}, spread));
    owned->priced.fights.reset();
    return std::shared_ptr<const costing::PricedState>(owned, &owned->priced);
  });
}

}  // namespace chunksim::runs
