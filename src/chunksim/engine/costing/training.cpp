#include "costing/training.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "model/experience.hpp"
#include "model/pycompat.hpp"

namespace chunksim::costing {
namespace {

constexpr std::string_view kPrefix = "training/";

// The task a modelled method's knob names, or nothing.
std::string_view knob_task(const std::string& knob) {
  if (!knob.starts_with(kPrefix)) return {};
  const std::string_view rest = std::string_view(knob).substr(kPrefix.size());
  return rest.substr(0, rest.rfind('/'));
}

double computed_material(const OMap<double>& table, const ComputedMethod& option) {
  if (!option.knob.starts_with(kPrefix)) return 0.0;
  const Sym task = find_sym(knob_task(option.knob));
  const double* found = task == kNoSym ? nullptr : table.find(task);
  return found == nullptr ? 0.0 : *found;
}

// Gathering seconds per XP, **only where the rate does not already have
// them.**
//
// The two rate sources measure different things and adding the same seconds
// to both counts them twice. A money-making guide quotes a method with its
// materials to hand - "299,000 an hour at anglerfish" describes the range,
// not the trip before it - so the gathering has to be added. A
// `recipe_rates` figure is `experience * 3600 / (0.6*ticks + materials +
// overhead)`, which already *is* the whole cycle, so adding it again halves
// the method.
//
// Measured on a simulated run of the second map when this was found: 653
// options carried a
// computed rate and had their materials charged twice, against 58 with a
// guide rate that were correct. `Build a ~|4-poster|~` read 9,270/hr against
// a true 18,187.
//
// Keyed on the source rather than on a flag, because the layering is what
// decides it: `recipe_rates.apply` puts a computed rate *below* a scraped
// one, so whichever survives is what the option is priced on.
//
// **Guardians of the Rift is the second such source, and it is not a recipe
// at all.** Its essence is mined inside the minigame - that is most of what
// the twenty minutes is - and the wiki's figure is what comes out of the
// whole thing, so charging the rune's essence again would bill the same work
// twice. It is the one activity here where "gather" and "train" are not two
// steps that could be timed apart.
const std::unordered_set<Sym>& all_inclusive_sources() {
  static const std::unordered_set<Sym> sources{intern("recipe"), intern(kGotrSource), intern(kTitheSource),
                                               intern("spell")};
  return sources;
}
double material_cost(const Heuristics& heuristics, Sym name, const Rate& rate) {
  if (all_inclusive_sources().contains(rate.source)) return 0.0;
  const double* found = heuristics.material_seconds_per_xp.find(name);
  return found == nullptr ? 0.0 : *found;
}

// `"Anyx6"` -> `((), 6)`; `"Cooking"` -> `(("Cooking",), 1)`.
std::pair<std::vector<std::string>, std::int64_t> reward_key(const std::string& key) {
  std::string_view names = key;
  std::int64_t count = 1;
  if (const std::size_t at = key.rfind('x'); at != std::string::npos && at > 0 && at + 1 < key.size() &&
                                             key.find_first_not_of("0123456789", at + 1) == std::string::npos) {
    names = names.substr(0, at);
    count = std::stoll(key.substr(at + 1));
  }
  std::vector<std::string> parts;
  for (std::size_t from = 0; from <= names.size();) {
    const std::size_t bar = std::min(names.find('|', from), names.size());
    if (const std::string_view part = py::strip(names.substr(from, bar - from)); !part.empty()) parts.emplace_back(part);
    from = bar + 1;
  }
  if (parts.size() == 1 && parts.front() == "Any") parts.clear();
  return {std::move(parts), count};
}

}  // namespace

double TrainingOption::effective_xp_per_hour() const {
  if (xp_per_hour <= 0) return 0.0;
  const double earned = 1.0 + std::max(0.0, material_xp_per_xp);
  if (material_seconds_per_xp <= 0) return xp_per_hour * earned;
  return 3600.0 * earned / (3600.0 / xp_per_hour + material_seconds_per_xp);
}

double TrainingBand::material_hours() const {
  if (published_xp_per_hour <= 0 || xp_per_hour <= 0) return 0.0;
  const double paid = static_cast<double>(xp);
  return paid / xp_per_hour - paid / published_xp_per_hour;
}

std::unordered_set<std::string> modelled_tasks(const Heuristics& heuristics, Sym skill) {
  std::unordered_set<std::string> found;
  const auto* options = heuristics.computed.find(skill);
  if (options == nullptr) return found;
  const std::string suffix = "/" + str(skill);
  for (const ComputedMethod& option : *options) {
    if (option.xp_per_hour <= 0 || !option.knob.starts_with(kPrefix) || !option.knob.ends_with(suffix)) continue;
    std::string task = option.knob.substr(kPrefix.size(), option.knob.size() - kPrefix.size() - suffix.size());
    const Sym known = find_sym(task);
    if (known == kNoSym || !heuristics.pinned.contains(known)) found.insert(std::move(task));
  }
  return found;
}

std::vector<TrainingOption> training_options(const Derived& derived, const ChunkInfo& info, const Heuristics& heuristics,
                                             Sym skill) {
  std::vector<TrainingOption> found;
  if (const auto* options = heuristics.computed.find(skill))
    for (const ComputedMethod& option : *options)
      if (option.xp_per_hour > 0)
        found.push_back({str(option.method), option.level, option.xp_per_hour, option.match,
                         computed_material(heuristics.material_seconds_per_xp, option),
                         computed_material(heuristics.material_xp_per_xp, option), intern(""), option.knob, intern("")});
  const auto modelled = modelled_tasks(heuristics, skill);
  static const Sym defaulted = intern("default");
  for (const auto& [name, _] : sub(derived.challenges.valid, skill)) {
    const Challenge* challenge = info.challenge(skill, name);
    if (challenge == nullptr || !challenge->primary) continue;
    const Rate rate = heuristics.xp_per_hour(name, skill);
    if (rate.match == defaulted || modelled.contains(str(name))) continue;
    std::optional<int> level;
    if (challenge->level.is_num()) level = static_cast<int>(challenge->level.num());
    const double* credit = heuristics.material_xp_per_xp.find(name);
    found.push_back({activity_name(str(name)), level, rate.value, rate.match, material_cost(heuristics, name, rate),
                     credit == nullptr ? 0.0 : *credit, rate.source,
                     std::string(kPrefix) + str(name) + "/" + str(skill), name});
  }
  std::ranges::stable_sort(found, std::greater{}, &TrainingOption::effective_xp_per_hour);
  return found;
}

std::vector<TrainingBand> training_bands(const std::vector<TrainingOption>& options, std::int64_t start_xp, int target_level,
                                         double floor) {
  const std::int64_t target_xp = xp_for_level(std::min(target_level, kMaxLevel));
  if (start_xp >= target_xp) return {};
  struct Step {
    int level;
    double rate;
    const TrainingOption* option;
    std::int64_t opens;
  };
  std::vector<Step> ranked;
  for (const TrainingOption& option : options)
    ranked.push_back({std::max(1, option.level.value_or(1)), option.effective_xp_per_hour(), &option, 0});
  std::ranges::stable_sort(ranked, [](const Step& a, const Step& b) {
    if (a.level != b.level) return a.level < b.level;
    return a.rate != b.rate ? a.rate > b.rate : a.option->method < b.option->method;
  });
  // A running maximum: a slow method decides a climb only where it is the only one.
  std::vector<Step> steps;
  std::set<std::int64_t> edges{start_xp, target_xp};
  double best = 0.0;
  for (Step& step : ranked) {
    if (step.rate <= best) continue;
    best = step.rate;
    step.opens = xp_for_level(step.level);
    if (start_xp < step.opens && step.opens < target_xp) edges.insert(step.opens);
    steps.push_back(step);
  }
  std::vector<TrainingBand> bands;
  for (auto lower = edges.begin(), upper = std::next(lower); upper != edges.end(); ++lower, ++upper) {
    const Step* open = nullptr;
    for (const Step& step : steps)
      if (step.opens <= *lower) open = &step;
    TrainingBand band{level_for_xp(*lower), level_for_xp(*upper), *upper - *lower, floor, {}, intern("default"), floor, {}};
    if (open != nullptr) {
      band.xp_per_hour = open->rate;
      band.method = open->option->method;
      band.match = open->option->match;
      band.published_xp_per_hour = open->option->xp_per_hour;
      band.knob = open->option->knob;
    }
    bands.push_back(std::move(band));
  }
  return bands;
}

std::pair<OMap<std::int64_t>, std::vector<LampGrant>> quest_xp_grants(const Derived& derived, const ChunkInfo& info) {
  std::pair<OMap<std::int64_t>, std::vector<LampGrant>> out;
  const Sym quest = intern("Quest");
  for (const CategoryTasks& category : derived.other) {
    if (category.category != quest) continue;
    for (const TaskGroup& group : category.groups)
      for (const Sym name : group.active) {
        const Challenge* challenge = info.challenge(quest, name);
        const Value* reward = challenge == nullptr ? nullptr : get(*challenge->raw, "XpReward");
        if (reward == nullptr || reward->as_dict() == nullptr) continue;
        for (const auto& [key, value] : *reward->dict) {
          if (!value.is_strict_num()) continue;
          auto [skills, count] = reward_key(str(key));
          const auto xp = static_cast<std::int64_t>(value.num());
          if (skills.size() == 1 && count == 1)
            out.first[intern(skills.front())] += xp;
          else
            out.second.push_back({group.name, std::move(skills), xp, count});
        }
      }
  }
  std::ranges::stable_sort(out.second, [](const LampGrant& a, const LampGrant& b) {
    return a.quest != b.quest ? a.quest < b.quest : a.xp > b.xp;
  });
  return out;
}

}  // namespace chunksim::costing
