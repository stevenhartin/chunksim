// Methods whose rate is stated rather than derived, and says so.
//
// Two activities live here and they have one thing in common: **nothing about
// them can be computed from the tables**, so the number is somebody's statement
// and the only honest thing to do is carry it with a provenance that says which
// part was measured and which was chosen.
//
// - **Moss lizard.** The experience is a formula - nine tenths of your Hunter
//   level, floored, and capped at ninety - so it climbs exactly and needs no
//   fitting. The *pace* is not published: catching three takes about half a
//   minute, so ten seconds each, and that is a guess. Every band is marked
//   `GUESS` for it.
//
//   **And the same trap pays Cooking**, which is why the cook lives here rather
//   than beside the other recipes: `costing/barbarian.py`'s rule that an action
//   paying several skills should be read once and spent several times, applied
//   to the one constant this file invents. `Cooked moss lizard`'s `{{Recipe}}`
//   is entirely published - level 30, 60 experience, one tick - so the headline
//   is 360,000 an hour, and it is not the answer: a lizard is 10 seconds to trap
//   and 0.6 to cook, so an hour of catching-and-cooking is ~340 of each and
//   Cooking reads **~20,400**. The catch is charged through
//   `Heuristics.material_seconds_per_xp` rather than folded in, so a reader sees
//   both columns, and the band is `GUESS` because the ten seconds is.
//
//   **It joined no recipe for a naming reason worth knowing**: upstream calls the
//   challenge `Cook a ~|moss lizard|~`, after the creature, where the wiki's
//   recipe output is `Cooked moss lizard`. And nothing could have priced the
//   material either - `Trap a ~|moss lizard|~` states no `Output`, so
//   `derive/search.build_world_index` gives `Raw moss lizard` no route at all.
// - **Trouble Brewing.** A whole minigame with eight skills' worth of challenges
//   and nothing tabulated anywhere. Fifteen thousand an hour is a stated
//   estimate, applied to each skill the export lists a challenge for, and it is
//   a guess twice over: in the figure, and in giving every skill the same one.
//
//   **Cooking has left this module**, which is the second entry to do so and
//   for the reason given below about Tempoross: the way to retire a `GUESS` is
//   to go and read the pages. Seven of the eight challenges are `Participate in
//   ~|Trouble Brewing|~ **for <skill> xp**`; Cooking's is the bare one, because
//   brewing the rum *is* the minigame and the rest are side-effects of running
//   about doing it - and the rum's chain turns out to be countable end to end.
//   See `costing/troublebrewing.py`. The other seven keep the 15,000, which is
//   now explicitly a statement about the *secondary* skills, and the warning
//   below that they "are the more likely to be overstated" is the reason not to
//   lift them on the strength of the one that was measured.
//
// - **The lantern harpoon.** Two squid come off one spot and which you get is
//   decided by level - and **the band lands on both challenges**, because the
//   rate is the *mix* of the two: emitted on the swordtip alone it left `Catch a
//   ~|raw jumbo squid|~` reading `unpriced` about the very number it is half of: the page has the split at 69 Fishing (69% swordtip, 31%
//   jumbo) and again at 91 (62%/38%), so the share is read at both ends and
//   straight-lined between them. The *catch rate* is not on any page - 250 an
//   hour at 52 rising to 400 at 99 comes from a video - so this is `GUESS` too,
//   and it is a bad enough method that being within a few percent is beside the
//   point: 13,750/hr at 52 and 25,244 at 99, below almost everything else
//   Fishing offers.
//
// - **Tempoross has left this module**, and it is worth saying where it went and
//   why, because it is the shape of thing that should. It was three invented
//   figures - 100,000 an hour for a crystal or infernal harpoon, 85,000 for a
//   dragon one, 80,000 for a plain one - flat across the whole climb. The wiki
//   publishes a rate for four harpoons at five levels each, and against those the
//   guess was wrong twice: a plain harpoon at level 35 is 30,000 rather than
//   80,000, and crystal and infernal are 95,000 and 76,000 rather than one number
//   for both. See `costing/tempoross.py`. **A `GUESS` here is a placeholder for a
//   page nobody has read yet**, and the way to retire one is to go and read it.
//
// - **Guardians of the Rift.** The only entry here that is an *arithmetic
//   ceiling* rather than somebody's estimate, and the distinction is worth
//   keeping: a game caps you at 250 guardian fragments however hard you mine, six
//   games fit in an hour, and a fragment pays 5 experience - so 7,500 an hour is
//   what the cap allows, not what a player averages. It is still `GUESS`, because
//   "six games an hour" and "mining constantly" are both readings rather than
//   published figures, and because a ceiling quoted as a rate overstates every
//   player who ever stops to do the rest of the minigame.
//
//   **The Crafting half is the same fragments turned into essence**, and it is
//   here rather than in a module of its own precisely because it must spend the
//   *same count*: one fragment makes one essence, so a measurement of the
//   minigame's throughput retires both bands at once. What a level buys is only
//   the payout, which `Guardian essence`'s `{{Recipe}}` states exactly - "the
//   experience is `CraftingLevel / 10`, clamped between 1 and 5" - so the curve
//   runs 1,500/hr below Crafting 10 to **7,500 from 50**.
//
//   **`costing/gotr.py`'s essence-an-hour is deliberately not used**, and the
//   reason is worth keeping. That module recovers throughput by dividing the
//   published Runecraft bands by its own modelled rune mix, and its docstring
//   says so: "calibrated, not modelled". The division is exact for reproducing
//   the bands it came from and was never checked *as a count* - and it does not
//   survive one: it implies 9,532 essence an hour at Runecraft 99 against the
//   1,500 fragments the Mining ceiling here assumes, a factor of six. The gap is
//   that the published Runecraft rate includes experience the imbue does not pay
//   (five a guardian stone, and the end-of-game charge), which inflates the
//   count when you divide it back out. Spending it on a *different* skill would
//   spend that inflation, where `gotr.py` divides and multiplies by the same mix
//   and cancels it.
//
// - **The Fishing Trawler.** A minigame with nothing tabulated; ten thousand an
//   hour is the stated figure and there is no more to it.
// - **Temple Trekking's tomes.** Seven skills have one and every one of them is a
//   viable way to train that skill, at 2,500 an hour - and **the rate doubles if
//   the player has finished Darkness of Hallowvale**, because Burgh de Rott
//   Ramble is the same trek run in reverse and twice as quickly. That is the one
//   place in this module where a *quest* decides a rate, and the export records
//   it: `completed_challenges["Quest"]` holds the completion.
//
// **Why they are not in `gathering.PROFILES`.** Neither has a node, a chance or
// an interval, and a moss lizard's experience is a function rather than a table
// entry - shaping either like the things that do have those would invite a
// comparison that does not hold.
//
// Pure: the level and the reachable set come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::stated {
namespace {

// The export's own name for the moss lizard trap.
constexpr const char* kMossLizardTask = "Trap a ~|moss lizard|~";
// Share of the Hunter level a moss lizard pays, and the cap on it.
constexpr double kMossLizardShare = 0.9;
constexpr double kMossLizardCap = 90.0;
// Moss lizards caught in an hour. **A guess**: three in about thirty seconds
// is ten seconds each, which is where this comes from and why every rate it
// produces is marked as invented.
constexpr double kMossLizardPerHour = 360.0;
// The Cooking half of the same activity, which is entirely published.
// `{{Recipe}}` for `Cooked moss lizard`: level 30, **60 experience**, **1
// tick**, one `Raw moss lizard` in. The catch drops one `Always`.
constexpr const char* kMossLizardCookTask = "Cook a ~|moss lizard|~";
constexpr double kMossLizardCookXp = 60.0;
constexpr double kMossLizardCookTicks = 1.0;
constexpr int kMossLizardCookLevel = 30;
// What a tick is worth, for the cook.
constexpr double kTickSeconds = 0.6;
// The Fishing Trawler, which is a minigame and nothing else.
constexpr const char* kTrawlerTask = "Train fishing on the ~|Fishing Trawler|~";
constexpr int kTrawlerOpens = 15;
constexpr double kTrawlerPerHour = 10000.0;
// What every Temple Trekking tome challenge ends with. Seven skills carry one
// - Agility, Firemaking, Fishing, Mining, Slayer, Thieving, Woodcutting - and
// reading the tome trains that skill, so the method is the trek itself.
constexpr const char* kTomeSuffix = "tome|~ from Temple Trekking";
// The trek's rate, and the rate once the Ramble is unlocked. **Doubling is the
// whole of the difference**: Burgh de Rott Ramble is the same journey run in
// reverse and twice as fast, so an hour buys two treks' worth of tomes.
constexpr double kTomePerHour = 2500.0;
constexpr double kTomeRamblePerHour = 5000.0;
// The quest that unlocks the Ramble, as the export's `Quest` branch names it.
constexpr const char* kRambleQuest = "~|Darkness of Hallowvale|~ Complete the quest";
// The category upstream tags a minigame challenge with, and the minigame this
// module has a figure for.
// Guardians of the Rift, which caps what mining can pay however long you do it.
constexpr const char* kRiftTask = "Mine for ~|guardian fragments|~ in Guardians of the Rift";
// The per-game fragment cap, the games an hour, and what one fragment pays.
// Their product is the ceiling; see the module docstring on why a ceiling is
// not a rate.
constexpr double kRiftFragmentCap = 250.0;
constexpr double kRiftGamesPerHour = 6.0;
constexpr double kRiftFragmentExperience = 5.0;
// The Crafting half of the same fragments. Upstream carries `Craft guardian
// fragments into ~|guardian essence|~ in Guardians of the Rift` as its own
// challenge, and `Guardian essence`'s `{{Recipe}}` states what one workbench
// use pays: "the experience is `CraftingLevel / 10`, clamped between 1 and 5
// experience (1xp below level 10; 5xp above level 50, or using the formula
// otherwise)". One fragment makes one essence, so the *count* is the same one
// the Mining side above already spends - which is the point of putting it
// here rather than in a module of its own.
constexpr const char* kRiftEssenceTask = "Craft guardian fragments into ~|guardian essence|~ in Guardians of the Rift";
constexpr double kRiftEssenceDivisor = 10.0;
constexpr double kRiftEssenceMin = 1.0;
constexpr double kRiftEssenceMax = 5.0;
constexpr const char* kTroubleBrewing = "Trouble Brewing";
// Experience an hour from Trouble Brewing, in each **secondary** skill it
// pays. A guess in the figure and a guess again in applying one figure to
// seven skills; these are the more likely to be overstated.
constexpr double kTroubleBrewingPerHour = 15000.0;
// The skills this module does **not** speak for, because something else does.
// Only Cooking, and only because it is the minigame's own skill rather than a
// side-effect of playing it - the export marks that itself, giving Cooking the
// bare `Participate in ~|Trouble Brewing|~` where the other seven are `... for
// <skill> xp`. See `costing/troublebrewing.py`, which counts it.
const Names kTroubleBrewingModelled = {"Cooking"};
// The two squid a lantern harpoon spot yields, and the tasks that name them.
const std::vector<std::pair<const char*, const char*>> kLanternTasks = {
  {"Catch a ~|raw swordtip squid|~", "raw swordtip squid"},
  {"Catch a ~|raw jumbo squid|~", "raw jumbo squid"},
};
// The level the spot opens at, and the one the jumbo squid joins the mix at.
constexpr int kLanternOpens = 52;
constexpr int kLanternMixOpens = 69;
// `(level, catches per hour)` at each end, straight-lined between. **From a
// video rather than a page**, which is why every rate here is a guess.
const Steps kLanternPace = {{52, 250.0}, {99, 400.0}};
// `(level, swordtip share)` at each end. **These two are read**: the page
// states the split at 69 and again at 91, and the line between them is the
// only part this project supplies.
const Steps kLanternSplit = {{69, 0.69}, {91, 0.62}};

bool not_a_skill(Sym category) {
  static const Names held{"Diary", "Quest", "Extra", "Combat", "Nonskill"};
  return held.contains(category);
}

// **Both challenges, because the supply is the other one.** A map holding
// the campsite and not the cavern can cook nothing, and upstream files the
// two separately - Hunter 20 in the cavern, Cooking 30 at the fire.
bool moss_lizard_cookable(const Nested& valid) {
  return offered(valid, "Cooking", kMossLizardCookTask) && offered(valid, "Hunter", kMossLizardTask);
}

// The line through two published points, read at `level`.
double straight_line(const Steps& points, int level) {
  const auto& [first_level, first] = points[0];
  const auto& [last_level, last] = points[1];
  if (last_level == first_level) return first;
  return first + (level - first_level) * (last - first) / (last_level - first_level);
}

// Squid an hour at `level`, held inside the two ends it was quoted at.
double lantern_catches_per_hour(int level) {
  return straight_line(kLanternPace, std::max(kLanternPace[0].first, std::min(level, kLanternPace[1].first)));
}

// What share of catches is the lesser squid.
//
// All of them below the level the jumbo joins at, and the published split
// thereafter - extended past 91 rather than held there, since the two points
// describe a drift rather than a ceiling.
double lantern_swordtip_share(int level) {
  if (level < kLanternMixOpens) return 1.0;
  return std::max(0.0, std::min(1.0, straight_line(kLanternSplit, level)));
}

// Fishing experience an hour from a lantern harpoon spot.
double lantern_rate(const Tables& tables, int level) {
  const auto* paid = tables.skill_info.find(intern("Fishing"));
  if (paid == nullptr) return 0.0;
  const auto* swordtip = paid->find(intern(kLanternTasks[0].second));
  const auto* jumbo = paid->find(intern(kLanternTasks[1].second));
  if (swordtip == nullptr || jumbo == nullptr) return 0.0;
  const double share = lantern_swordtip_share(level);
  return lantern_catches_per_hour(level) * (share * swordtip->second + (1.0 - share) * jumbo->second);
}

// Fragments mined an hour, which both halves of the minigame spend.
double rift_fragments_per_hour() { return kRiftFragmentCap * kRiftGamesPerHour; }

// What one workbench use pays at `level` - `level / 10`, clamped to 1..5.
//
// The wiki's own words, and the whole of what a Crafting level buys here.
double rift_essence_experience(int level) {
  return std::min(std::max(level / kRiftEssenceDivisor, kRiftEssenceMin), kRiftEssenceMax);
}

double rift_rate() { return kRiftFragmentCap * kRiftGamesPerHour * kRiftFragmentExperience; }
double rift_essence_rate(int level) { return rift_fragments_per_hour() * rift_essence_experience(level); }

// What an hour of trekking buys, which the Ramble doubles.
double tome_rate(const Dict& completed_quests) {
  return completed_quests.contains(intern(kRambleQuest)) ? kTomeRamblePerHour : kTomePerHour;
}

double moss_lizard_cook_per_hour() { return kMossLizardCookXp * 3600.0 / (kMossLizardCookTicks * kTickSeconds); }
// The trapping behind one cooked lizard, per experience it pays.
double moss_lizard_cook_seconds_per_xp() { return 3600.0 / kMossLizardPerHour / kMossLizardCookXp; }

// `floor(0.9 x level)`, capped at ninety. Exact, not fitted.
double moss_lizard_experience(int level) { return std::min(std::floor(kMossLizardShare * level), kMossLizardCap); }

}  // namespace

