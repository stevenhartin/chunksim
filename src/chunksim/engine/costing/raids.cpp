// All three raids at once, and the thing that actually decides the answer.
//
// `costing/theatre.py`, `costing/xeric.py` and `costing/tombs.py` each answer
// about their own chest. This asks the question a chunk map actually has: **how
// long is the whole raid collection log**, given that all three must be closed.
//
// ### The three are added, not compared
//
// Every other optimisation in this project picks a best. This one does not, and
// the reason is the shape of the goal rather than a modelling choice: the export
// carries the Chambers', the Theatre's and the Tombs' rewards as separate
// collection log entries, so a player needs all three logs and the total is their
// **sum**. `best_for` still exists for one item, where picking is the question.
//
// ### Two thousand, three times
//
// Each raid's tier-five cape wants 2,000 completions - `Xeric's champion`,
// `Sinhaza shroud tier 5`, `Icthlarin's shroud (tier 5)` - and the export carries
// every tier of all three as collection log entries. Measured, that constraint
// binds in all three raids and the drop tables barely matter: the answer is very
// nearly "six thousand raids", and which of them are fast is what is left to
// optimise.
//
// That has a consequence worth stating because it inverts the usual advice.
// **Where the cape binds, the best drop rate is the wrong thing to optimise**:
// the Theatre's hard mode is better per raid and loses, because both modes need
// the same 2,000 raids and hard's rooms are longer. A named unique still prefers
// the better table, which is what `Objective` is for.
//
// Pure: three callables in, one comparison out.
#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::raids {
namespace {

constexpr double kOlmletGivenUnique = 1.0 / 53;
constexpr double kLilZikChance = 1.0 / 650;
// Completions each cosmetic asks for. A raid's own log slot, and arithmetic:
// the Nth raid always hands it over.
const Lut<Lut<int>> kCapeTiers{
    {kChambers,
     {{"Xeric's guard", 100}, {"Xeric's warrior", 500}, {"Xeric's sentinel", 1000}, {"Xeric's general", 1500},
      {"Xeric's champion", 2000}}},
    {kTheatre,
     {{"Sinhaza shroud tier 1", 100}, {"Sinhaza shroud tier 2", 500}, {"Sinhaza shroud tier 3", 1000},
      {"Sinhaza shroud tier 4", 1500}, {"Sinhaza shroud tier 5", 2000}}},
    {kTombs,
     {{"Icthlarin's shroud (tier 1)", 100}, {"Icthlarin's shroud (tier 2)", 500}, {"Icthlarin's shroud (tier 3)", 1000},
      {"Icthlarin's shroud (tier 4)", 1500}, {"Icthlarin's shroud (tier 5)", 2000}}},
};

constexpr double kToaPetPointsPerPercentBase = 350000.0;
constexpr double kToaPetPointsPerPercentSlope = 700.0;

// `Tumeken's guardian` per raid - the uniques' shape, other constants.
double toa_pet_chance(double points, int raid_level) {
  const double per = kToaPetPointsPerPercentBase - kToaPetPointsPerPercentSlope * tombs::scaled_raid_level(raid_level);
  return per <= 0 || points <= 0 ? 0.0 : std::min(1.0, points / (per * 100.0));
}

void capes(OMap<double>& into, const char* raid, double run) {
  for (const auto& [cape, completions] : *kCapeTiers.find(intern(raid))) into[cape] = run * completions;
}

}  // namespace

// Seconds one raid takes, from each raid's own published rate. **Published
// rather than modelled**, and the reason is ordering: the item walk runs before
// any fight here has been priced, so it has no map-specific duration to divide
// by. A map's own figure arrives through `overrides` once there is one.
//
// Challenge Mode publishes no rate, so the solo time limit its kit and dust are
// gated on stands in: a bound rather than a pace, which makes every Challenge
// Mode answer here conservative.
const OMap<double>& published_seconds() {
  static const Lut<double> held{{kChambers, xeric::kPublishedSeconds},
                                {kChallengeMode, xeric::kCmSoloTimeLimitSeconds},
                                {kTheatre, theatre::kPublishedSeconds},
                                {kTombs, 3600.0 / tombs::kGuideRaidsPerHour}};
  return held;
}

