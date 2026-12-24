// How fast a skill goes, and why.
//
// **The climb is walked in bands, not priced at one rate.** `estimate.py` used to
// take the fastest method open at the player's *current* level and apply it to the
// whole climb to 99; when nothing open at that level had a scraped rate the climb
// was priced at `DEFAULT_XP_PER_HOUR`, which is how Herblore 1-99 came out at
// 13,034 hours on a map that knew eighteen real Herblore rates. A player does not
// train at one rate: they level into better methods, and the same climb walked
// band by band is 100 hours.
//
// Split out of `estimate.py` because "how fast does this skill go" is a
// self-contained question that two other modules already wanted independently -
// and because `estimate.py` was the largest module in `costing/`.
//
// Pure, and a pure function of `(Derived, ChunkInfo, Heuristics, skill, levels)`:
// no disk, no network, no module-level mutable state. The one ordering subtlety is
// in `training_hours` - see the tie-break there, which exists so `--jobs` cannot
// change the *labels* either.
#pragma once
#include "costing/heuristics.hpp"
#include "costing/levels.hpp"

namespace chunksim::costing {

// One way of training a skill, and what it would cost per hour.
struct TrainingOption {
  std::string method;
  std::optional<int> level;
  double xp_per_hour = 0;
  // Where the rate came from - `exact`, `contained`, or `default` for the
  // floor. A `default` option is not evidence of anything; it is the absence
  // of evidence, priced conservatively.
  Sym match = kNoSym;
  // Seconds of gathering per XP, for the materials this method consumes
  // that the published rate assumes to hand. `0.0` means either that it
  // consumes nothing or that no recipe describes it - see
  // `effective_xp_per_hour`.
  double material_seconds_per_xp = 0;
  // Experience in **this same skill** earned while gathering what the
  // method consumes, per experience the method itself pays. Zero is the
  // common case - a log chopped for a bow pays Woodcutting, which does
  // nothing for a Fletching climb. See `effective_xp_per_hour`.
  double material_xp_per_xp = 0;
  // Which rate source won this option, as `Rate.source` spells it. Carried
  // so a caller can prefer a *particular* method over a faster one -
  // `estimate.py` does exactly that for Tithe Farm, which loses on hours
  // and wins on calendar - and serialised so the GUI can tell a
  // `recipe_rates.RECIPE_SOURCE` row from every other kind: only those have
  // a real `Recipe` behind them for `training.trace_option` to walk.
  Sym source = intern("");
  // The override path behind `xp_per_hour`, or `""` where the file
  // describes nothing that would move it. **Set here rather than worked
  // out later**: `method` is `activity_name(name)`, a display string, where
  // the config key is the challenge's own name - so the one thing a reader
  // needs cannot be recovered from what is carried alongside it.
  std::string knob;
  // The raw, markup-bearing challenge key (`"Cut a ~|ruby|~"`), where this
  // option came from one - `""` for a computed method with no challenge to
  // join (combat, Prayer's bury rate, GOTR). **The same `name` `knob` is
  // built from** (`f"training/{name}/{skill}"`), carried separately because
  // `option.method` is `activity_name(name)`, a display string with markup
  // stripped - not guaranteed to round-trip back to the key
  // `recipe_rates.recipe_for_task` needs. Exists for `trace_option`'s
  // caller to identify a method unambiguously; nothing here reads it back.
  Sym task = intern("");
  // The rate including the time to obtain what the method consumes,
  // **and the experience obtaining it pays**.
  //
  // **What the climb is ranked and priced on**, where `xp_per_hour` is what
  // a guide publishes. The two differ because a published rate is quoted
  // with the materials to hand - "299,000 an hour at anglerfish" describes
  // the range, not the trip before it - and on a chunk map the trip is
  // often the whole cost. Ranking on the published figure picked xerician
  // robes for Crafting at 167,200/hr on a map where one fabric takes 95
  // seconds to obtain and a robe needs four: 831/hr once the fabric is
  // counted, and a method no player would touch.
  //
  // Added as seconds per XP rather than as a ratio so the two halves
  // compose exactly: `3600 / (processing + gathering)`.
  //
  // **Gathering can pay the same skill, and charging its time without
  // crediting its experience is the same error in reverse.** Sorting a
  // salvage pays 95 Sailing and costs 34 seconds of *salvaging*, which
  // itself pays 200 Sailing - so the pair is 295 experience for 36
  // seconds, not 95. `material_xp_per_xp` is that credit, per experience
  // the method itself pays, and it is only ever the *same* skill: chopping
  // a log for a bow pays Woodcutting, which does nothing for a Fletching
  // climb and is not counted here.
  double effective_xp_per_hour() const;
};
// Every reachable primary method for `skill` that has a *real* rate.
//
// **What `training_bands` builds the climb out of**, and what the tooltip
// falls back to when a climb has no bands worth showing: the methods a reader
// could correct.
//
// Sorted fastest first. Only methods with a real rate: a list of level-1
// options all sitting at the floor would say "here are your alternatives"
// and mean "there are none".
//
// Only methods with a real rate: a list of level-1 options all sitting at the
// floor would say "here are your alternatives" and mean "there are none".
std::vector<TrainingOption> training_options(const Derived& derived, const ChunkInfo& info, const Heuristics& heuristics,
                                             Sym skill);
// Tasks whose scraped rate a computed method supersedes.
//
// **A guide figure is one number and a model is a curve, and where both
// describe the same task the curve wins.** That is the argument
// `gathering.apply` already makes for the node walk - "a success curve and a
// training guide measure the same thing, and the curve is evaluated at *this*
// map's level with *this* map's best axe where the guide is somebody else's
// account" - and until this existed it stopped at the node walk. A
// `ComputedMethod` was *added* to the scraped list instead, so the flat figure
// stayed in and won wherever the curve happened to be below it, which is
// precisely the low-level stretch the curve exists to correct.
//
// Measured on the every-rollable-chunk map, five tasks were being priced by
// the guide over part of their range despite having a model:
//
//     Underwater Thieving  84,560 flat against 1,005 at level 1 - eight of
//                          eleven points, and 84x out at the bottom
//     Tempoross            62,000 flat, which is the *level 70* figure, from
//                          level 35 where the table says 30,000
//     Mine iron ore        45,000 flat from level 20, off a guide row whose
//                          own title says "below level 60"
//     Track a herbiboar    137,000 flat against a curve the module was
//                          written because the flat number is wrong
//     Pyramid Plunder 7-8  benign, inside the model's own residual
//
// **A hand pin still beats both**, which is why this needs `Heuristics.pinned`
// rather than reading the source string: an override lands in `training`
// looking exactly like the guide row it replaced, and `overrides.json` is the
// top of the layering by design.
//
// Keyed on the `knob`, because that is already the task-and-skill a method
// would be corrected through and so is the only handle that cannot drift from
// the name the file uses.
std::unordered_set<std::string> modelled_tasks(const Heuristics& heuristics, Sym skill);

// One stretch of a climb, trained by one method at one rate.
struct TrainingBand {
  int level_from = 1, level_to = 1;
  std::int64_t xp = 0;
  double xp_per_hour = 0;
  std::string method;
  // `exact`, `contained`, or `default` for the floor. Carried per band
  // rather than per skill because a climb can be part measured and part
  // guessed, and which part is which is the first thing a reader asks.
  Sym match = kNoSym;
  // What a guide publishes for this method, where `xp_per_hour` is that
  // figure *plus* the time to obtain what the method consumes. Equal when
  // the method consumes nothing, or when no recipe describes it. Carried so
  // a reader can see why a 290,000/hr shark reads as 148,000 - see
  // `TrainingOption.effective_xp_per_hour`.
  double published_xp_per_hour = 0;
  // The override path behind this band's rate - see `TrainingOption.knob`.
  std::string knob;
  // The share of this band's hours spent gathering, not performing.
  double material_hours() const;
  double hours() const { return xp_per_hour > 0 ? static_cast<double>(xp) / xp_per_hour : 0.0; }
};
// The climb from `start_xp` to `target_level`, split where the rate changes.
//
// **Walked on the XP axis rather than the level axis**, which is what makes
// the arithmetic exact and the quest grant free: `start_xp` is a total, so a
// quest reward is added to it and the bands below it simply vanish - there is
// no separate level adjustment to keep in step.
//
// The method available at a level is a **running maximum**: a method open at
// 54 is still open at 90, so the rate can only rise as the climb goes on, and
// a band boundary is a level where it does. That monotonicity is why **the
// floor can only ever be the first band** - which is the whole of "the floor
// stays visible". It is a named stretch carrying its own XP and hours, not a
// number averaged into the total where nobody can see it.
//
// Because `xp_for_level` is exact integers and the bands telescope,
// `sum(band.xp)` is exactly the XP between the two ends and
// `sum(band.hours)` is exactly `xp / blended_rate`.
//
// **The tie-break is load-bearing.** Two methods at the same level and the
// same rate must label their band identically in every worker process, or
// `--jobs` changes the text while leaving the number alone - which is worse
// than changing both, because nothing would catch it. Hence the sort on
// `(level, -rate, method)`.
std::vector<TrainingBand> training_bands(const std::vector<TrainingOption>& options, std::int64_t start_xp, int target_level,
                                         double floor = kDefaultXpPerHour);

// Quest XP you may spend on one of several skills, left unspent.
//
// `skills` empty means "any skill". `count` is how many separate lamps of
// `xp` the quest pays - Dragon Slayer II hands out four of 25,000.
//
// **Deliberately not allocated.** Spending a lamp well is an optimisation
// (put it where it saves the most hours), and this module does not optimise;
// guessing would quietly reduce the estimate on the strength of a choice
// nobody made. They are reported instead, so the reader can see there is
// experience on the table.
struct LampGrant {
  std::string quest;
  std::vector<std::string> skills;
  std::int64_t xp = 0, count = 1;
};
// XP from quests this map can finish, by skill, plus the unspent lamps.
//
// **Exactly the quests the `quests` bucket is already charging you for**, and
// that is the invariant that makes double counting impossible. The set walked
// here is `other_tasks`' `active` groups - post-completions, post-superseded,
// post-backlog - which is the same set `estimate._quest_tasks` prices the
// hours of. A quest already done is not in it, so its reward cannot be granted
// twice; a quest that cannot be reached is not in it either.
//
// **Completability needs no graph walk.** `XpReward` sits on exactly the 209
// `… Complete the quest` terminals and nowhere else, and challenge validity is
// transitive through `Tasks` - so the terminal being active *is* "every step
// is reachable and it is not already done".
//
// The time and the experience live in different buckets on purpose: the
// quest's hours are the quests bucket's, its XP is the skilling bucket's. Note
// the deliberate asymmetry that follows - hours are prorated by how many steps
// are left, XP is not, because the game pays the reward on completion.
std::pair<OMap<std::int64_t>, std::vector<LampGrant>> quest_xp_grants(const Derived& derived, const ChunkInfo& info);

}  // namespace chunksim::costing
