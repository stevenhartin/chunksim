// Monsters you cannot walk up to, and the one place that says what killing
// one costs.
//
// **Three layers had independently decided what a boss kill is worth, and two of
// them were wrong.** `costing/combat_xp.py` knew a raid room is not a training
// spot; `costing/estimate.py`'s item walk knew a raid drop is priced by the
// raid; and `costing/estimate.py`'s *kill-goal* path knew neither, so four
// Grandmaster Combat Achievements naming `TzKal-Zuk` shared **0.05 hours**
// between them at the fallback twenty kills an hour. Each layer asking its own
// question the same way is how that happened, and this module is the single
// answer all of them now ask for.
//
// ### The rule
//
// **A monster reachable only inside a run costs a run.** Not a kill, not a
// kill-rate: entering is the price, and everything the run yields - experience,
// drops, the boss's death - is bought with the same completion. Whoever wants a
// number about such a monster asks here first, and gets `None` only when this
// module genuinely cannot answer, never as a licence to fall back on a
// kills-per-hour that does not describe the activity.
//
// ### Places are resolved from the export, never listed by name
//
// This started as a frozenset of seven area names in `costing/combat_xp.py`, and
// that shape had a hole in it big enough to matter: **the export files the same
// place under both a name and a numbered chunk**, and only the name was in the
// set. Fourteen numbered chunks carry an instanced area's `Name` -
// `9551` is the Fight Caves, `9043` the Inferno, `13197` the Tombs of Amascut,
// five separate squares are the Theatre - and a map holding one of *those*
// had its monsters read as ordinary: farmable for experience, drops priced at a
// kills-per-hour, a boss kill worth three minutes.
//
// So `place_ids` resolves the names against `chunkinfo.chunks` every call and
// returns both vocabularies. That is deliberately not a checked-in alias table:
// an alias table is a second thing to keep in step with an export that grows,
// and this project has retired more than one of those. A new square for an
// existing raid is picked up with nothing edited.
//
// ### What is *not* claimed
//
// **Only a run's final boss is priced.** Killing one is completing the run, so
// the two are the same sentence and the arithmetic is exact. The rank-and-file
// are just as unreachable, but the cheapest way to reach one is to fight up to
// wherever it first appears - a partial run - and neither `costing/tzhaar.py`
// nor the raid modules carry the wave or room *ordering* that would need. They
// return `None`, and the day a map's goal actually needs one is the day the
// ordering has to come back rather than the day a plausible number gets
// invented.
//
// **The Theatre's bosses are absent from the export's chunk lists entirely** -
// `Theatre of Blood` and its five numbered squares carry no `Monster` branch at
// all - so no map can be asked to kill Verzik through this path. `FINAL_BOSS`
// names her anyway, because the export growing one is a change to upstream's
// data and not to this argument.
//
// Pure: the export is handed in, and the run durations come from the modules
// that own them.
#include "costing/activities.hpp"
#include "costing/instanced.hpp"

