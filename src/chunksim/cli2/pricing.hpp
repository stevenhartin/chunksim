#pragma once
#include "cli2/common.hpp"
#include "costing/as_dict.hpp"
#include "costing/estimate.hpp"

// One map priced, through the cache: what `estimate` and `training` both start from.
namespace chunksim::cli {

struct PricedMap {
  std::shared_ptr<const costing::Reference> reference;
  derived_cache::Pricing pricing;
};
// `map_id` chooses whose overrides and account apply; none for the export-wide report.
PricedMap price_map(const Loaded& loaded, const Dict& unlocked, const Derived& derived, std::optional<std::string_view> map_id,
                    bool refresh = false);

}  // namespace chunksim::cli
