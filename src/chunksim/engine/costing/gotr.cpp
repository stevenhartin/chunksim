// Guardians of the Rift, which is one minigame rather than twelve methods.
//
// **You do not choose the rune.** Only two portals are open at a time, one
// elemental and one catalytic, and which they are is the game's decision - so
// `Craft a ~|nature rune|~ with guardian essence` is not a method a player picks,
// it is a thing that happens while playing Guardians of the Rift. The export
// carries twelve of them and they were being priced **five different ways**:
//
//     lvl  1  air     56,760/hr  mmg: "Crafting air runes (high level)"
//     lvl  2  mind     5,824/hr  recipe: one imbue, one tick
//     lvl 27  cosmic  21,440/hr  mmg: "Crafting cosmic runes"
//     lvl 35  chaos   28,475/hr  mmg: "Crafting chaos runes through the Abyss"
//     lvl 44  nature  25,000/hr  wiki:gotr
//
// Three of those describe a *different activity* - the ordinary altar, or the
// Abyss - joined through the rune's `Output` because the minigame shares it. The
// recipe rate is the tick cost of a single imbue with no minigame around it. And
// `_add_banded`'s first published band is level 40, so everything below it fell
// through to whichever of those had joined.
//
// **So this replaces all of it with one curve, and the curve is the rune mix.**
// At Runecraft level `L` the accessible runes are those whose own level `L`
// allows - imbuing needs the same level as crafting normally - and the two open
// portals mean an essence is as likely to become the elemental rune as the
// catalytic one. `xp_per_essence` is that average, and it is the whole of what
// the player's level buys in *quality*.
//
// **Throughput is calibrated, not modelled, and that is the honest split.** What
// a level also buys is a bigger pouch, and nothing published states essence per
// hour. So the published `Runecraft level -> XP/h` bands are divided by the
// modelled mix to recover it - 3,704 essence an hour at 40 rising to 9,532 at 99,
// which is the colossal pouch at 85 showing up exactly where it should. Same
// shape as `skill_tables.parse_tithe`: ours decides the curve, the published
// figure decides the scale.
//
// **Below the first published band the throughput is held flat**, which is the
// one assumption here and a narrow one: the medium pouch covers 25 to 49, so a
// player at 27 and a player at 40 carry the same essence and differ only in
// which runes they can imbue. That puts level 27 - the minigame's own entry
// requirement - at 24,306/hr against 25,000 at 40.
#include "costing/activities.hpp"