namespace chunksim::costing::instanced {
namespace {

// Whose death a completion is, and of what. Killing one costs a whole run.
const Lut<const char*> kFinalBoss{
    {"TzKal-Zuk", tzhaar::kInferno},
    {"TzTok-Jad", tzhaar::kFightCaves},
    {"Great Olm", raids::kChambers},
    {"Verzik Vitur", raids::kTheatre},
    {"Tumeken's Warden", raids::kTombs},
    {"Elidinis' Warden", raids::kTombs},
    {"Sol Heredit", colosseum::kFortisColosseum},
    {gauntlet::kHunllef, gauntlet::kLobby},
    {gauntlet::kCorruptedHunllef, gauntlet::kLobby},
};

// The places whose monsters are fought as part of a run rather than found
// standing about. **Names**; `place_ids` adds the export's numbered squares.
//
// `Gauntlet Lobby` and `Tombs of Amascut Lobby` are here for the reason the
// arenas are: a lobby's monsters belong to the run you are about to start.
// **`Fortis Colosseum Underground` is that same shape for the Colosseum** -
// the eleven-wave roster and Sol Heredit have no chunk of their own at all,
// matching the Theatre's own absence (see the module docstring), so the
// lobby is the only chunk there is to name; `FINAL_BOSS` and
// `DEFAULT_RUN_SECONDS` still key the run itself as `"Fortis Colosseum"`,
// matching `costing/colosseum.FORTIS_COLOSSEUM` and every other activity
// name here.
const std::vector<const char*> kRunOnlyPlaces = {
  "Chambers of Xeric",
  "Theatre of Blood",
  "Tombs of Amascut",
  "Tombs of Amascut Lobby",
  "Inferno",
  "Fight Caves",
  "Gauntlet Lobby",
  "Fortis Colosseum",
  "Fortis Colosseum Underground",
};

// Seconds a completion takes where nothing has said otherwise.
const OMap<double>& default_run_seconds() {
  static const OMap<double> held = [] {
    const auto raid = [](const char* name) { return *raids::published_seconds().find(intern(name)); };
    return Lut<double>{{raids::kChambers, raid(raids::kChambers)},
                       {raids::kTheatre, raid(raids::kTheatre)},
                       {raids::kTombs, raid(raids::kTombs)},
                       {"Tombs of Amascut Lobby", raid(raids::kTombs)},
                       {tzhaar::kInferno, tzhaar::run_seconds(tzhaar::kInferno)},
                       {tzhaar::kFightCaves, tzhaar::run_seconds(tzhaar::kFightCaves)},
                       {colosseum::kFortisColosseum, colosseum::kPublishedSeconds},
                       {"Fortis Colosseum Underground", colosseum::kPublishedSeconds},
                       {gauntlet::kLobby, gauntlet::total_seconds(gauntlet::kRegular)}};
  }();
  return held;
}

bool in_tzhaar(std::string_view place) { return place == tzhaar::kInferno || place == tzhaar::kFightCaves; }

std::string_view bare(Sym monster) {
  const std::string_view name = str(monster);
  return name.substr(0, name.find('#'));
}

}  // namespace

bool is_run_only(Sym place) {
  return std::ranges::contains(kRunOnlyPlaces, std::string_view(str(place)));
}

// Every chunk id that *is* one of `RUN_ONLY_PLACES` - the names, plus
// every numbered square whose `Name` is one of them.
//
// **Resolved from the export rather than listed**, which is the whole point
// - see the module docstring on the fourteen squares the name-only set
// missed.
std::unordered_set<Sym> place_ids(const ChunkInfo& info) {
  std::unordered_set<Sym> found;
  for (const char* place : kRunOnlyPlaces) found.insert(intern(place));  // a monster may name one the export has no square for
  for (const auto& [chunk, body] : info.chunks()) {
    if (body.as_dict() == nullptr) continue;
    const Value* name = get(*body.as_dict(), "Name");
    if (name != nullptr && name->is_str() && is_run_only(name->s)) found.insert(chunk);
  }
  return found;
}

// Whether every chunk `where` names is part of a run.
//
// **"Every" rather than "any", deliberately.** A lizardman shaman is in the
// Chambers of Xeric *and* in the Lizardman Temple, and the temple is a place
// you can stand - so it is farmable and the Chambers' copy is beside the
// point. `places` is `place_ids`' answer, hoisted by the caller because it
// walks the whole export.
bool run_only(const std::vector<Sym>& where, const std::unordered_set<Sym>& places) {
  return !where.empty() && std::ranges::all_of(where, [&](Sym chunk) { return places.contains(chunk); });
}

// The knob path that edits `place`'s run duration.
std::string knob_for(Sym place) { return std::string(kKnobBranch) + "/" + str(place); }

// How long one completion of `place` takes, correction applied.
//
// `overrides` is `Heuristics.run_seconds` - the `runs` branch. **The wave
// minigames defer to `costing/tzhaar.py`** rather than being answered here,
// so the entry-fee arithmetic has one owner.
std::optional<double> run_seconds(Sym place, const OMap<double>& overrides) {
  if (in_tzhaar(str(place))) return tzhaar::run_seconds(str(place), overrides);
  if (const double* got = overrides.find(place); got != nullptr && *got > 0) return *got;
  const double* usual = default_run_seconds().find(place);
  return usual == nullptr ? std::nullopt : std::optional(*usual);
}

OMap<double> all_run_seconds(const OMap<double>& overrides) {
  OMap<double> found;
  for (const char* place : kRunOnlyPlaces) found[intern(place)] = run_seconds(intern(place), overrides).value_or(0.0);
  return found;
}

// Which run `monster` ends, or `None`. Ignores a `#version` suffix.
Sym place_of_boss(Sym monster) {
  const char* const* place = kFinalBoss.find(intern(bare(monster)));
  return place == nullptr ? kNoSym : intern(*place);
}

// **The one answer to "what does killing this once cost".**
//
// Every layer that wants a boss's kill time asks this, so the item walk, the
// kill-goal path and anything added later cannot disagree about it - which
// they did, by a factor of thirty, until this existed.
//
// A run's final boss costs one completion of that run. The Inferno's carries
// a Fight Caves run as well, that being its published entry fee, and
// `costing/tzhaar.py` owns that arithmetic rather than this module
// duplicating it.
//
// `None` means "not a final boss", and callers should read it as *no opinion*
// rather than as free: the rank-and-file of a run are unreachable too, and
// what stops them being priced here is the missing room ordering, not a
// belief that they are cheap.
std::optional<double> kill_seconds(Sym monster, const OMap<double>& overrides) {
  const Sym place = place_of_boss(monster);
  if (place == kNoSym) return std::nullopt;
  if (in_tzhaar(str(place))) return tzhaar::kill_seconds(bare(monster), overrides);
  if (str(place) == gauntlet::kLobby) return gauntlet::kill_seconds(bare(monster), overrides);
  return run_seconds(place, overrides);
}

// Final bosses whose place has no run duration behind it. A place with none is
// only a hazard if something is supposed to *cost* one: `kill_seconds` would
// return `None`, the caller would fall back on a kill rate, and the boss would
// silently read as three minutes again.
std::vector<Sym> unpriced_bosses() {
  std::vector<Sym> found;
  for (const auto& [boss, place] : kFinalBoss)
    if (!default_run_seconds().contains(intern(place))) found.push_back(boss);
  return found;
}

OMap<RaidItem> run_priced_items(const OMap<double>& overrides) {
  OMap<RaidItem> found;
  const auto lay = [&](const OMap<double>& items, Sym (*activity_for)(Sym) = nullptr) {
    for (const auto& [item, seconds] : items) {
      RaidItem& made = found[intern(py::lower(str(item)))];
      made.seconds = seconds;
      if (activity_for == nullptr || made.activity != kNoSym) continue;
      made.activity = activity_for(item);
      if (is_run_only(made.activity)) made.knob = intern(knob_for(made.activity));
    }
  };
  lay(raids::item_seconds(overrides), raids::activity_for);
  lay(tzhaar::item_seconds(overrides), tzhaar::activity_for);
  lay(barrows::item_seconds(), barrows::activity_for);
  lay(colosseum::item_seconds(overrides), colosseum::activity_for);
  lay(moons::item_seconds(), moons::activity_for);
  lay(gauntlet::item_seconds(), gauntlet::activity_for);
  lay(wintertodt::item_seconds());
  lay(tempoross::item_seconds());
  return found;
}

}  // namespace chunksim::costing::instanced
