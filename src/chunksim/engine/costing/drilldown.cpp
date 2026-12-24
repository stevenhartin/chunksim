#include "costing/drilldown.hpp"

#include "model/pycompat.hpp"

namespace chunksim::costing {
namespace {

MaterialStep step_of(const Priced& priced, Sym label, double quantity) {
  MaterialStep out{str(label), priced.text(), str(priced.source), priced.hours, quantity, 0, {}};
  if (priced.traced)
    for (const auto& [child, name] : priced.inputs) out.children.push_back(step_of(*child, name, quantity));
  return out;
}

void rate(MaterialStep& node, double actions_per_hour, double per_hour) {
  node.per_hour = per_hour;
  for (MaterialStep& child : node.children) rate(child, actions_per_hour, per_hour * child.quantity);
}
// `root` with `per_hour` filled at every node, at the option's own rate: one
// action pays `xp_per_hour` over the hours it takes, and the climb is priced on
// `effective_xp_per_hour`.
void rate_material_tree(MaterialStep& root, const TrainingOption& option) {
  const double per_action = option.xp_per_hour * root.hours;
  if (per_action <= 0) return;
  const double actions = option.effective_xp_per_hour() / per_action;
  rate(root, actions, actions * root.quantity);
}

}  // namespace

DrillDown::DrillDown(const Reference& reference, const MapState& state, const Derived& derived, const Heuristics& priced)
    : setup(set_up(reference, state, derived, priced, reference.blobs->levels())) {}

std::optional<MaterialStep> DrillDown::step(Sym item, std::string_view route, Sym provider) {
  const Priced* found = setup.walk->candidate(item, route, provider);
  return found == nullptr ? std::nullopt : std::optional(step_of(*found, item, 1.0));
}

std::optional<MaterialStep> method_materials(const Reference& reference, const MapState& state, const Derived& derived,
                                             const Heuristics& priced, Sym skill, Sym task) {
  static const Sym recipe_source = intern("recipe");
  if (priced.xp_per_hour(task, skill).source != recipe_source || modelled_tasks(priced, skill).contains(str(task)))
    return std::nullopt;
  const Nested& valid = derived.challenges.valid;
  const Setup setup = set_up(reference, state, derived, priced, reference.blobs->levels(),
                             reference.book.challenge_experience(valid));
  const auto priced_material = [&](Sym item, double quantity) {
    const Priced* found = setup.walk->hours(item, quantity, true, true);
    if (found == nullptr)
      if (const Sym* aliased = material_aliases().find(item)) found = setup.walk->hours(*aliased, quantity, true, true);
    return found;
  };
  const auto chosen = reference.book.recipe_for_task(valid, task, skill, [&](Sym item, double quantity) {
    const Priced* found = priced_material(item, quantity);
    return found == nullptr ? std::nullopt : std::optional(found->hours * 3600.0);
  });
  if (!chosen || chosen->rate <= 0) return std::nullopt;

  const RecipeRow& recipe = *chosen->recipe;
  const double seconds = recipe.experience * 3600.0 / chosen->rate;
  MaterialStep out{.label = activity_name(str(task)),
                   .detail = py::general(recipe.experience) + " xp in " + py::fixed(seconds, 1) + "s (" +
                             py::fixed(chosen->materials, 1) + "s of it materials)",
                   .source = str(recipe_source),
                   .hours = seconds / 3600.0,
                   .children = {}};
  for (const RecipeMaterial& material : recipe.materials) {
    const Priced* found = priced_material(material.name, material.quantity);
    if (found == nullptr) return std::nullopt;
    out.children.push_back(step_of(*found, material.name, material.quantity));
  }
  for (const TrainingOption& option : training_options(derived, *reference.info, priced, skill)) {
    if (option.task != task) continue;
    rate_material_tree(out, option);
    break;
  }
  return out;
}

}  // namespace chunksim::costing
