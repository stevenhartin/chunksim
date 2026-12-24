// A cast priced from the wiki's own speed, for the spells nothing else reaches.
//
// **Magic was the worst-covered skill in the project and the missing number was
// one field.** The export lists 175 primary Magic challenges and 57 of them had a
// rate; the rest were `Cast ~|high level alchemy|~` and its kind - the archetypal
// Magic training method, absent entirely. What was already here is the *cost*:
// `infobox_spell` states the runes a cast eats, and `heuristics.spell_materials`
// has been joining them onto the export's `Cast ...` tasks for a while, 190 of
// 214. What was missing is how long a cast takes, and the infobox states that
// too, as `|speed = 5 ticks`.
//
// **It is not in the Bucket, which is why nobody had it.** `infobox_spell`
// exposes six fields - cost, exp, level, slayerlevel, spellbook, type - and a
// duration is not among them, so `chunksim heuristics` now sends the same page
// names back through `fetch_wiki_pages` and reads the line. Four batched requests
// for 201 pages; 200 state a speed and 156 of the export's 190 joined tasks end
// up timed.
//
// ### Only utility spells, and upstream's own field says which
//
// The infobox's `type` splits the 190 into **Combat 86, Utility 53, Teleport
// 51**, and only one of those three has a speed that is the whole cost of a cast:
//
// - **Utility** is a spell aimed at an item in your inventory - alchemy,
//   superheat, the enchants, charge orbs, bones to bananas, plank make, tan
//   leather. You cast, the item changes, you cast again. `speed` is the loop.
// - **Teleport** is priced, and the reason it used to be refused was wrong. The
//   claim was that a cast "moves you somewhere you cannot cast it again" and
//   that the return trip is unstated. You cast it again from where you land, and
//   `Pay-to-play Magic training` publishes the rate for exactly that:
//   "Repeatedly casting Camelot Teleport offers around 80,000 experience per
//   hour, with 55.5 experience per cast."
//
//   What *is* true is that the animation alone overstates - 111,000/hr against
//   that observed 80,000 - and the difference is a fixed **0.698 seconds** of
//   clicking, which is what `TELEPORT_OVERHEAD_SECONDS` carries. One published
//   figure, one parameter, spent on every teleport because the overhead is the
//   interface rather than the destination.
//
//   A lectern is still the *other* answer and a better one where it applies:
//   `costing/lectern.py` prices making tablets, which pays the same experience
//   and spends no runes.
// - **Combat** is priced here too, and the figure is the **base experience a
//   cast pays whether or not it lands**. That is a real method - splashing is
//   what the whole of low-level Magic training used to be - and every term it
//   needs is published: 5 ticks (checked on 22 combat spells, all flat, none
//   carrying the `(N on autocast)` aside an earlier version of this docstring
//   claimed), the base experience, and the runes.
//
//   **What it deliberately does not count is damage experience.** A cast that
//   hits also pays `2 x damage`, and that depends on the target, the gear and
//   the gates - which is `costing/combat_xp.py`'s question and is answered there
//   far better than a bare speed could. So this is a *floor* on casting the
//   spell, correct for splashing and conservative for fighting, and it never
//   competes with the combat answer because `training_bands` takes the maximum.
//
//   This module used to refuse the kind outright on the grounds that
//   `combat_xp.py` "already prices it". That is true of the *skill* and false of
//   these *challenges*: `combat_xp` keys its rates on `monster_stats/<monster>`,
//   so all 56 combat `Cast ...` methods read `unpriced` while Magic itself was
//   covered - the model having an answer to a different question.
//
// ### The materials are the export's, not the infobox's
//
// `spell_materials` carries the runes, and the runes are not the whole cost:
// `Cast ~|bones to bananas|~` eats a **big bone**, `Cast ~|lvl-3 enchant|~` a
// piece of ruby jewellery, `Smelt a ~|steel bar|~ with superheat item` an iron
// ore and a coal. Upstream lists every one of them in the challenge's own
// `Items`, so that is what is charged - through the same `input_seconds` closure
// `recipe_rates` uses, so the walk answers "how long to get a big bone" once and
// both layers spend the same answer. Priced on runes alone bones to bananas
// reads 150,000/hr, which is a spell that would have won the whole climb.
//
// **So the rate is all-inclusive and says so.** `SPELL_SOURCE` joins
// `RECIPE_SOURCE` in `training._ALL_INCLUSIVE_SOURCES`: the figure already has
// the materials in it and `material_seconds_per_xp` must not add them again.
//
// ### Where it sits: under the recipes, over the scrape
//
// `apply` runs *after* `recipe_rates.apply` and fills only what that left at the
// floor or on a guide - the same `REPLACEABLE` whitelist, imported rather than
// restated. A recipe knows which variant of an action it describes and carries
// its own tick cost; where both reach a task the recipe is the more specific
// claim. Where nothing reaches it, a cast timed by the wiki and charged by the
// export beats a money-making guide, which is the layering's standing rule.
//
// Pure: the challenges, the costs and the pricing closure all come in as
// arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::spells {
namespace {

// The `infobox_spell` types whose stated speed is the whole cost of a cast.
// See the module docstring for why `Teleport` is refused rather than
// approximated, and for what a `Combat` figure here does and does not claim.
const Names kPricedKinds = {"Utility", "Combat", "Teleport"};
// `Pay-to-play Magic training`'s own observation, and the only published
// cadence for repeat-casting a teleport: "Repeatedly casting Camelot Teleport
// offers around 80,000 experience per hour, with 55.5 experience per cast."
constexpr double kCamelotXp = 55.5;
constexpr double kCamelotHourly = 80000.0;
constexpr int kCamelotTicks = 3;
// Seconds a teleport costs *beyond* its animation, calibrated from that one
// figure - 55.5 x 3600 / 80,000 is a 2.498s cycle against a 1.8s animation.
//
// **This is the correction the kind used to be refused over.** An earlier
// version of this module held that a teleport "moves you somewhere you cannot
// cast it again" and that the return trip is unstated, so only a lectern
// tablet could price one. The wiki disagrees in as many words: you cast it
// again from where you land, and the guide publishes the rate for doing so.
// What is true is that the animation alone overstates - 111,000/hr against
// the observed 80,000 - and the gap is this fixed 0.7s of clicking rather
// than an unknowable journey.
//
// Spent on every teleport rather than Camelot alone, because the overhead is
// the interface and not the destination: a 4-tick teleport cycles in 3.098s.
constexpr double kTeleportOverheadSeconds = kCamelotXp * 3600.0 / kCamelotHourly-kCamelotTicks * 0.6;
// The kind that pays it.
constexpr const char* kTeleportKind = "Teleport";
// One game tick, in seconds.
constexpr double kTickSeconds = 0.6;
// `Rate.source` and `Rate.match` for a cast priced here.
const Sym kSpellSource = intern("spell"), kSpellMatch = intern("computed");
// Upstream's marker for an item a challenge consumes rather than merely needs.
// Stripped before pricing, exactly as `estimate._route_hours` strips it.
constexpr const char* kConsumed = "*";
// Upstream's marker for "any member of this family will do", stripped for the
// quest-reward test in `rate_for` - a family name never matches a prize.
constexpr const char* kFamily = "[+]";
// How upstream names a cast paid for with a blighted sack rather than runes.
// Longest first, so `Cast ~|X|~ from a blighted spell sack` is not left with a
// stray `blighted` when the shorter suffix is stripped.
const std::vector<const char*> kSackSuffixes = {
  " from a blighted spell sack",
  " from a spell sack",
};
// Ticks a cast takes where the wiki states none, keyed by the export's task.
//
// **The spell layer's `recipe_rates.stated_ticks`**, and held to the same
// rule: it fills only where `infobox_spell` is blank and can never overwrite
// a published figure. A default would be an invention, but a *stated* figure
// for one named spell is a claim somebody can check.
//
// One entry. `Monster Examine` is an ordinary manual cast at the standard
// five ticks - it is neither instant nor on a cooldown, and its infobox
// simply leaves `speed` blank where every other Combat and Utility spell in
// the book fills it. The other five spells whose cadence the wiki omits are
// not this: they are in `costing/oneoff.py`, because their wait belongs to a
// drop table or a growth clock rather than to the cast.
const Lut<double> kStatedTicks = {
  {"Cast ~|monster inspect|~", 5.0},
};

using Costs = OMap<MaterialCost>;

std::string bare(std::string_view item) { return std::string(py::strip(py::replace_all(item, kConsumed, ""))); }

// The plain cast a sack variant is a variant *of*, or `""`.
//
// `Cast ~|wind wave|~ from a blighted spell sack` -> `Cast ~|wind wave|~`.
std::string base_cast(std::string_view task) {
  for (const std::string_view suffix : kSackSuffixes)
    if (task.ends_with(suffix)) return std::string(task.substr(0, task.size() - suffix.size()));
  return "";
}

// `costs` plus every sack variant, taking its base spell's numbers.
//
// **A blighted sack is a replacement for the runes and nothing else** - the
// same spell, the same experience, the same cast speed - so the variant
// borrows all three from the cast it names and differs only in what it eats.
// That difference costs nothing here: `rate_for` charges the *challenge's*
// own `Items`, which is the sack, so the runes are never charged for a cast
// that does not use them.
//
// Upstream carries 18 of these and no `infobox_spell` covers one, because
// the sack is an item rather than a spell - which is why they were the only
// `Cast ...` methods with no entry at all rather than a partial one.
//
// Never overwrites: a variant upstream also gave its own infobox entry keeps
// it, for the reason `with_aliases` never displaces a real name.
Costs with_sacks(const Costs& costs, const ChunkInfo& info) {
  Costs found = costs;
  if (const Category* magic = info.category(intern("Magic")))
    for (const ChalId id : magic->members) {
      const Challenge& challenge = info.at(id);
      if (!challenge.defined || found.contains(challenge.name)) continue;
      const std::string plain = base_cast(str(challenge.name));
      const MaterialCost* base = plain.empty() ? nullptr : found.find(intern(plain));
      if (base == nullptr) continue;
      MaterialCost cost{base->experience, {}, base->kind, base->ticks};
      for (const Sym item : names_in(challenge, "Items")) cost.items[intern(bare(str(item)))] = 1.0;
      found[challenge.name] = std::move(cost);
    }
  return found;
}

// `costs` with `STATED_TICKS` filled in where the wiki states nothing.
void timed(Costs& costs) {
  for (const auto& [task, ticks] : kStatedTicks)
    if (MaterialCost* cost = costs.find(task); cost != nullptr && (!cost->ticks || *cost->ticks == 0)) cost->ticks = ticks;
}

// The entries this module will price: utility spells with a stated speed.
//
// A zero speed is dropped with the untimed ones. Magic Imbue states `0
// ticks`, and an action priced at no time is the fastest method in the game -
// the same refusal `recipe_rates.rate_for` makes of an untimed recipe.
bool castable(const MaterialCost& cost) {
  return kPricedKinds.contains(cost.kind) && cost.ticks && *cost.ticks > 0 && cost.experience > 0;
}

// Seconds one cast takes, before its materials.
//
// A teleport carries `TELEPORT_OVERHEAD_SECONDS` on top of its animation -
// see that constant for the figure it is calibrated against and for why the
// animation alone is 39% optimistic.
double cast_seconds(const MaterialCost& cost) {
  double seconds = cost.ticks.value_or(0.0) * kTickSeconds;
  if (str(cost.kind) == kTeleportKind) seconds += kTeleportOverheadSeconds;
  return seconds;
}

// Every item a quest or diary hands over, from the export's own `Reward`.
//
// 206 of them, and **138 have no route in `WorldIndex.item_sources`** -
// `derive/search.build_world_index` reads a challenge's `Output` and not its
// `Reward`, so a quest prize is an item the walk cannot price. See
// `held_free` for why that is not the gap it looks like.
std::unordered_set<Sym> quest_rewards(const ChunkInfo& info) {
  std::unordered_set<Sym> found;
  for (const Challenge* challenge : info.challenges())
    if (challenge->defined)
      for (const Sym item : names_in(*challenge, "Reward")) found.insert(item);
  return found;
}

struct Cast {
  double rate = 0;
  Sym missing = kNoSym;  // the item nothing here can get
};
// Experience an hour for one cast, or `None` where an input has no route.
//
// **Refused rather than quoted**, on the rule `recipe_rates.rate_for` states:
// tick-math over inputs nothing can price is a made-up number, and the
// inputs in question are exactly the ones too hard to price.
Cast rate_for(const Challenge& challenge, const MaterialCost& cost, const Collect& collect,
              const std::unordered_set<Sym>& rewards) {
  double seconds = cast_seconds(cost);
  for (const Sym item : names_in(challenge, "Items")) {
    const std::string wanted = bare(str(item));
    // A staff a quest hands out is held rather than spent.
    if (str(item).find(kConsumed) == std::string::npos &&
        rewards.contains(intern(py::strip(py::replace_all(wanted, kFamily, "")))))
      continue;
    const auto priced = collect(intern(wanted), 1.0);
    if (!priced) return {0.0, intern(wanted)};
    seconds += *priced;
  }
  return {seconds <= 0 ? 0.0 : cost.experience * 3600.0 / seconds, kNoSym};
}

}  // namespace

