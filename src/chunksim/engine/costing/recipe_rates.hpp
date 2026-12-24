// How fast a made thing is made, from the wiki's own per-action numbers.
//
// **The rate this replaces was a guess by association.** `heuristics.py` joins a
// training method to a money-making guide by *name*, which reaches 225 of 2,657
// methods and, when it reaches, is still only evidence that someone wrote a guide
// with a similar title. `remote/recipes.py` brings back the two numbers that
// actually decide a rate - experience per action and the action's tick cost - for
// 3,889 recipes across thirteen skills, and this module turns them into an hourly
// figure:
//
//     xp_per_hour = experience * 3600 / (0.6 * ticks + input_seconds + trip_share)
//
// Three parts, each of which has to be right for the answer to mean anything:
//
// **The join is exact, on `Output`.** A challenge carries the item it produces
// (`Mix a ~|combat potion|~` -> `Combat potion(4)`) and a recipe carries the item
// it produces, so the two meet on a full string with no fuzz anywhere. Measured
// against the real export: 93% of Cooking's primary methods, 94% of Herblore's,
// 95% of Fletching's and Runecraft's, 91% of Crafting's. Contrast
// `heuristics.py`, whose joins really do span two vocabularies and need a
// `contained` tier - here there is nothing to be fuzzy about, and a name that
// does not match exactly is a method this module declines to price.
//
// **Gathering skills are absent, and that is the honest answer.** Fishing,
// Woodcutting, Firemaking and Farming join at ~0% because a fishing spot is not a
// recipe: the wiki records no `{{Recipe}}` for it, so there are no ticks and no
// materials to read. Reporting a 0% join as coverage of the skill would read as
// this module having failed at something it never attempted. **`costing/gathering.py`
// is the model of their own they were waiting for**, and it is where a log's or an
// ore's cost now comes from - including the cost of the ones this module's recipes
// consume, which is the join between the two halves.
//
// **An input you cannot obtain drops the method.** `input_seconds` is the caller's
// `_item_hours` walk, which prices the cheapest route to a material and returns
// `None` when there is not one. Treating that `None` as zero - pricing the action
// at its tick cost alone - makes a method whose ingredients are unreachable the
// *fastest* thing on the map, and it would open a band at whatever level it sits
// at. So a method with an unpriceable input is not a slow method here; it is not a
// method at all.
//
// Two judgement calls worth knowing before reading a number:
//
// - **A variant is assumed available, but only among the ones the task did not
//   rule out.** `Bronze bar` has three recipes - a 5-tick furnace, an 11-tick
//   Blast Furnace, and a 3-tick `Superheat` - and nothing in the export says
//   whether this map reaches a blast furnace, so the fastest wins. It is
//   optimistic in exactly the way that picks up a facility a chunk map may not
//   hold. **What it may not do is cross a method the task named**: upstream
//   offers `Smelt a ~|bronze bar|~` and the same `with superheat item`, and
//   taking the fastest across all three priced the furnace task as a spell and
//   made the pair look ambiguous when it never was. `variant_candidates` gives
//   each task the variants it names, or the ones no sibling named.
// - **Input time is *serial* with the action.** A tick spent making is not a tick
//   spent gathering, so the two add. That is right for the materials you buy or
//   make and pessimistic for the ones that come off a monster you were killing
//   anyway - the alternative, ignoring input time entirely, is the error this
//   module exists to remove.
//
// Pure: the caller supplies both the recipes and the pricing callable, so nothing
// here reads disk or network and no `_Walk` has to cross a module boundary.
#pragma once
#include <functional>

#include "costing/item_walk.hpp"

