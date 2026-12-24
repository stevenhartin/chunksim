// Slayer's XP rate, which is a distribution rather than a method you pick.
//
// Every other skill has a fastest training method you choose and stick to, so
// its rate is a lookup (`heuristics.xp_per_hour`). Slayer's is whatever your
// master assigns: a weighted mixture of tasks, each with its own kill rate and
// its own XP per kill. `bis.py` and `boosts.py` are the precedent for a module
// shaped around one skill's peculiarity.
//
// **The rate, per master.** For each assignable task `t` with weight `w`::
//
//     P(t) = w / sum(weights)
//     XP(t) = mean_count(t) * xp_per_kill(t)
//     T(t)  = mean_count(t) / kills_per_hour(t)
//
//     master xp/hr = sum(P(t) * XP(t)) / sum(P(t) * T(t))
//
// That last line is a **time-weighted** mean, not a plain weighted mean of the
// per-task rates. The two differ whenever tasks take different lengths of time,
// which they always do: a plain mean counts a 20-minute task and a two-hour task
// equally, when in reality you spend six times as long inside the second and
// your average rate is dragged towards it. Same inputs, one extra denominator,
// and it is the version that survives someone checking it.
//
// **Where the three inputs come from.** Weights are in the *export*
// (`slayerMasterTasks`), so they are never scraped and never duplicated into the
// config - the export and the config cannot disagree about them. Assignment
// sizes come from KodakKid3's Task Lengths tab where it has the master (it is
// also the only source for the *extended* sizes) and the wiki's
// `<Master>/Slayer assignments` tables for the six masters that tab omits. XP
// per kill and kills per hour come from the same spreadsheet's Mob Data tab, the
// only source found for slayer kill rates - **kills per hour only until a
// better one exists.** `task_kills_per_hour` prefers a real `dps_bridge`
// simulation (`Rate.source == "dps"`, so this map's own gear and levels) over
// the spreadsheet's figure whenever `task_monsters` names a reachable candidate
// one was computed for, taking the fastest where a task covers several (`Hydras`
// answers to both `Hydra` and `Alchemical Hydra`, and a player clearing the task
// kills whichever is quicker). The spreadsheet's number is a *ceiling on
// plausibility* for the model to be checked against, not the figure spent once a
// model exists - the ordering `estimate.py`'s own docstring states for the item
// walk (`defaults < scraped < computed < modelled`) applies here too, and this
// is the one place in this module it had not yet been applied. `xp_per_kill` is
// untouched: it is a fixed game constant no amount of gear moves, so there is
// nothing for a model to supersede it with.
//
// **Sizes are per master, and flattening them is a trap.** Duradel assigns
// 130-200 abyssal demons where Krystilia assigns 75-125, and the sheet even
// spells the row differently for each (`Abyssal Demon` against
// `Abyssal Demons`), so a per-task table keeps both spellings and hands every
// master whichever looks closest. Read `heuristics.SlayerTask` on the shape,
// and its `count` rather than `mean_count` - that is what applies the
// Extended-unlock flag.
//
// **Two very different reasons a task drops out, and they must not be
// confused.** `_is_offered` applies the *game's* requirements - `Level`,
// `CombatLevel`, `Skills`, and `Tasks` in whatever category each names. A task
// failing those is never assigned, so it costs nothing: it never comes up.
// `_is_reachable` applies this project's artificial one - `Chunks`, the
// export's location gate, with a monster-name heuristic only where an entry
// carries none. A task failing *that* was offered, and you have to **pay to
// skip it**.
//
// That distinction is the whole of the points economy. `MasterRate.skip_rate`
// is the share of offered weight you must cancel, and `points_delta` is what a
// master is worth per assignment once you net the skips off::
//
//     points_delta = (1 - skip_rate) * points_per_task - skip_rate * skip_cost
//
// Two thirds doable at 10 points a task against 30 a skip is `-3.3` - the
// master *costs* points to train at, however good the XP looks, and that
// decides where you go as much as the rate does. Point values are the wiki's
// published figures (`heuristics.SLAYER_POINTS`), lifted by
// `heuristics.streak_factor` so the milestone bonuses are in the average rather
// than in a footnote - 1.775x on the standard table, which takes Krystilia from
// 25 a task to 44.4. The skip cost is the flat 30, not the far larger `block`
// cost tabulated beside it, blocking being permanent and a different decision,
// and cancelling does not break the streak - Turael-skipping is what does.
//
// The surviving weights are then renormalised, and *that flatters a sparse
// map*: a blocked task is still assigned and still eats the time you spend
// cancelling it. `coverage` is what survived, of what was offered.
//
// **A negative `points_delta` is a countdown, not a tax**, which is the half of
// that economy the rate cannot express. Points do not go below zero: a balance
// falling every assignment reaches the point where the next unreachable task
// can be neither done nor cancelled, and Slayer simply stops. Upstream has a
// name for that state - `chunkinfo.slayerLocked`, which `pipeline.py` now
// reads - and this is the model of walking into it. `MasterRate.blocked` says a
// master will, `best_master` passes over one that does, and `tasks_before_skip`
// is how much runway there is first: **five assignments pay no points at all**,
// so the first cancel is unaffordable long after the per-task average says it
// is paid for.
//
// **The way out is not more points.** Turael and Spria hand out a fresh
// assignment for the asking, so a task you cannot finish costs a walk rather
// than 30 points - `heuristics.RESET_MASTERS`, and `reset_available` is a fact
// about the *map* rather than about the master under consideration. Two
// consequences, and the second is a defect this closed: any master is
// unblockable while one of the two is reachable; and the two are themselves
// never blocked, where paying nothing per task previously read as "can never
// afford to cancel" and gave **Spria, the only reachable master on the second
// map, a
// points balance of -4.0 an assignment**. She charges nothing to cancel, so it
// is 0.0. No hourly rate moves on either cached map, and `best_master` picks
// the same master on both - what changes is that a map with one Turael-type
// master no longer reads as slowly bleeding points it never had.
//
// **Tasks with no rate data are folded in, not dropped.** They are the
// low-level ones nobody has bothered to measure, and excluding them from a
// master's mixture silently reweights the rest in that master's favour -
// Vannaka reached 23% of his list with 24% of it unmeasured and came out
// *fastest*, which is backwards. They now enter at
// `heuristics.DEFAULT_SLAYER_XP_PER_HOUR` for the master's own typical
// assignment length, which moved Vannaka from 57,675 xp/hr to 32,176 and made
// Krystilia - who has no gaps at all - the pick.
//
// **The spreadsheet has no stability contract.** It is a community document that
// gets restructured between versions, so columns are read by *header name* and a
// missing header raises rather than defaulting to zero. A renamed column should
// produce "slayer data unavailable", never a plausible wrong answer.
#pragma once
#include "costing/levels.hpp"