// `{task: experience an hour}` for every reachable utility spell.
//
// Only methods in `valid`, so this inherits the derivation's reachability
// gate rather than inventing a second one - and only `Primary` ones, since a
// challenge upstream does not call a training method is not one here either.
OMap<double> computed_rates(const ChunkInfo& info, const Nested& valid, const OMap<MaterialCost>& spell_costs,
                            const Collect& collect, OMap<Sym>& dropped) {
  Costs costs = with_sacks(spell_costs, info);
  timed(costs);
  const std::unordered_set<Sym> rewards = quest_rewards(info);
  const Sym magic = intern("Magic");
  const Dict& reachable = sub(valid, magic);
  OMap<double> priced;
  for (const auto& [task, cost] : costs) {
    if (!castable(cost) || !reachable.contains(task)) continue;
    const Challenge* challenge = info.challenge(magic, task);
    if (challenge == nullptr || !challenge->primary) continue;
    const Cast cast = rate_for(*challenge, cost, collect, rewards);
    if (cast.rate > 0)
      priced[task] = cast.rate;
    else
      dropped[task] = cast.missing == kNoSym ? intern("") : cast.missing;
  }
  return priced;
}

// `training` with a spell rate wherever nothing better already describes it.
//
// **Run after `recipe_rates.apply` and sharing its whitelist.** A recipe
// knows which variant of an action it describes and carries its own tick
// cost, so where both reach a task the recipe is the more specific claim and
// keeps it; `REPLACEABLE` is imported rather than restated so the two
// layers cannot drift about what a computed rate may overwrite.
//
// A hand pin outranks both, as everywhere else.
void apply(OMap<OMap<Rate>>& training, const OMap<double>& computed, const std::unordered_set<Sym>& pinned) {
  const Sym magic = intern("Magic");
  for (const auto& [task, value] : computed) {
    if (pinned.contains(task)) continue;
    const OMap<Rate>* skills = training.find(task);
    const Rate* existing = skills == nullptr ? nullptr : skills->find(magic);
    if (existing == nullptr || replaceable(*existing)) training[task][magic] = {value, kSpellSource, kSpellMatch};
  }
}

