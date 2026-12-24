// The panels' own questions: what an item can come from, what a route is made
// of, and what one action of a training method consumes.
//
// The estimate keeps only the winner of each of these. All three read the same
// walk it does, so a row here cannot disagree with the number it explains.
#pragma once
#include "costing/estimate.hpp"

namespace chunksim::costing {

// One thing a route is made of, and what that is made of in turn.
struct MaterialStep {
  std::string label, detail, source;
  double hours = 0;
  double quantity = 1;
  double per_hour = 0;  // a training method's: how many an hour of it takes
  std::vector<MaterialStep> children;
};

struct DrillDown {
  DrillDown(const Reference& reference, const MapState& state, const Derived& derived, const Heuristics& priced);

  std::vector<ItemRoute> routes(Sym item) { return setup.walk->routes(item); }
  std::optional<MaterialStep> step(Sym item, std::string_view route, Sym provider);

  Setup setup;
};

// The materials behind one method, scaled to an hour of training by it.
//
// Unset for a method whose rate is not a recipe's - a scraped figure, a model's
// own - because nothing says which materials that number assumed.
std::optional<MaterialStep> method_materials(const Reference& reference, const MapState& state, const Derived& derived,
                                             const Heuristics& priced, Sym skill, Sym task);

}  // namespace chunksim::costing
