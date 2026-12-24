// Bryophyta's and Obor's lair chests: what a key really costs.
//
// Both chests are `skillItems.Nonskill` activities - `Chest (Bryophyta's
// lair)`/`Chest (Obor's lair)` - that the item walk reaches directly whenever
// something inside wants pricing (`Bryophyta's essence`, a rune, a bar): the
// chest is read as an ordinary monster-shaped source and its "kills per hour"
// is asked of `Heuristics.kills_per_hour`. Neither chest is ever scraped or
// combat-simulated - it has no stat block, nothing fights it - so that call
// falls to `DEFAULT_KPH["regular"]`, 150 an hour, and everything inside prices
// as though the chest opens on demand.
//
// It does not. Each opening consumes one key - `Mossy key` for Bryophyta's
// lair, `Giant key` for Obor's - and a key is a rare drop off the boss itself
// **or** off the ordinary giants sharing its name, whichever is faster on this
// map. `CANDIDATE_CHANCE` is read straight off `cache/reference/chunkinfo.json`'s
// own `drops` tables (checked 2026-08-24) rather than estimated: Bryophyta
// drops a Mossy key at 1/16, a Moss giant at 1/150 (1/120 in the Iorwerth
// Dungeon variant); Obor drops a Giant key at 1/16, and so do a Hill Giant's
// four regional variants at 1/128, alongside two non-giant monsters that
// happen to share the table (Black Knight Titan, the Ardougne Zoo Cyclops).
//
// `OPEN_SECONDS` mirrors `costing.estimate.DEFAULT_ACTION_SECONDS` (four game
// ticks) rather than importing it - the same four-tick stand-in the item
// walk's own `make:` route would spend turning a key into an open chest, once
// `estimate._route_hours`'s certainty gate stops refusing that route for a
// `*`-marked (consumed) `Items` entry. The two fixes agree on this number
// deliberately: one prices the chest as a *destination* (something already
// pricing inside it), the other as a *goal* (something asking for the chest
// by name), and they would read as two different chests if they disagreed.
//
// This module owns none of the wiring - it is pure arithmetic over a rate
// lookup the caller supplies. `dps_bridge._apply_gated_bosses` is the one
// caller: it has the map's resolved `Heuristics.kills_per_hour` for every
// candidate monster already in hand, and injects the result as a synthetic
// `Rate` for each chest name before the item walk ever asks for one.
#include "costing/activities.hpp"
#include "costing/fightscripts.hpp"

namespace chunksim::costing::keyed_chests {
namespace {

constexpr const char* kBryophytasLair = "Chest (Bryophyta's lair)";
constexpr const char* kOborsLair = "Chest (Obor's lair)";
// Chest name -> {candidate monster: chance of the key per kill}.
const Lut<Lut<double>> kCandidateChance = {
  {kBryophytasLair, {
      {"Bryophyta", 1.0 / 16.0},
      {"Moss giant", 1.0 / 150.0},
      {"Moss giant (Iorwerth Dungeon)", 1.0 / 120.0},
  }},
  {kOborsLair, {
      {"Obor", 1.0 / 16.0},
      {"Hill Giant", 1.0 / 128.0},
      {"Hill Giant#Kourend", 1.0 / 128.0},
      {"Hill Giant#Plateau", 1.0 / 128.0},
      {"Hill Giant#Varlamore", 1.0 / 128.0},
      {"Black Knight Titan", 1.0 / 128.0},
      {"Cyclops (Ardougne Zoo)", 1.0 / 128.0},
  }},
};
// Four ticks - see the module docstring for why this mirrors, rather than
// imports, `costing.estimate.DEFAULT_ACTION_SECONDS`.
constexpr double kOpenSeconds = 4 * 0.6;

// The fastest way to one key, over every monster that drops it.
std::optional<double> key_seconds(Sym chest, const KillSeconds& kill_seconds) {
  std::optional<double> best;
  const Lut<double>* candidates = kCandidateChance.find(chest);
  if (candidates == nullptr) return best;
  for (const auto& [name, chance] : *candidates) {
    if (chance <= 0) continue;
    const auto found = kill_seconds(name);
    if (!found || *found <= 0) continue;
    const double per_key = *found / chance;
    if (!best || per_key < *best) best = per_key;
  }
  return best;
}

}  // namespace

std::vector<Sym> chests() {
  std::vector<Sym> found;
  for (const auto& [chest, _] : kCandidateChance) found.push_back(chest);
  return found;
}

// One key, plus opening the chest with it - `None` if no candidate
// monster can be priced at all, which the caller must leave unpriced
// rather than guess at.
std::optional<double> effective_seconds(Sym chest, const KillSeconds& kill_seconds) {
  auto found = key_seconds(chest, kill_seconds);
  if (found) *found += kOpenSeconds;
  return found;
}

}  // namespace chunksim::costing::keyed_chests