// `{task: seconds of trapping per experience}`, where the map can do both.
//
// Nothing else fills this in: upstream states no `Output` on `Trap a
// ~|moss lizard|~`, so `derive/search.build_world_index` gives `Raw moss
// lizard` no route and the item walk cannot price one.
OMap<double> moss_lizard_cook_material_seconds_per_xp(const Nested& valid) {
  OMap<double> out;
  if (moss_lizard_cookable(valid)) out[intern(kMossLizardCookTask)] = moss_lizard_cook_seconds_per_xp();
  return out;
}

// `{skill: (...)}` for whichever of these a map can reach.
Methods methods(const Nested& valid, const Tables& tables, const Dict& completed_quests) {
  Offers out;
  const double tome = tome_rate(completed_quests);
  for (const auto& [skill, tasks] : valid) {
    if (not_a_skill(skill)) continue;
    for (const auto& [task, _] : tasks)
      if (str(task).ends_with(kTomeSuffix)) {
        out.add(str(skill), "Temple Trekking", tome, 1, guess(), str(task));
        break;
      }
  }
  if (offered(valid, "Mining", kRiftTask))
    out.add("Mining", "Guardians of the Rift", rift_rate(), 1, guess(), kRiftTask);
  if (offered(valid, "Crafting", kRiftEssenceTask))
    for (const int level : levels_from(1))
      out.add("Crafting", "Guardians of the Rift", rift_essence_rate(level), level, guess(), kRiftEssenceTask);
  if (offered(valid, "Fishing", kTrawlerTask))
    out.add("Fishing", "Fishing Trawler", kTrawlerPerHour, kTrawlerOpens, guess(), kTrawlerTask);
  for (const int level : levels_from(kLanternOpens))
    if (const double paid = lantern_rate(tables, level); paid > 0)
      for (const auto& [task, _] : kLanternTasks)
        if (offered(valid, "Fishing", task)) out.add("Fishing", "lantern harpoon", paid, level, guess(), task);
  if (offered(valid, "Hunter", kMossLizardTask))
    for (const int level : levels_from(20))
      if (const double paid = moss_lizard_experience(level); paid > 0)
        out.add("Hunter", "moss lizard", paid * kMossLizardPerHour, level, guess(), kMossLizardTask);
  if (moss_lizard_cookable(valid))
    out.add("Cooking", "moss lizard", moss_lizard_cook_per_hour(), kMossLizardCookLevel, guess(), kMossLizardCookTask);
  for (const auto& [skill, tasks] : valid) {
    if (not_a_skill(skill) || kTroubleBrewingModelled.contains(skill)) continue;
    for (const auto& [task, _] : tasks)
      if (str(task).find(kTroubleBrewing) != std::string::npos) {
        out.add(str(skill), "Trouble Brewing", kTroubleBrewingPerHour, 1, guess(), str(task));
        break;
      }
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::stated
