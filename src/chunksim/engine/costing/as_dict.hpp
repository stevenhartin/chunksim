// Every costing result as plain data: what Python's `as_dict` gave, and so
// what `--export-json` writes and the GUI is answered with.
#pragma once
#include "costing/coverage.hpp"
#include "costing/estimate.hpp"
#include "derive/as_dict.hpp"

namespace chunksim::costing {

Value as_dict(const dps_bridge::Coverage& coverage, Arena& arena);
Value as_dict(const slayer::MasterRate& rate, Arena& arena);
Value as_dict(const TrainingOption& option, Arena& arena);
Value as_dict(const TrainingBand& band, Arena& arena);
Value as_dict(const EstimateResult& result, Arena& arena);
Value as_dict(const coverage::MethodStatus& row, Arena& arena);

}  // namespace chunksim::costing