namespace {

// `item_seconds()`'s contributions, kept apart by which raid earns them.
//
// Split out so `activity_for` can name the raid behind an item without
// re-deriving the same chances a second time - `item_seconds` merges these
// three back into the one flat dict the item walk actually reads. The
// three inner dicts are built in exactly the order `item_seconds` used to
// build one flat one, so a key both an earlier and a later step could
// write (`tombs.item_seconds()`'s own items, applied last within `TOMBS`)
// still wins the same way.
//
// **`overrides` is `Heuristics.run_seconds`, keyed exactly as
// `PUBLISHED_RAID_SECONDS`** - `costing/inputs.py`'s `_raid_run_seconds`
// populates it at the same four modes/levels this function already reads
// a published figure for (Chambers Normal, Chambers Challenge, Theatre
// Normal, Tombs at `GUIDE_RAID_LEVEL`), so a real per-map figure lands in
// exactly the slot its matching published fallback would have. Getting a
// caller to hand over "whichever mode is fastest overall" instead - a
// single number per raid - would have been the same "unjoined method
// outranks its own charged twin" shape from a different angle: readable
// as a correction while actually mixing a Challenge Mode pace into a
// Normal Mode drop chance, or vice versa. See `_raid_run_seconds`'s own
// docstring for the real case that found it.
std::vector<std::pair<const char*, OMap<double>>> by_raid(const OMap<double>& overrides = {}) {
  const auto run_of = [&](const char* raid) {
    const double* said = overrides.find(intern(raid));
    return said != nullptr ? *said : *published_seconds().find(intern(raid));
  };
  const auto over = [](OMap<double>& into, double run, const OMap<double>& chances) {
    for (const auto& [item, chance] : chances)
      if (chance > 0) into[item] = run / chance;
  };
  std::vector<std::pair<const char*, OMap<double>>> found(3);

  OMap<double>& chambers = found[0].second;
  found[0].first = kChambers;
  const double cox = run_of(kChambers), challenge = run_of(kChallengeMode);
  const OMap<double> chances = xeric::item_chances(xeric::kNormal);
  over(chambers, cox, chances);
  over(chambers, challenge, xeric::challenge_only());
  std::vector<double> each;
  for (const auto& [_, chance] : chances) each.push_back(chance);
  if (const double unique = py::sum(each); unique > 0) chambers[intern("Olmlet")] = cox / (unique * kOlmletGivenUnique);
  capes(chambers, kChambers, challenge);

  OMap<double>& theatre_items = found[1].second;
  found[1].first = kTheatre;
  const double tob = run_of(kTheatre);
  over(theatre_items, tob, theatre::item_chances(theatre::kNormal));
  theatre_items[intern("Lil' Zik")] = tob / kLilZikChance;
  capes(theatre_items, kTheatre, tob);

  OMap<double>& tombs_items = found[2].second;
  found[2].first = kTombs;
  const double toa = run_of(kTombs), points = tombs::guide_implied_points();
  const double unique = tombs::unique_chance(points, tombs::kGuideRaidLevel);
  for (const auto& [item, weight] : tombs::weights_at(tombs::kGuideRaidLevel))
    if (unique * weight > 0) tombs_items[item] = toa / (unique * weight);
  if (const double pet = toa_pet_chance(points, tombs::kGuideRaidLevel); pet > 0)
    tombs_items[intern("Tumeken's guardian")] = toa / pet;
  capes(tombs_items, kTombs, toa);
  for (const auto& [item, seconds] : tombs::item_seconds()) tombs_items[item] = seconds;
  return found;
}

}  // namespace

// `{item: seconds}` for every raid reward, to merge into the item walk.
//
// The export models each raid as a monster carrying a drop table, so without
// this the walk priced a raid at 150 completions an hour. Three shapes go in:
// **uniques**, one raid over the chance it gives that item; **capes**, the
// completions the tier wants times one raid, there being no rate at all; and
// the common items `costing/tombs.cpp` answers for from its guide.
OMap<double> item_seconds(const OMap<double>& overrides) {
  OMap<double> found;
  for (const auto& [_, items] : by_raid(overrides))
    for (const auto& [item, seconds] : items) found[item] = seconds;
  return found;
}

// Which raid earns `item`, or `None`, so a reward names the raid behind it.
// **Whatever its capitals**: the walk asks in the export's spelling (`Scythe of
// vitur`) and the tables here are in the wiki's.
Sym activity_for(Sym item) {
  static const OMap<Sym> held = [] {
    OMap<Sym> found;
    for (const auto& [raid, items] : by_raid())
      for (const auto& [name, _] : items)
        if (const Sym lowered = intern(py::lower(str(name))); !found.contains(lowered)) found[lowered] = intern(raid);
    return found;
  }();
  const Sym* raid = held.find(intern(py::lower(str(item))));
  return raid != nullptr ? *raid : kNoSym;
}

// **Summed, because all three logs must close.** See the module docstring.
double Comparison::hours() const {
  std::vector<double> all;
  for (const RaidAnswer& answer : answers) all.push_back(answer.hours());
  return py::sum(all);
}

// Each raid at its own best setting for `objective`; one that cannot be priced
// or never finishes is left out.
//
// The three callables differ because the raids do: the Theatre's modes are
// separate monsters, the Chambers' mode is a scaling flag, and the Tombs'
// setting is a dial.
Comparison compare(const KillSecondsFor& chambers, const KillSeconds& theatre_seconds, const tombs::StatsAt& tombs_stats,
                   const Objective& objective) {
  Comparison out;
  const auto lay = [&](const char* raid, const std::optional<encounter::Answer>& got) {
    if (got) out.answers.push_back({raid, got->setting, got->run.seconds(), got->runs, got->bound_by});
  };
  lay(kChambers, xeric::best(chambers, objective));
  lay(kTheatre, theatre::best(theatre_seconds, objective));
  lay(kTombs, tombs::best(tombs_stats, objective));
  return out;
}

// The leg that decides how long the three together take.
std::optional<RaidAnswer> slowest(const Comparison& comparison) {
  const auto at = std::ranges::max_element(comparison.answers, {}, &RaidAnswer::hours);
  return at != comparison.answers.end() ? std::optional(*at) : std::nullopt;
}

// The single fastest raid. **Only meaningful for a named unique**: a green log
// needs all three, so their minimum would answer a question nobody asked.
std::optional<RaidAnswer> best_for(const Comparison& comparison) {
  const auto at = std::ranges::min_element(comparison.answers, {}, &RaidAnswer::hours);
  return at != comparison.answers.end() ? std::optional(*at) : std::nullopt;
}

}  // namespace chunksim::costing::raids
