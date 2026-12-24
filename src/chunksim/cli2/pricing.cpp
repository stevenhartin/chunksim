#include "cli2/pricing.hpp"

#include <algorithm>

#include "runs/pool.hpp"

namespace chunksim::cli {

RatesAhead::RatesAhead(std::optional<std::string> of)
    : map_id(std::move(of)), blobs_(std::async(std::launch::async, [this] { return costing::load_reference({}, map_id); })) {}

void RatesAhead::meet(const World& world) {
  joined_ = std::async(std::launch::async, [this, info = world.info] {
    return std::make_shared<const costing::Reference>(info, blobs_.get());
  });
}
std::shared_ptr<const costing::Reference> RatesAhead::get() { return joined_.get(); }

PricedMap price_map(const Loaded& loaded, const Dict& unlocked, const Derived& derived, RatesAhead& rates, bool refresh) {
  PricedMap out;
  out.reference = rates.get();
  const derived_cache::Keys keys(loaded.state(), loaded.world.digests);
  out.pricing = derived_cache::enrich(
      [&] {
        runs::Pool pool(std::min(runs::available_cores(), 8u));  // past which there is too little for each to do
        costing::PricedState priced = costing::priced_heuristics(*out.reference, loaded.state(), derived, {}, pool.spread());
        return derived_cache::Pricing{std::move(priced.heuristics), std::move(priced.coverage)};
      },
      keys.enrichment(unlocked, derived_cache::pricing_digests({}, rates.map_id)), {.refresh = refresh});
  return out;
}

}  // namespace chunksim::cli
