#include "cli2/pricing.hpp"

namespace chunksim::cli {

PricedMap price_map(const Loaded& loaded, const Dict& unlocked, const Derived& derived, std::optional<std::string_view> map_id, bool refresh) {
  PricedMap out;
  out.reference = std::make_shared<const costing::Reference>(loaded.world.info, costing::load_reference({}, map_id));
  const derived_cache::Keys keys(loaded.state(), loaded.world.digests);
  out.pricing = derived_cache::enrich(
      [&] {
        costing::PricedState priced = costing::priced_heuristics(*out.reference, loaded.state(), derived);
        return derived_cache::Pricing{std::move(priced.heuristics), std::move(priced.coverage)};
      },
      keys.enrichment(unlocked, derived_cache::pricing_digests({}, map_id)), {.refresh = refresh});
  return out;
}

}  // namespace chunksim::cli