namespace chunksim::costing {

// What obtaining some of an item costs in seconds; nothing when no route does.
using Collect = std::function<std::optional<double>(Sym item, double quantity)>;
using RecipeRefs = std::vector<const RecipeRow*>;

// This skill's recipes, or none.
const std::vector<RecipeRow>& rows_of(const Recipes& recipes, std::string_view skill);
bool replaceable(const Rate& rate);
// Take every guide-made rate off these tasks, and a task left with none out.
void drop_replaceable(OMap<OMap<Rate>>& training, const std::unordered_set<Sym>& tasks);

// One training method, priced from the action it actually performs.
struct ActionRate {
  Sym task = kNoSym;
  Sym skill = kNoSym;
  double xp_per_hour = 0;
  double experience = 0;
  // **A float, because not every action is tick-gated.** Cleaning a herb
  // costs 18/28 of a tick - see `costing/herblore.py` - and truncating that
  // to an `int` made it free, which in the item walk is the fastest method
  // in the game.
  double ticks = 0;
  // Seconds of gathering per action, across every material.
  double input_seconds = 0;
  Sym output = kNoSym;
  std::vector<Sym> materials;
  // The trip share this action was priced with - see `trip_seconds`. Carried
  // rather than recomputed because an `ActionRate` no longer holds the
  // recipe it came from, and the two must not be able to disagree.
  double trip_seconds = 0;
  // The wiki's own label for *which* way of making `output` this is -
  // `Superheat`, `Blast Furnace`, or empty for the ordinary one. Carried
  // because `_ambiguous` asks whether two tasks landed on the same recipe,
  // and `output` alone cannot answer that; see `variant_candidates`.
  Sym variant = kNoSym;
  // What this rate describes: a skill, an item, *which* way of making
  // it, and what it is made from.
  //
  // The variant is in here because it is the whole question `_ambiguous`
  // asks. Keyed on the item alone, the two ways of smelting a bar are one
  // answer given twice; keyed on the recipe, they are two answers.
  //
  // **The materials are in here for the same reason and were missing.**
  // The wiki labels a variant only where the *method* differs (a furnace
  // against a Blast Furnace); where the difference is what goes in, every
  // recipe carries an empty label. Ten fish make `Fine fish offcuts`, so
  // four cut-up tasks that had each correctly chosen their own fish still
  // read as one recipe describing four methods - and `apply`'s guard then
  // held a money-making guide about *cooking* a marlin over the recipe for
  // the knife. Two recipes differing only in their input are two answers,
  // exactly as two differing only in their variant are.
  std::string key() const;
  // The action alone: its animation and the overhead, no materials.
  //
  // **What `estimate._route_hours` needs and `action_seconds` is not.**
  // The walk charges a conversion's inputs itself, so handing it the whole
  // cycle would bill the materials twice.
  double performing_seconds() const { return 0.6 * ticks + trip_seconds; }
  // The whole cycle: the animation, the materials, and the overhead.
  //
  // All three, because leaving the overhead out here and adding it in
  // `action_seconds()` is how the fit harness came to subtract it twice.
  double action_seconds() const { return 0.6 * ticks + input_seconds + trip_seconds; }
};

// What the join reached, per skill, so a total can be read honestly.
struct RecipeCoverage {
  // Skill -> (methods priced, primary methods offered).
  OMap<std::pair<int, int>> skills;  // priced, offered
  // Methods that joined a recipe but lost an input to `None`, each with
  // the material that blocked it - `""` where the recipe was refused for
  // want of a duration rather than an input. See `unroutable`.
  OMap<Sym> dropped;                 // task -> the material nothing here reaches
};

struct Chosen {
  const RecipeRow* recipe = nullptr;
  double rate = 0, materials = 0;
};

const OMap<Sym>& hand_aliases();
const OMap<Sym>& material_aliases();

// Every challenge's recipes, joined.
//
// **None of it depends on a world**: the join reads the export's challenges and
// the scraped recipes, and a map only decides which lecterns are standing. So
// it is built once and shared by every world of a run, where the Python redoes
// it for each.
class RecipeBook {
 public:
  struct Join {
    Sym output = kNoSym;
    RecipeRefs candidates;
    RecipeRefs tablets;  // rows a lectern might make, which outrank the rest
  };
  RecipeBook(std::shared_ptr<const ChunkInfo> info, std::shared_ptr<const Recipes> recipes, const OMap<Sym>& aliases);

  const Recipes& recipes() const { return *recipes_; }
  // Every duration this project states where the wiki publishes none.
  //
  // **One answer, because three callers ask it.** `computed_rates`,
  // `challenge_experience` and the item walk's own recipe corpus
  // (`estimate._setup`) each need to know how long an untimed action takes,
  // and three copies of the merge is three chances for the walk and the rate
  // layer to disagree about the same recipe.
  //
  // Each contributor fills only where the wiki says nothing, so a published
  // tick cost is never overwritten: `herblore` states the bank cycle a clean
  // herb costs, `chisel` states the zero a dark essence block costs on a run
  // already paid for, `fishcutting` states the three ticks a knife costs on
  // a crab - the wiki's own figure for the same knife on a fish - and
  // `yewtree` states the one cell a family of otherwise-identical garden
  // trees leaves blank on this one page, and `greenman` the one cell its
  // two-recipe family leaves blank - measured in game rather than borrowed,
  // with the sibling's published 4 as the check; `gnomecooking` states the one
  // tick three of the four gnome crunchies publish and the fourth does not.
  // `potionsteps` fills two Herblore blanks in families that publish the rest -
  // the one barbarian mix of twenty-nine the wiki left untimed, and the two
  // middle combines of the sanfew serum, whose third step states the two ticks
  // all three share. `feathering` is the largest of them by far: 145 of Fletching's 158 untimed recipes are a stack of
  // feathers onto a stack of tips, and the four the wiki *does* time are all
  // 2 ticks.
  const OMap<double>& stated_ticks() const { return stated_; }

