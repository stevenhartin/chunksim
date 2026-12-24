// Farming, which is measured in days rather than hours.
//
// **Every other skill in this project is a rate, and Farming is not.** A crop
// grows for hours or days while you do something else, so what limits the skill
// is how many harvests a day you get round to. Priced as a rate it came out at
// **75,353 hours for 1 to 99** off the one method the recipe data reached
// (supercompost, 8.5 xp for fifteen watermelons), which is the kind of number
// that says the model is wrong rather than the skill is slow.
//
// So this reports **two** answers and they measure different things:
//
// - `active_hours` - time actually spent planting and harvesting. It is small,
//   it is comparable with every other skill's hours, and it is what goes in the
//   estimate's bucket.
// - `days` - calendar time, from how many harvests a day the schedule allows.
//   It is the thing that actually constrains Farming and is reported beside the
//   hours rather than added to them, because a day of waiting is not a day of
//   playing.
//
// **The schedule is the model.** `DEFAULT_HARVESTS_PER_DAY` says how many
// harvests of each kind a player gets through in a day, and every number in it is
// a stated figure rather than a measurement - redwood at 0.14 is one a week
// because that is how long it takes to grow, hardwood at 0.33 is one every three
// days, and eight herb runs is a reasonably attentive day. Tunable under
// `farming` in `heuristics/overrides.json`.
//
// **What is deliberately not farmed**: hops and flowers (nobody trains on them),
// belladonna, spirit trees and celastrus (gated, or with no reliable seed
// source). They are absent from the schedule rather than set to zero, so adding
// one back is a line in the overrides file rather than a code change.
//
// The crop data is `remote/farming.py`'s. `xp` there is per *item* and `plantXp`
// is once, so a harvest pays `plant + xp * yield` - and yield is one for a tree,
// which is checked once, against several for a herb or an allotment.
#include "costing/activities.hpp"
#include "costing/supplies.hpp"

