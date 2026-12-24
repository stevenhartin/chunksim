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

PricedMap price_map(const Loaded& loaded, const Derived& derived, RatesAhead& rates) {
  PricedMap out;
  out.reference = rates.get();
  runs::Pool pool(std::min(runs::available_cores(), 8u));  // past which there is too little for each to do
  out.pricing = costing::priced_heuristics(*out.reference, loaded.state(), derived, {}, pool.spread());
  return out;
}

}  // namespace chunksim::cli
