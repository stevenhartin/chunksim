// Prayer, which is one action repeated - so the whole model is the bone supply.
//
// **The rate is not the question; the collection is.** Burying takes two ticks and
// offering at an altar takes one, so an hour of pure clicking is 3,000 or 6,000
// bones whatever else is true. Nobody has 6,000 bones. What decides how fast
// Prayer goes is how long it takes to *get* one, and that is a question this
// project already answers for every other material: the item walk in
// `costing/estimate.py` prices the cheapest route to an item off the map's own
// drop tables. So Prayer is priced the way a recipe is - an action cost plus what
// its input costs - and `costing/prayer.py` is almost entirely the arithmetic
// joining the two.
//
//     xp_per_hour = experience_per_bone * 3600 / (offering_seconds + collect_seconds)
//
// **Prayer has no burying challenge**, which is why this is a module and not a
// rate in `heuristics.py`. The export's six `Primary: true` Prayer methods offer
// fish at a shrine and shards at a libation bowl; the thing every player does from
// level 1 is not modelled at all. So the rate reaches `training_options` through
// `Heuristics.computed`, the same door `costing/combat_xp.py` uses for the five
// combat skills, and for the same reason: the export has no task to join a rate
// to because the game needs no task, it needs a bone.
//
// **Three altars, and which one a map has changes the answer sevenfold.**
//
// | offering | multiplier | seconds per bone collected |
// |---|---|---|
// | burying | 1x | 1.2 (two ticks) |
// | a house altar, both burners lit | 2.0x - 3.5x | 0.6 (one tick) |
// | the Wilderness Chaos Altar | **7x** | 1.2 |
//
// The chaos altar is 3.5x per offering *and* has a 50% chance not to consume the
// bone, so a bone collected is offered twice on average - which is why it is
// modelled as two offerings rather than as a seven-times multiplier. That costs it
// two ticks per bone, and still leaves it the best offering in the game by a
// factor of two over a gilded altar.
//
// **Which chaos altar, though, is the trap.** The export puts `Chaos altar
// (Prayer)` in five chunks and only *one* of them trains Prayer: the Chaos Temple
// church in level 38 Wilderness. The others - Varrock, the Yanille Agility
// dungeon, the Underground Pass - are prayer-point recharges that do nothing for a
// bone. Keying on the object name would hand a sevenfold rate to any map holding
// the Varrock one, so the training altar is pinned to its region and identified in
// `CHAOS_ALTAR_CHUNK` by the contents the wiki's own description of that temple
// names: the wine of Zamorak spawn, the Elder Chaos druid and the Wilderness diary
// entry. One documented constant, in the same spirit as `combat_xp.INSTANCED_AREAS`.
//
// **A house altar is gated twice and both gates are real.** Reaching the
// Construction challenge says the map contains a house; having the Construction
// *level* says you can build it, and `infer_levels` reads that floor out of the
// completed challenges. The incense burners are their own challenges at 61-69, so
// an altar reachable without them takes its `base` multiplier rather than `lit` -
// which on a gilded altar is the difference between 2.5x and 3.5x.
//
// Pure: a function of `(ChunkInfo, Derived, bones, altars, levels)` and a callable
// pricing an item. No disk, no network, no module-level mutable state.
#include "costing/activities.hpp"
#include "costing/supplies.hpp"