namespace chunksim::costing::slayer {

// One assignable task, priced.
// Every singular a word might be: `jellies` is one of `jelly`, `jellie`, `jelli`.
std::unordered_set<std::string> stems(const std::string& word);

struct TaskRate {
  Sym task = kNoSym;
  double weight = 0, mean_count = 0, xp_per_kill = 0, kills_per_hour = 0;
  // True when no rate was found and the poor default stood in.
  bool defaulted = false;
  // Total XP for one assignment of this task.
  double xp() const { return mean_count * xp_per_kill; }
  // How long one assignment of this task takes.
  double hours() const { return kills_per_hour > 0 ? mean_count / kills_per_hour : 0.0; }
};

// One master's expected XP per hour, and what it was computed from.
struct MasterRate {
  Sym master = kNoSym;
  double xp_per_hour = 0;
  std::vector<TaskRate> tasks;
  // Fraction of the master's total assignment weight that survived the
  // accessibility filter. Low means the number is optimistic - read the
  // module docstring before quoting it.
  double coverage = 0;
  // Fraction of the total weight that had no rate data and was folded in
  // at `DEFAULT_SLAYER_XP_PER_HOUR` instead. Orthogonal to `coverage`:
  // that says how much of the list you can be assigned, this says how much
  // of it is a guess. The two call for opposite responses - one is a fact
  // about the map, the other a hole in the config - and reading a hole as
  // a fact is how "27% reachable" got quoted for a master whose tasks were
  // nearly all reachable.
  double unpriced = 0;
  // Fraction of the master's whole list they will actually offer you, the
  // rest being level- or quest-gated and so never assigned.
  double offered = 0;
  // Fraction of what *is* offered that has to be cancelled, because the
  // monsters are somewhere this map cannot reach. **This is the one that
  // costs points**, and it is a different thing entirely from a task the
  // master never offers: that one never comes up, this one is handed to
  // you and thrown away.
  double skip_rate = 0;
  double points_per_task = 0;
  double skip_cost = 0;
  // Net slayer points per assignment: what you earn on the tasks you can
  // do, less what you pay cancelling the ones you cannot. Negative means
  // the master costs you points to train at, however good the XP looks -
  // two thirds doable at 10 a task against 30 a skip is `-3.3`.
  double points_delta = 0;
  // Whether a *reachable* master will reassign for the asking, so a task
  // this map cannot do can always be got rid of. Turael and Spria are the
  // only two, and this is a property of the map rather than of the master
  // - it is the same flag on every entry in one `master_rates` call.
  bool reset_available = false;
  // Assignments that must be completed before the first cancel is
  // affordable: five before points are paid at all, then enough to bank
  // the cancel cost. `None` when the master pays nothing (so it never
  // becomes affordable) or has nothing to cancel.
  std::optional<double> tasks_before_skip;
  // Whether training here ends in a task you can neither do nor skip.
  //
  // A negative `points_delta` is a balance falling by that much every
  // assignment, so it is not a tax you absorb - it is a countdown. What
  // stops it being fatal is a reset master: Turael and Spria hand out a
  // new task for the asking, so the cancel that was unaffordable becomes
  // free. Without one reachable, the map is walking into
  // `chunkinfo.slayerLocked`.
  bool blocked() const { return points_delta < 0 && !reset_available; }
  // How long one assignment takes on average, whatever it turns out to be.
  double average_hours() const;
  // This master's own name for the assignment `gate` demands.
  //
  // **The join that Konar broke.** Most masters key a task by its bare
  // name (`Hydras`) and match `gate.task` outright. Konar assigns by
  // location and keys all 93 of his by `<task> - <place>`, so the bare
  // name matched nothing and every gated monster on a Konar-only map went
  // unpriced.
  //
  // **Matched on the place too, not just the prefix.** 23 of his families
  // span up to six locations, and only the one the monster actually lives
  // in lets you fight it - being sent to `Bloodvelds - God Wars Dungeon`
  // is no help against a Meiyerditch bloodveld. Taking the prefix and
  // summing would shorten the wait for an assignment most of whose weight
  // does not qualify, which reads as a *faster* boss than it is.
  //
  // Returns `None` where the master cannot send you there at all, which is
  // an honest "no route" rather than a slower one.
  Sym key_for(const TaskGate& gate) const;  // `kNoSym` when this master sends nobody there
  // The chance a fresh assignment is `task`, over what is reachable.
  //
  // `task` is **this master's own key** - see `key_for`, which is what
  // turns a gate's bare name into one.
  double probability(Sym task) const;
  // Expected hours spent on *other* tasks before `task` comes up,
  // `None` if it can't. **Not `task`'s own completion time** - the
  // caller (`estimate._task_hours`) adds that separately, off the real
  // kill rate for whatever `task` actually gates, and counting it here
  // too would double it.
  //
  // **The bug this replaced used `average_hours`**, a blend over *every*
  // task including `task` itself, on the reasoning that `1 / P(task)`
  // assignments occur and "each costs `average_hours`, so the wait is
  // the two multiplied." That reasoning is a well-known identity - for
  // i.i.d. trials, `E[time to first success, trial included] = E[time
  // per trial, blended] / P(success)` - and it is *exactly* the total
  // `_task_hours` wants, inclusive of the successful assignment. Adding
  // the real kill rate on top of an already-inclusive wait then counted
  // the boss's own fight twice: once inside `average_hours` (at
  // whichever rate fed `task`'s own `TaskRate`, wrong regardless of
  // which one - a fast proxy monster's or the boss's own scripted
  // speed), once again in the addition. `Grotesque Guardians` behind
  // `Vannaka`'s `Gargoyles` task caught it: the ordinary Gargoyle's own
  // modelled rate (`slayer.task_kills_per_hour`) fed a plausible-looking
  // wait that was nonetheless the wrong question, since it is not what
  // gates the boss.
  //
  // **The fix excludes `task` from both the weight and the average.**
  // With P = P(task), the expected number of *other* assignments before
  // `task` comes up is `(1 - P) / P`, each costing the weighted mean of
  // every task's `hours` *except* `task`'s own. `task` never occurring
  // (`chance` is 0) is unanswerable; `task` being the only thing ever
  // assigned (no other weight to average) has no downtime to speak of,
  // and is `0.0` rather than a division by nothing.
  std::optional<double> hours_to_be_assigned(Sym task) const;
};

// The monsters that count for an assignment, in the export's order.
std::vector<Sym> task_monsters(const ChunkInfo& info, Sym task);

// The fastest monster `task` covers with a real `dps_bridge` simulation,
// or `None` if none qualifies - see `task_kills_per_hour`.
//
// `(name, kills_per_hour)` rather than the bare rate, because a caller
// explaining *why* the number moved (the knob dialog) needs to say which
// monster it moved for.
std::optional<std::pair<Sym, double>> best_modelled_candidate(const ChunkInfo& info, const Heuristics& heuristics,
                                                              Sym task, const SourceTable& reachable_monsters);

struct RateInputs {
  const SourceTable& reachable_monsters;
  const Nested& valid;
  const SkillLevels& levels;
  const Dict& unlocked;
  const Nested& reachable_sections;
  const SourceTable& reachable_masters;
  int combat_level = 126;
};
// Every reachable master's expected XP per hour, best first.
//
// **`reachable_masters` is the master's own NPC availability, and it is
// required.** Leaving it out is how this module first went wrong: it happily
// picked Duradel on a map holding none of Duradel. A master you cannot walk
// up to assigns you nothing, so a rate computed from their task table is
// fiction. Pass the unlocked NPCs (`SourceIndex.npcs`).
//
// It carried a `None` default meaning "do not filter" and that default was
// the whole hazard: an ungated call looks exactly like a gated one at the
// call site and answers with a table of masters the player cannot visit -
// which happened again, to a reader of this very docstring, long after the
// warning above was written. A fixture wanting every master now says so.
//
// A master with no priced, reachable task is returned with a rate of zero
// rather than omitted, so a caller can tell "cannot train here" from "no
// such master".
std::vector<MasterRate> master_rates(const ChunkInfo& info, const Heuristics& heuristics, const RateInputs& in);

// The fastest master that can train at all, or `None` if none can.
//
// **A master who runs you out of points is not an option, however fast.**
// `blocked` is a falling balance with no reset master to bail it out, so
// picking it quotes an hourly rate for a climb that stops partway - which
// is the state `chunkinfo.slayerLocked` records after it has happened.
// A blocked master is still *returned* by `master_rates`, because "the
// only master here will lock you" is worth being able to read; it is
// simply not chosen.
//
// Blocked masters are considered only if every master is blocked, so a map
// still gets its least-bad answer rather than nothing at all.
const MasterRate* best_master(const std::vector<MasterRate>& rates);

// Expected `SuperiorDropTable+` rolls per hour slaying for `master`.
//
// **Superiors share one drop table, so they are one source, not many.** The
// four items on it - imbued heart, eternal gem, and the dust and mist
// battlestaves - do not care which superior rolled them, and you are never
// hunting a particular superior anyway: you take the master's assignments
// and whatever supers appear, appear. Pricing an imbued heart against a
// single base monster asks the wrong question and answers it far too
// pessimistically.
//
// So the rate aggregates over everything the master can send you to::
//
//     rolls per assignment = sum over tasks t of
//         P(t) * count(t) * spawn_rate(superior of t) * table_rate(...)
//     rolls per hour = that / average hours per assignment
//
// **Per master, because you serve one master at a time.** Krystilia's
// abyssal demons, jellies and nechryaels contribute together; Duradel's
// list is a different pool entirely, and adding the two would describe
// nobody's game.
double superior_rolls_per_hour(const MasterRate& master, const ChunkInfo& info, const Heuristics& heuristics);

// Expected *superior spawns* per hour slaying for `master`.
//
// **Not the same thing as `superior_rolls_per_hour`, and confusing the two
// is easy.** A superior appears roughly 1 in 200 kills; it then rolls the
// shared drop table only 1 in 43 to 1 in 142 times depending on which
// superior it is. So Vannaka sees a superior about every 1.9 hours and one
// of the four shared items about every 163 - two orders of magnitude apart.
//
// This is the one a player recognises, so it is what gets reported; the
// other is what prices the items.
double superior_spawns_per_hour(const MasterRate& master, const ChunkInfo& info, const Heuristics& heuristics);

// The shared table's contents: item -> its share of a roll.
OMap<double> superior_table_items(const ChunkInfo& info);

// `{"Slayer": (...)}`, one band a master, from rates already computed.
//
// **The estimate never reads these and the report only ever did.**
// `estimate._skill_estimate` special-cases Slayer: where `best_master`
// returns a rate it builds the climb from that single distribution and
// ignores `training_options` entirely, and where it does not there are no
// reachable masters and `rates` is empty here too. So this changes no
// number - what it changes is that `Receive a Slayer assignment from
// ~|Nieve|~ in Tree Gnome Stronghold` stops printing **`unpriced`**, the
// one word meaning "nothing reached this", about the only skill in the
// project with a module of its own.
//
// **The provenance is the model's own self-assessment.** `MasterRate.
// unpriced` is the share of a master's list that had no rate data and was
// folded in at `DEFAULT_SLAYER_XP_PER_HOUR`; a master with none of that is
// `CONFIRMED` and a master with any of it is `INFERRED`, because a rate is
// only as good as its weakest input.
Methods methods(const std::vector<MasterRate>& rates, const ChunkInfo& info, const Nested& valid);

}  // namespace chunksim::costing::slayer