namespace chunksim::costing::farming {
namespace {

// Harvests a day, by schedule key. See the module docstring: stated figures,
// and the model rather than an input to it.
const Lut<double> kDefaultHarvestsPerDay = {
  {"Fruit tree", 1.0},
  {"Tree", 3.0},
  {"Cactus", 3.0},
  {"Bush", 3.0},
  {"Allotment", 8.0},
  {"Herb", 8.0},
  {"Hardwood", 1.0 / 3.0},
  {"Redwood", 1.0 / 7.0},
};
// `Special` covers everything the module could not classify, so the schedule
// key for those comes from the crop's own name. Anything not listed here and
// not in `DEFAULT_HARVESTS_PER_DAY` by patch type is not farmed.
const Lut<const char*> kSpecialKeys = {
  {"Cactus spine", "Cactus"},
  {"Potato cactus", "Cactus"},
  {"Teak tree", "Hardwood"},
  {"Mahogany tree", "Hardwood"},
  {"Camphor tree", "Hardwood"},
  {"Ironwood tree", "Hardwood"},
  {"Rosewood tree", "Hardwood"},
  {"Redwood tree", "Redwood"},
};
// Items a harvest yields, where the crop does not yield exactly one. The
// first four are the calculator's own published assumptions; herbs and
// allotments are **ours**, standing in for a `ChanceToSave` whose per-crop
// `Chance1`/`Chance99` live in the calculator's JavaScript and in no page this
// can read. Six is roughly three harvest lives plus supercompost.
//
// It matters less than it looks: a magic tree is 13,914 xp against a ranarr's
// 30, so the trees carry the climb and the assumption moves the total by
// very little.
const Lut<double> kYields = {{"Herb", 6.0}, {"Allotment", 6.0}, {"Bush", 4.0}};
const Lut<double> kCropYields = {
  {"Cactus spine", 3.0},
  {"Potato cactus", 6.0},
  {"Grapes", 10.0},
  {"Celastrus tree", 6.0},
};
// The export's own marker for a herb grown in an ordinary patch. Both are
// required: `Category` alone also catches the allotments and trees, and
// `Objects` alone would catch anything else standing at a herb patch. The
// three Chambers of Xeric herbs (`buchu`, `golpar`, `noxifer`) carry neither
// and are correctly left out - they are not farmed, they are found.
constexpr const char* kHerbCategory = "Normal Farming";
constexpr const char* kHerbPatch = "Herb patch";
// Export span -> the crop name `Module:Skill calc/Farming` uses, for the
// eleven that differ. **A vocabulary difference and nothing more**: every one
// of these lands in the same bucket its neighbours do once it joins, so what
// the table buys is the *sentence* a reader sees rather than a rate.
//
// Three shapes, all of which turn up elsewhere in this project: a plural the
// calculator writes and upstream does not (`Marigolds`), a `(Farming)`
// disambiguator the calculator carries (`Oak (Farming)`), and the calculator
// naming the *product* where upstream names the plant (`Calquat fruit`,
// `Cactus spine`, and the three anima seeds).
const Lut<const char*> kCropAliases = {
  {"attas plant", "Attas"},
  {"cactus (farming)", "Cactus spine"},
  {"calquat tree", "Calquat fruit"},
  {"huasca", "Huasca"},
  {"iasor plant", "Iasor"},
  {"kronos plant", "Kronos"},
  {"marigold", "Marigolds"},
  {"nasturtium", "Nasturtiums"},
  {"oak tree", "Oak (Farming)"},
  {"willow tree", "Willow Tree (Farming)"},
  {"zamorak's grapes", "Grapes"},
};
// Upstream's own patch name -> the schedule line it is, for the patches that
// are one. **The second half of the join, and the better half**: a crop
// challenge states `Objects: ["Hops Patch"]` whether or not the calculator's
// table has heard of the crop, so where `CROP_ALIASES` is a rename this is
// upstream telling us what kind of thing a crop is.
//
// `flax`, `hemp` and `cotton` are why it exists: all three are planted in a
// hops patch exactly as barley and the four hops are, and none of them has a
// row in `Module:Skill calc/Farming`. Upstream says `Hops Patch` on all
// eight, so they classify together without the calculator having to catch up.
//
// **`Hops` and `Flower` are deliberately absent from
// `DEFAULT_HARVESTS_PER_DAY`** and are listed here anyway, because the point
// is to reach the "not in the schedule" sentence rather than to fall off the
// end of the join. A patch not named here, and a challenge that states no
// patch at all, keep `unpriced`.
const Lut<const char*> kPatchKeys = {
  {"allotment patch", "Allotment"},
  {"bush patch", "Bush"},
  {"cactus patch", "Cactus"},
  {"flower patch", "Flower"},
  {"fruit tree patch", "Fruit tree"},
  {"hardwood tree patch", "Hardwood"},
  {"herb patch", "Herb"},
  {"hops patch", "Hops"},
  {"redwood tree patch", "Redwood"},
  {"tree patch", "Tree"},
};

bool holds(const Challenge& challenge, std::string_view field, std::string_view wanted) {
  return std::ranges::any_of(names_in(challenge, field), [&](Sym name) { return str(name) == wanted; });
}

// Items one harvest of `crop` gives.
double expected_yield(const Crop& crop) {
  if (const double* named = kCropYields.find(crop.name)) return *named;
  const double* by_patch = kYields.find(crop.patch);
  return by_patch == nullptr ? 1.0 : *by_patch;
}

// Experience one harvest pays: planting once, then per item taken.
double harvest_experience(const Crop& crop) { return crop.plant_experience + crop.experience * expected_yield(crop); }

// Which line of the schedule `crop` belongs to, or `None` if unfarmed.
Sym schedule_key(const Crop& crop) {
  if (kDefaultHarvestsPerDay.contains(crop.patch)) return crop.patch;
  const char* const* special = kSpecialKeys.find(crop.name);
  return special == nullptr ? kNoSym : intern(*special);
}

// The schedule line upstream's own `Objects` says this crop grows on.
Sym patch_key(const Challenge& challenge) {
  for (const Sym name : names_in(challenge, "Objects"))
    if (const char* const* found = kPatchKeys.find(intern(py::lower(py::strip(str(name)))))) return intern(*found);
  return kNoSym;
}

// The crop a `Grow a ~|...|~` challenge is about, or `None`.
//
// Joined on upstream's own marked span, which is what `~|...|~` is for -
// the challenge states no `Output` for a crop and its verb-stripped words
// are a sentence. Doses of vocabulary are stripped in the order they matter:
// the `grimy ` prefix first, then `CROP_ALIASES`.
using ByName = std::unordered_map<std::string, const Crop*>;  // lower-cased

ByName by_name_of(const std::vector<Crop>& crops) {
  ByName out;
  for (const Crop& crop : crops) out[py::lower(str(crop.name))] = &crop;
  return out;
}

const Crop* crop_for(std::string_view task, const ByName& by_name) {
  const std::size_t open = task.find("~|");
  if (open == std::string_view::npos) return nullptr;
  task.remove_prefix(open + 2);
  const std::size_t close = task.rfind("|~");
  if (close == std::string_view::npos) return nullptr;
  const std::string span = py::lower(py::strip(task.substr(0, close)));
  if (span.empty()) return nullptr;
  constexpr std::string_view grimy = "grimy ";
  for (const std::string& key : {span, span.starts_with(grimy) ? span.substr(grimy.size()) : span}) {
    if (const auto found = by_name.find(key); found != by_name.end()) return found->second;
    if (const char* const* alias = kCropAliases.find(intern(key)))
      if (const auto found = by_name.find(py::lower(*alias)); found != by_name.end()) return found->second;
  }
  return nullptr;
}

double total(const std::vector<Run>& runs, auto&& of) {
  std::vector<double> all;
  for (const Run& run : runs) all.push_back(of(run));
  return py::sum(all);
}

}  // namespace

double Plan::xp_per_day() const { return total(runs, [](const Run& run) { return run.xp_per_day(); }); }
double Plan::harvests_per_day() const { return total(runs, [](const Run& run) { return run.harvests_per_day; }); }
// Calendar days to earn `experience` on this schedule.
double Plan::days_for(double experience) const { return xp_per_day() > 0 ? experience / xp_per_day() : 0.0; }

OMap<double> harvests_per_day(const OMap<double>& schedule) {
  OMap<double> rates = kDefaultHarvestsPerDay;
  for (const auto& [key, often] : schedule) rates[key] = often;
  return rates;
}

// `{task: herbs per action}` for every herb a map can grow.
//
// **What stops the item walk charging a whole seed against one herb.** A
// ranarr seed prices at 163s and a patch returns 8.8 herbs for it, so the
// per-herb cost is 19s rather than 169s - and a grimy ranarr weed was the
// single most expensive thing in Herblore's inputs. See
// `Heuristics.harvest_yield`, which this fills, and `estimate._route_hours`,
// which spends it.
//
// Joined on upstream's own `Category`/`Objects` rather than on the task's
// words, for the reason every join in this project prefers a field: the
// export says which challenges are ordinary farming and which are not.
OMap<double> harvest_yields(const ChunkInfo& info, const Nested& valid) {
  OMap<double> found;
  const Sym skill = intern("Farming");
  for (const auto& [task, _] : sub(valid, skill))
    if (const Challenge* challenge = info.challenge(skill, task); challenge != nullptr && challenge->primary &&
                                                                  holds(*challenge, "Category", kHerbCategory) &&
                                                                  holds(*challenge, "Objects", kHerbPatch))
      found[task] = kHerbsPerSeed;
  return found;
}

// The best crop for each line of the schedule at `level`.
//
// Best by experience per harvest rather than by level: the two usually agree,
// and where they do not the payout is what matters.
//
// `reachable_seeds`, when given, drops a crop whose seed this map cannot get
// - a farming schedule you have no seeds for is not a schedule.
Plan plan_for(const std::vector<Crop>& crops, int level, const OMap<double>& rates) {
  OMap<const Crop*> best;
  for (const Crop& crop : crops) {
    const Sym key = schedule_key(crop);
    const double* often = key == kNoSym ? nullptr : rates.find(key);
    if (often == nullptr || *often <= 0 || crop.level > level) continue;
    const Crop*& standing = best[key];
    if (standing == nullptr || harvest_experience(crop) > harvest_experience(*standing)) standing = &crop;
  }
  Plan plan;
  for (const auto& [key, crop] : best)
    plan.runs.push_back({key, crop->name, crop->level, harvest_experience(*crop), *rates.find(key)});
  std::ranges::sort(plan.runs, {}, [](const Run& run) -> const std::string& { return str(run.key); });
  return plan;
}

// `{task: why}` for every crop the schedule already answers for.
//
// **The report was contradicting the estimate.** `plan_for` picks one crop
// per line of the schedule and the estimate's whole Farming answer *is*
// those picks - so `Grow a ~|grimy torstol|~` printed `unpriced`, the one
// word meaning "nothing reached this", about the very method the model
// spends. See `coverage.REFUSED`.
//
// Three sentences, because the rows are three different things:
//
// - **the schedule's own pick** - priced, on the calendar axis, and there is
//   deliberately no hourly figure for it;
// - **outranked on its line** - a ranking rather than a gap; the schedule
//   takes the best crop per line and this one lost;
// - **not in the schedule at all** - the decision this module's docstring
//   already records for hops, flowers, belladonna, spirit trees and
//   celastrus.
//
// **What it must not do is invent an hourly rate.** A herb harvest is a
// hundred experience for a few seconds of clicking, so a per-crop rate reads
// enormous and would win every band - the exact error `estimate.
// _farming_bands` exists to avoid, and the reason this module reports days.
//
// **Two ways in, and the second is upstream's rather than the wiki's.**
// `crop_for` matches the calculator's table; where that has no row,
// `patch_key` reads the patch off the challenge's own `Objects` - which is
// how `flax`, `hemp` and `cotton` classify with the hops they are planted
// beside despite the calculator carrying none of the three. A challenge that
// states neither keeps `unpriced`, which is honest and is what the two
// Chambers of Xeric herbs and the Sorceress's Garden get: they name no patch
// because they are not farmed.
//
// `level` is where the schedule is read, and only the *winner named in a
// sentence* depends on it: at 99 the herb line takes torstol, lower down it
// takes something else, and either way there is no hourly rate for any of
// them.
OMap<Sym> refused(const Nested& valid, const std::vector<Crop>& crops, const ChunkInfo& info, const OMap<double>& rates) {
  const Sym skill = intern("Farming");
  OMap<Sym> found;
  const Dict& reachable = sub(valid, skill);
  if (reachable.empty()) return found;
  OMap<Sym> winners;
  for (const Run& run : plan_for(crops, 99, rates).runs) winners[run.key] = run.crop;
  const ByName by_name = by_name_of(crops);
  for (const auto& [task, _] : reachable) {
    const Crop* crop = crop_for(str(task), by_name);
    Sym key = kNoSym;
    if (crop != nullptr) {
      key = schedule_key(*crop);
    } else {
      const Challenge* challenge = info.challenge(skill, task);
      key = challenge == nullptr ? kNoSym : patch_key(*challenge);
      if (key == kNoSym) continue;
    }
    const double* often = key == kNoSym ? nullptr : rates.find(key);
    const Sym* winner = key == kNoSym ? nullptr : winners.find(key);
    if (often == nullptr || *often <= 0)
      found[task] = intern("deliberately not in the growing schedule - see costing/farming.py");
    else if (crop != nullptr && !str(crop->name).empty() && winner != nullptr && *winner == crop->name)
      found[task] = intern("the growing schedule's " + str(key) + " crop - Farming is priced in days");
    else
      found[task] = intern("outranked on the " + str(key) + " line, where the schedule takes " +
                           (winner == nullptr || str(*winner).empty() ? "another crop" : str(*winner)));
  }
  return found;
}

}  // namespace chunksim::costing::farming