// `training` with the scraped rate removed from every untabled teleport.
//
// **Narrower than it was, because the kind is priced now.** This used to be
// the whole answer for a teleport, on the since-disproved grounds that a
// bare cast is not a training method - see the module docstring. What it
// still does is stop a *guide about making tablets* standing in for a map
// that can build no lectern; the computed cast rate survives it and is what
// such a map actually has.
//
// What this stops is the shape the marlin did: `mmg:Money making guide/
// Creating Varrock teleport tablets` is a real figure for a real method, and
// on a map with no player-owned house it is a figure for a method that map
// does not have. Measured, it is one task on each cached map - Varrock on the
// reference map, which builds no lectern at all, and teleport to house on the
// second, which builds every lectern below the mahogany eagle one.
//
// A hand pin survives, and so does anything above the scrape: a `modelled`
// rate is a model's own answer about a whole activity rather than a claim
// about which lectern was built.
void refuse_untabled(OMap<OMap<Rate>>& training, const OMap<MaterialCost>& costs, const std::unordered_set<Sym>& tabled,
                     const std::unordered_set<Sym>& pinned) {
  const Sym magic = intern("Magic");
  for (const auto& [task, cost] : costs) {
    if (str(cost.kind) != kTeleportKind || tabled.contains(task) || pinned.contains(task)) continue;
    OMap<Rate>* skills = training.find(task);
    const Rate* rate = skills == nullptr ? nullptr : skills->find(magic);
    if (rate != nullptr && replaceable(*rate)) skills->erase(magic);
  }
}

}  // namespace chunksim::costing::spells