  // `{task: (skill, experience one performance pays)}`, for every challenge
  // a recipe describes.
  //
  // **What the item walk needs to credit its own gathering.** Charging a
  // method for the bar it consumes and discarding the Smithing the smelting
  // paid prices that half as somebody else's work - but the credit is only
  // honest for the route the walk *chose*, so the walk has to carry it and
  // this is the lookup it carries. See `estimate._Priced.experience`.
  //
  // Joined exactly as `computed_rates` joins, through the same `_joined`,
  // because a second answer to "which recipe is this challenge" is the thing
  // most likely to drift.
  //
  // `valid` is this map's reachable set, and it is here for one reason: which
  // lectern a map can build decides whether a teleport has a tablet route at
  // all (`costing/lectern.py`). Omitted, no teleport joins - which is the
  // conservative answer and the one a caller with no derivation to hand
  // should get.
  OMap<std::pair<Sym, double>> challenge_experience(const Nested& valid) const;
  // Every reachable primary method `recipes` can price, by task and skill.
  //
  // The task half of the key is the raw challenge name, because that is what
  // `Heuristics.training` is keyed by everywhere else - markup and all.
  //
  // Only methods in `valid` are considered, so this inherits the derivation's
  // reachability gate rather than inventing a second one.
  //
  // `aliases` is the wiki's own redirect map for the names this join missed -
  // empty unless `chunksim recipes` has been run against an export, and a
  // supported way to run, exactly as an absent recipe blob is.
  //
  // **Keyed by `(task, skill)` rather than by task, because upstream files one
  // challenge under both skills it pays** and this loop runs once per skill.
  // Keyed by task alone the later skill silently overwrote the earlier one, in
  // *alphabetical* order - so `Fletch a ~|wolfbone arrowtip|~` kept Fletching
  // and read `unpriced` under Crafting, and `Replace a ~|light orb|~ in
  // Dorgesh-Kaan` kept Crafting and lost Firemaking. Measured over the
  // every-rollable-chunk map, 37 primary challenges are valid under more than
  // one skill and 13 of them reach this; those two are the ones no other layer
  // already answers for, the rest being the ten `with superheat item` smelts
  // (`costing/spells.py` prices the Magic copies) and an avernic tread
  // (`costing/oneoff.py`).
  std::pair<std::vector<ActionRate>, RecipeCoverage> computed_rates(const Nested& valid, const Collect& collect) const;
  // The winning recipe behind one task's `ActionRate`, re-run rather than
  // recovered.
  //
  // **`ActionRate` deliberately does not keep the `Recipe` it came from** (see
  // its own docstring) - `training.trace_option` needs the real one back,
  // materials and quantities included, to walk what a training method's own
  // action actually consumes. This runs the same join (`_joined`, off the
  // same `_skill_join_tables`) and the same selection (`rate_for`)
  // `computed_rates` runs for every task in `skill` at once, for just the one
  // a caller asked about - not a second implementation, the same two
  // functions called with a narrower `task`.
  //
  // `None` where `task` is not a valid, primary, recipe-joinable method for
  // `skill` - the same gate `computed_rates` applies before ever reaching
  // `rate_for`.
  std::optional<Chosen> recipe_for_task(const Nested& valid, Sym task, Sym skill, const Collect& collect) const;