namespace chunksim::costing::prayer {
namespace {

struct Offering {
  std::string name;
  double multiplier = 1, seconds = 1;
  int level = 0;
};

// One game tick, the unit both offerings are measured in.
constexpr double kTickSeconds = 0.6;
// Burying is a two-tick action; offering at any altar is one.
constexpr int kBuryTicks = 2;
constexpr int kAltarTicks = 1;
// The Chaos Temple church in level 38 Wilderness - the only one of the export's
// five `Chaos altar (Prayer)` objects that takes bones. Identified by its
// contents rather than by its name: region 11835 holds the wine of Zamorak
// spawn, the Elder Chaos druid and the Wilderness diary entry that the wiki's
// description of that temple names, where region 12856 ("Chaos Temple", the
// hut south-east of Varrock) holds Simon's cape shop instead.
constexpr const char* kChaosAltarChunk = "11835";
// The object the export names in that chunk. Both must hold: the right chunk,
// and the altar still being in it.
constexpr const char* kChaosAltarObject = "Chaos altar (Prayer)";
// The chaos altar's own multiplier, and its chance not to consume the bone.
// Stated by the wiki outright ("granting 3.5x Prayer experience per bone …
// every bone offered has a 50% chance to not be consumed").
constexpr double kChaosMultiplier = 3.5;
constexpr double kChaosSaveChance = 0.5;

// `Build a ~|gilded altar|~` -> `gilded altar`.
//
// A structural join, not a fuzzy one: the challenge's name carries the
// furniture and the wiki's page title *is* the furniture, so there is
// nothing to be approximate about.
std::string altar_name(std::string_view task) {
  const std::string stripped = strip_task_markup(task);
  const std::string_view plain = py::strip(stripped);
  for (const std::string_view prefix : {"Build an ", "Build a "})
    if (plain.starts_with(prefix)) return py::lower(py::strip(plain.substr(prefix.size())));
  return {};
}

// Every way this map can offer a bone, best first.
//
// Always at least one: burying needs nothing but the bone, so the list can
// never be empty and Prayer can never be unpriceable for want of an altar.
std::vector<Offering> offerings(const ChunkInfo& info, const Derived& derived, const std::vector<Altar>& altars,
                                const SkillLevels& levels) {
  std::vector<Offering> found{{"buried", 1.0, kBuryTicks * kTickSeconds, 0}};
  const Value* chaos = get(derived.expanded, kChaosAltarChunk);
  if (chaos != nullptr && chaos->truthy() && derived.index.objects.contains(intern(kChaosAltarObject))) {
    const double offers = 1.0 / (1.0 - kChaosSaveChance);
    found.push_back({"Chaos Altar", kChaosMultiplier * offers, kAltarTicks * kTickSeconds * offers, 0});
  }
  std::unordered_map<std::string, const Altar*> by_name;
  for (const Altar& altar : altars) by_name[str(altar.name)] = &altar;
  const Sym construction = intern("Construction");
  const int held = level_in(levels, "Construction");
  const Dict& built = sub(derived.challenges.valid, construction);
  const bool burners = std::ranges::any_of(
      built, [](const auto& entry) { return altar_name(str(entry.first)).find("incense burner") != std::string::npos; });
  for (const auto& [task, _] : built) {
    const auto altar = by_name.find(altar_name(str(task)));
    if (altar == by_name.end()) continue;
    const Challenge* challenge = info.challenge(construction, task);
    const int needed = challenge != nullptr && challenge->level.is_num() ? static_cast<int>(challenge->level.num()) : 1;
    if (held < needed) continue;
    found.push_back({str(altar->second->name), burners ? altar->second->lit : altar->second->base,
                     kAltarTicks * kTickSeconds, needed});
  }
  std::ranges::stable_sort(found, [](const Offering& a, const Offering& b) {
    const double left = -a.multiplier / a.seconds, right = -b.multiplier / b.seconds;
    return left != right ? left < right : a.name < b.name;
  });
  return found;
}

struct Trained {
  Sym bone = kNoSym;
  std::string offering;
  int level = 1;
  double experience = 0, xp_per_hour = 0;
};
std::vector<Trained> prayer_methods(const ChunkInfo& info, const Derived& derived, const std::vector<Bone>& bones,
                                    const std::vector<Altar>& altars, const SkillLevels& levels, const Collect& collect) {
  const Offering best = offerings(info, derived, altars, levels).front();
  std::vector<Trained> found;
  for (const Bone& bone : bones) {
    const auto collecting = collect(bone.name, 1.0);
    if (!collecting) continue;
    const double seconds = best.seconds + *collecting;
    const double experience = bone.experience * best.multiplier;
    found.push_back({bone.name, best.name, bone.level, experience, seconds > 0 ? experience * 3600.0 / seconds : 0.0});
  }
  std::ranges::stable_sort(found, [](const Trained& a, const Trained& b) {
    if (a.xp_per_hour != b.xp_per_hour) return a.xp_per_hour > b.xp_per_hour;
    return str(a.bone) < str(b.bone);
  });
  return found;
}

}  // namespace

std::vector<ComputedMethod> methods(const ChunkInfo& info, const Derived& derived, const std::vector<Bone>& bones,
                                    const std::vector<Altar>& altars, const SkillLevels& levels, const Collect& collect) {
  std::vector<ComputedMethod> out;
  for (const Trained& found : prayer_methods(info, derived, bones, altars, levels, collect)) {
    ComputedMethod made;
    made.method = intern(str(found.bone) + " (" + found.offering + ")");
    made.xp_per_hour = found.xp_per_hour;
    made.level = found.level;
    out.push_back(std::move(made));
  }
  return out;
}

}  // namespace chunksim::costing::prayer