namespace chunksim::costing::gotr {
namespace {

// The minigame's own entry requirement. Nothing below this can play at all,
// whatever rune a challenge names.
constexpr int kGotrLevel = 27;
// The elemental half of the rune list. **A fixed game concept and short
// enough to read**, like `skill_tables.BARRACUDA_RANKS`: everything else the
// minigame offers is catalytic. The split is what makes two portals two
// different questions.
const Names kElementalRunes = {"Air rune", "Water rune", "Earth rune", "Fire rune"};
// What a band calls the activity, so a climb inside the minigame reads as
// the minigame rather than as whichever rune sorted first.
constexpr const char* kActivity = "Guardians of the Rift";
// What this labels its rates, in `Rate.match`.
constexpr const char* kGotrMatch = "modelled";
// `Rate.source` for a rate this model computed.
constexpr const char* kGotrSource = "computed:gotr";

struct Rune {
  int level;
  double experience;
};
// Experience one guardian essence pays on average at `level`.
//
// `runes` is `{rune: (its own Runecraft level, xp per guardian essence)}`.
// Two portals are open, one of each alignment, so the two halves are weighted
// equally and each is a plain mean over the runes that level reaches - the
// game rotates them and the player takes what is up.
//
// `0.0` when either half is empty, which is every level below `GOTR_LEVEL`
// and is the honest answer: you cannot enter.
double rune_mix(const OMap<Rune>& runes, int level) {
  std::vector<double> elemental, catalytic;
  for (const auto& [name, rune] : runes)
    if (rune.level <= level) (kElementalRunes.contains(name) ? elemental : catalytic).push_back(rune.experience);
  if (elemental.empty() || catalytic.empty()) return 0.0;
  return 0.5 * py::sum(elemental) / static_cast<double>(elemental.size()) +
         0.5 * py::sum(catalytic) / static_cast<double>(catalytic.size());
}

// Guardian essence imbued an hour at `level`, from the published bands.
//
// Each band states an experience rate at a level; dividing by the mix at that
// level recovers the essence behind it. Read at the highest band the level
// reaches, and **held flat below the lowest** - see the top of this file on
// why the medium pouch makes that narrow rather than convenient.
double essence_per_hour(const std::vector<std::pair<int, double>>& bands, const OMap<Rune>& runes, int level) {
  std::vector<std::pair<int, double>> recovered;
  for (const auto& [need, published] : bands)
    if (const double mix = rune_mix(runes, need); mix > 0 && published != 0) recovered.emplace_back(need, published / mix);
  if (recovered.empty()) return 0.0;
  std::ranges::sort(recovered);
  double found = recovered.front().second;
  for (const auto& [need, rate] : recovered)
    if (need <= level) found = rate;
  return found;
}

// `{rune: (level, xp per guardian essence)}` for the minigame's challenges.
//
// **Both halves are read rather than stated.** The level is the export's own
// `Level` on the `with guardian essence` challenge, which is the rune's
// requirement and so the level at which it joins the rotation; the experience
// is the `Guardian essence` recipe's. Only the elemental/catalytic split is
// stated, because nothing in either source carries it.
OMap<Rune> gotr_runes(const ChunkInfo& info, const OMap<double>& experience) {
  OMap<Rune> found;
  if (const Category* category = info.category(intern("Runecraft")))
    for (const ChalId id : category->members) {
      const Challenge& c = info.at(id);
      if (str(c.name).find(kGuardianSuffix) == std::string::npos || c.output == kNoSym) continue;
      if (c.level.type != Value::Type::Int) continue;
      if (const double* paid = experience.find(c.output); paid != nullptr && *paid != 0)
        found[c.output] = {static_cast<int>(c.level.i), *paid};
    }
  return found;
}

// `(level, xp per hour)` for the minigame, at each of `levels`.
//
// Levels below `GOTR_LEVEL` are dropped rather than priced at zero: the
// minigame refuses them, which is not the same as being slow.
std::vector<std::pair<int, double>> rates(const OMap<Rune>& runes, const std::vector<std::pair<int, double>>& bands) {
  std::vector<std::pair<int, double>> found;
  for (const int level : kCurveSteps) {
    if (level < kGotrLevel) continue;
    const double mix = rune_mix(runes, level), essence = essence_per_hour(bands, runes, level);
    if (mix > 0 && essence > 0) found.emplace_back(level, mix * essence);
  }
  return found;
}

}  // namespace

// `{skill: bands}` for Guardians of the Rift, over all twelve challenges.
//
// **One curve, on all twelve, and the levels are the minigame's.** The export
// gives `Craft an ~|air rune|~ with guardian essence` a `Level` of 1 - the
// rune's own requirement - but nobody plays this below 27, so a rate written
// against the challenge's level would offer the minigame to a level-1 player.
// Bands carry their own level, which is what makes that expressible: every
// challenge gets the same points, each opening where the minigame does.
//
// **Built here rather than through `gathering.banded_methods`** for the one
// thing that function cannot do: name the activity. It labels a band
// `activity_name(task)`, so a climb spent entirely inside the minigame read
// as "Craft an air rune with guardian essence" from 30 to 99 - which is the
// per-rune confusion this module exists to remove. A knob per task is still
// emitted, because that is what `training._modelled_tasks` reads to retire
// the five different guides these were priced from.
Methods methods(const ChunkInfo& info, const Nested& valid, const std::vector<std::pair<int, double>>& bands,
                const OMap<double>& experience) {
  Offers out;
  const OMap<Rune> runes = gotr_runes(info, experience);
  std::vector<std::string> tasks;
  for (const auto& [task, _] : sub(valid, intern("Runecraft")))
    if (str(task).find(kGuardianSuffix) != std::string::npos) tasks.push_back(str(task));
  std::ranges::sort(tasks);
  if (runes.empty() || bands.empty()) return {};
  for (const auto& [level, rate] : rates(runes, bands))
    for (const std::string& task : tasks) out.add("Runecraft", kActivity, rate, level, modelled(), task);
  return std::move(out.found);
}

}  // namespace chunksim::costing::gotr