 private:
  // `(output, recipes)` for one challenge, or `None` where nothing joins.
  //
  // **One answer to "which recipe is this challenge", shared.**
  // `computed_rates` and `challenge_experience` both ask it, and the second's
  // docstring already said a second answer is the thing most likely to drift -
  // so there is one.
  //
  // Two families are checked before the `Output` join, both because their key
  // is not an `Output` at all. Upstream names a knife action's output `Marlin
  // loot`, a bundle the wiki has no page for, so that join runs on the fish
  // going in (`costing/fishcutting.py`). And upstream names a teleport
  // `Cast ~|camelot teleport|~` where the only repeatable form of that cast is
  // `Camelot teleport (tablet)` at a lectern (`costing/lectern.py`) - a cast
  // that moves you is not a method, so the tablet is not a fallback here but
  // the answer.
  std::optional<Join> joined(const OMap<Join>& joins, Sym task, const Nested& valid) const;
  // The fastest of `recipes` that prices end to end.
  //
  // `(recipe, rate, material seconds)` - the last **summed, never recovered by
  // subtracting the ticks back off the total**. That subtraction left 4.4e-16
  // where a shop-bought material should have been exactly zero, and every
  // caller asking "did the materials cost anything" got the wrong answer for
  // seventeen of twenty-one methods.
  //
  // **`None` drops the method, and drops its material cost with it - which
  // biases the wrong way.** Refusing the *rate* is right: tick-math over inputs
  // nothing can price is a made-up number. But `computed_rates` is also the
  // only source of `material_seconds_per_xp`, so a method that keeps a scraped
  // rate then ranks as though its inputs were free - and the inputs in question
  // are precisely the ones too hard to price. Measured on both cached maps (60
  // such methods on the reference map, 76 on the second) **not one wins a
  // band**, so this is
  // recorded rather than fixed; it would start to matter on a map whose Cooking
  // or Crafting climb has nothing better to offer.
  std::optional<Chosen> rate_for(const RecipeRefs& recipes, const Collect& collect) const;

