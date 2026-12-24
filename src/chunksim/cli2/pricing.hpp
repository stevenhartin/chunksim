#pragma once
#include <future>

#include "cli2/common.hpp"
#include "costing/as_dict.hpp"
#include "costing/estimate.hpp"

// One map priced: what `estimate` and `training` both start from.
namespace chunksim::cli {

struct PricedMap {
  std::shared_ptr<const costing::Reference> reference;
  costing::PricedState pricing;
};
// The rates a map is priced with, read beside whatever the command does first.
// `map_id` chooses whose overrides and account apply; none for the export-wide report.
class RatesAhead {
 public:
  explicit RatesAhead(std::optional<std::string> map_id);
  RatesAhead(const RatesAhead&) = delete;
  // The export is in hand: go on to join the two.
  void meet(const World& world);
  std::shared_ptr<const costing::Reference> get();

  const std::optional<std::string> map_id;

 private:
  std::future<std::shared_ptr<const costing::ReferenceBlobs>> blobs_;
  std::future<std::shared_ptr<const costing::Reference>> joined_;
};
PricedMap price_map(const Loaded& loaded, const Derived& derived, RatesAhead& rates);

}  // namespace chunksim::cli
