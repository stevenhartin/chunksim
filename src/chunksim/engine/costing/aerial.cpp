// Aerial fishing, which pays two skills and never misses.
//
// **No success roll at all**, which is what makes this arithmetic rather than a
// model: "Unlike Falconry, a catch is guaranteed each time the bird is sent."
// What a level buys is not a better chance but a better *fish*, and the game
// picks which one by a formula Mod Ash stated outright:
//
//     X = (Fishing level x 2 + Hunter level) / 3
//     roll = a random integer in [0, X)
//     82+ -> greater siren, 67+ -> mottled eel, 52+ -> common tench, else bluegill
//
// each subject to the catch's own two level requirements. So the method is one
// activity whose payout is a *mix*, the same shape as Puro-Puro rather than as a
// node - and like Puro-Puro it lives beside the gathering walk rather than in it.
//
// **It pays Fishing and Hunter at once**, which nothing else here does, and the
// per-catch figures for both come off the `Aerial fishing` creature table because
// neither skill's calculator carries a row for these at all. That absence is why
// the four catches were refused before this module: not for want of a chance -
// there is none to want - but for want of an experience figure.
//
// **Every input is published and the result checks at both ends.** The catch rate
// is the wiki's own (`1,600 fish per hour`, stated in its rate chart's caption),
// and the Hunter training guide independently says aerial fishing runs "between
// 25,000-80,000 Hunter experience per hour". This computes 26,400 at the bottom
// and 82,311 at the top. Two figures from two pages agreeing to within 3% is the
// strongest check any activity in `costing/` has.
//
// **Levels are assumed to move together**, which is the wiki's own assumption for
// the same arithmetic: its chart "assumes at each X the requirements for the
// applicable fish are met, meaning Fishing and Hunter levels are close together".
// A map whose two levels are far apart is priced as though the trailing one had
// caught up, which is optimistic - and stated here rather than buried, because it
// is the one place this module guesses at anything.
//
// Pure: the table and the level come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::aerial {
namespace {

// The object every aerial challenge names, under both skills.
constexpr const char* kAerialNode = "Fishing spot (aerial fishing)";
// The skills a catch pays, and the export challenges that name it in each.
const std::vector<const char*> kAerialSkills = {"Fishing", "Hunter"};
// `roll` thresholds, best fish first. Mod Ash, 13 June 2019.
const std::vector<std::pair<int, const char*>> kThresholds = {
  {82, "Greater siren"},
  {67, "Mottled eel"},
  {52, "Common tench"},
};
// The fish every roll falls through to.
constexpr const char* kDefaultFish = "Bluegill";
// Catches an hour. **The wiki's own figure**, from the caption of its aerial
// fishing rate chart, and the number that makes this reproduce the training
// guide's stated range at both ends.
constexpr double kCatchesPerHour = 1600.0;

// `X` in Mod Ash's formula: the exclusive top of the roll.
int roll_ceiling(int fishing, int hunter) { return (fishing * 2 + hunter) / 3; }

// What share of catches is each fish, at these two levels.
//
// Walked roll by roll rather than solved, because the thresholds interact
// with each fish's own requirements: a player who can roll 82 but cannot yet
// *catch* a siren falls through to the next one it qualifies for, and that is
// the "very small chance for newly unlocked fish" the page describes.
std::map<Sym, double> catch_mix(const std::vector<gathering::AerialFish>& fish, int fishing, int hunter) {
  const int ceiling = roll_ceiling(fishing, hunter);
  std::unordered_set<Sym> allowed;
  for (const auto& row : fish)
    if (fishing >= row.fishing && hunter >= row.hunter) allowed.insert(row.name);
  if (ceiling < 1 || !allowed.contains(intern(kDefaultFish))) return {};
  std::map<Sym, int> counts;
  for (int roll = 0; roll < ceiling; ++roll) {
    Sym chosen = intern(kDefaultFish);
    for (const auto& [threshold, name] : kThresholds)
      if (roll >= threshold && allowed.contains(intern(name))) {
        chosen = intern(name);
        break;
      }
    ++counts[chosen];
  }
  std::map<Sym, double> out;
  for (const auto& [name, count] : counts) out[name] = static_cast<double>(count) / ceiling;
  return out;
}

// The blended experience one catch pays in `skill`.
double experience_per_catch(const std::vector<gathering::AerialFish>& fish, const std::map<Sym, double>& mix,
                            std::string_view skill) {
  std::vector<double> parts;
  for (const auto& row : fish)
    if (const auto found = mix.find(row.name); found != mix.end())
      parts.push_back(found->second * (skill == "Fishing" ? row.fishing_xp : row.hunter_xp));
  return py::sum(parts);
}

}  // namespace

// `{task: rates}` for every aerial challenge a map can reach.
//
// **One rate per skill, applied to all four of that skill's challenges**, for
// the reason barbarian fishing's three share one: they are the same action,
// and which fish a task names does not change what an hour of it pays.
gathering::Priced methods(const Tables& tables, const Nested& valid) {
  const auto& fish = tables.aerial_fish;
  gathering::Priced priced;
  if (fish.empty()) return priced;
  std::unordered_set<Sym> wanted;
  int opens = 0;
  for (const auto& row : fish) {
    const std::string name = py::lower(str(row.name));
    wanted.insert(intern("Catch a ~|" + name + "|~"));
    wanted.insert(intern("Catch an ~|" + name + "|~"));
    if (str(row.name) == kDefaultFish) opens = std::max({opens, row.fishing, row.hunter});
  }
  if (opens == 0) opens = 1;
  for (const char* skill : kAerialSkills) {
    std::vector<Sym> tasks;
    for (const auto& [task, _] : sub(valid, intern(skill)))
      if (wanted.contains(task)) tasks.push_back(task);
    if (tasks.empty()) continue;
    std::vector<gathering::NodeRate> rates;
    for (const int level : levels_from(opens)) {
      const auto mix = catch_mix(fish, level, level);
      if (mix.empty()) continue;
      const double paid = experience_per_catch(fish, mix, skill);
      if (paid <= 0) continue;
      rates.push_back({kNoSym, intern(skill), level, paid * kCatchesPerHour, paid, 1.0, 3600.0 / kCatchesPerHour, 1.0,
                       kAerialNode, "Cormorant", 0.0, confirmed()});
    }
    for (const Sym task : tasks)
      for (gathering::NodeRate rate : rates) {
        rate.task = task;
        priced[task].push_back(std::move(rate));
      }
  }
  return priced;
}

}  // namespace chunksim::costing::aerial