  std::shared_ptr<const ChunkInfo> info_;
  std::shared_ptr<const Recipes> recipes_;
  OMap<double> stated_;
  OMap<OMap<Join>> joins_;  // skill -> task
};

// Every name a challenge offers a recipe, most specific first.
//
// `Output` is upstream's own statement of what the method produces and is
// tried first. `Output Object` is the same thing for a built object. The
// task's own words are last and are still an **exact** match - the verb is
// removed mechanically and the remainder compared whole - so this stays a
// join on a full string rather than becoming a containment tier.
std::vector<std::string> join_keys(const Challenge& challenge, std::string_view skill = {});
// The share of a bank trip one action of `recipe` costs.
//
// **What a flat constant could not see.** An action is not charged for a trip;
// it is charged for its *share* of one, and the share is decided by how many
// actions an inventory covers. A Giants' Foundry preform eats 28 bars, so a
// trip buys exactly one action and it pays for the whole run; a bowstring on
// a longbow eats one, so a trip buys 27 and each pays a twenty-seventh. Priced
// flat, those two came out the same.
//
// **Consuming nothing means no trip at all.** That is the "some can do
// infinite" case - an action with no materials has nothing to carry, so there
// is nothing to walk back for, and charging it a trip share would invent
// downtime. Cutting a gem from a gem you are already holding is not the
// shape; a fire lit from logs you just chopped is.
//
// The quantities are the recipe's own, so this needs no new data.
double trip_seconds(const RecipeRow& recipe);
// Ticks one action of `recipe` costs, or `None` where nothing says.
//
// Three sources in order, and the order is the whole of it: a duration the
// wiki published, then one a module stated for an action the wiki left
// blank *or* called instant, then `ZERO_TICK_TICKS` for a stated instant
// nothing else spoke for. A blank with no stated figure stays `None`, which
// is what drops the method.
std::optional<double> ticks_for(const RecipeRow& recipe, const OMap<double>& stated_ticks);
// Seconds of gathering for one action's materials, or `None` if any has
// no route.
//
// `None` propagates deliberately: see the module docstring on why an
// unpriceable input drops the method rather than falling back to ticks.
std::optional<double> material_seconds(const RecipeRow& recipe, const Collect& collect);
// `task` without upstream's `(alt)` marker.
//
// **An `(alt)` twin is bookkeeping, not a second method.** Measured over the
// whole export there are 20 of them, **every one** has a non-alt twin, and
// every difference between a pair is a flag or a second route into the same
// action - `ManualNonProcessing` on the fish cut-ups, `ForestryXp` on the
// felling axes, a `Tasks` gate naming the other skill on the rations. Not
// one names a different thing made. So two rates that differ only by this
// suffix are one method seen twice, and `_ambiguous` must not read the pair
// as a recipe that cannot say which task it describes.
std::string base_task(std::string_view task);

// `training` with the scraped rate removed from every dropped method.
//
// **A dropped method keeps its guide rate *and pays nothing for materials*,
// which biases the wrong way.** `rate_for` returns `None` when an input has
// no route - rightly, since tick-math over inputs nothing can price is a
// made-up number - but it is also the only source of
// `material_seconds_per_xp`, so the scrape then ranks as though the
// ingredients were free. And the ingredients in question are precisely the
// ones too hard to price.
//
// `rate_for`'s docstring recorded this rather than fixing it, on the measured
// grounds that **not one such method won a band**. That stopped being true:
// `Mix an ~|ancient mix|~` needs an `Ancient brew(2)` the map cannot route,
// so the recipe was dropped and `wiki:herblore`'s 522,500/hr stood
// unchallenged against recipe-priced neighbours at 30,546 - and it took the
// top four bands of the skill.
//
// So a method this project cannot cost is refused rather than quoted. A hand
// pin survives, as everywhere, and so does a *modelled* rate: a model
// answering for a whole activity is not a claim about a recipe's inputs.
void refuse_dropped(OMap<OMap<Rate>>& training, const OMap<Sym>& dropped, const std::unordered_set<Sym>& pinned);
// `training` with a computed rate wherever a recipe describes the method.
//
// **`defaults < scraped < computed < modelled < overrides`, and the middle
// step used to run the other way.** A recipe now outranks a money-making
// guide, which is the same layering `dps_bridge` and `gathering.py` already
// used: where this project can compute an answer for the method in front of
// it, that answer beats a figure someone published about their own account.
//
// The superseded argument is worth keeping, because it is the tempting one
// and it is half right. It ran: a recipe and a guide do not measure the same
// thing, since the guide assumes you bought the silver bar where this charges
// you six minutes for mining it - so where materials were free the two agreed
// (a median 1.38x, six comparable methods spanning x0.68 to x2.73) and where
// they were not this sat below by a mile (26 methods, x0.0043 to x2.73). All
// of that is still true. What it got wrong is which number a *chunk account*
// wants: the guide's shopping trip is the thing a chunk map most often cannot
// make, so being "below the guide" is the model being right about this map
// rather than the model being pessimistic. **A guide is evidence about the
// action; a recipe is evidence about the action plus the map**, and the
// second is what an estimate here is for.
//
// Three guards keep the flip from reaching further than that:
//
// - **`REPLACEABLE` is a whitelist**, so this overwrites the floor and the
//   scrape's two join tiers and nothing else. `gathering.py`'s `modelled`
//   rate still wins, because a success curve really does measure the same
//   thing as a guide and is the better-informed of the two.
// - **A hand pin outranks everything**, as it does everywhere else - `pinned`
//   is the set of task names `heuristics/overrides.json` speaks about.
// - **An ambiguous join may fill the floor but may not replace the scrape**,
//   which is `_ambiguous` and is the guard the flip actually needed.
//
// **A fourth guard used to sit here and is gone: a computed rate below
// `DEFAULT_XP_PER_HOUR` was skipped.** The argument was that a sub-floor
// number says the model is missing something far more often than it says the
// method is glacial, and it had a real case - Supercompost at 173 xp/hr, the
// one Farming method the recipes reached, pricing Farming 1 -> 99 at 75,353
// hours. What retired it is that the surrounding models caught up. The band
// walk takes a running *maximum*, so a slow method decides a climb only where
// it is the only one, and Tithe Farm now covers Farming from level 34 -
// bounding Supercompost to the stretch below it, 236.4h rather than 75,353h.
// Keeping the guard was costing the distinction it existed to protect:
// a method slower than the stand-in for "unpriced" was being filed *as*
// unpriced. Measured over both cached maps, removing it priced 218 more
// methods, moved 37 off a guide, and changed one climb by 5.5h.
//
// That last one is this module's own headline contract catching up with it.
// The join is exact *on `Output`* - and where upstream offers several ways to
// make one thing, one recipe reaches all of them: `Craft a ~|nature rune|~`
// and `Craft a ~|nature rune|~ with guardian essence` share an `Output` and
// are the altar loop and a minigame. Measured on the reference export that is
// **32 outputs covering 71 tasks**, almost all of them Runecraft's Guardians
// of the Rift variants and Smithing's `with superheat item` ones.
//
// While the scrape won this was invisible, which is why it survived: the
// altar's recipe was written over a Guardians of the Rift task and then
// discarded. Replacing the scrape made it load-bearing, and it cost Runecraft
// its whole measured climb - the uber map went **271.4h to 474.9h**, because
// a 16,728/hr altar recipe displaced `wiki:gotr`'s 25,000/40,000/50,000
// bands. So a recipe that cannot say *which* of several tasks it describes is
// not evidence against a rate that names one, and the scrape keeps the
// method. Filling a floor is still allowed, because there the alternative is
// nothing at all.
//
// Nothing is removed. A method this could not price keeps what it had, so the
// result is never worse-informed than the input.
void apply(OMap<OMap<Rate>>& training, const std::vector<ActionRate>& computed, const std::unordered_set<Sym>& pinned);

}  // namespace chunksim::costing
