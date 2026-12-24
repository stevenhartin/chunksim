// Which training methods this project can price, and what priced them.
//
// **The estimator's own answer to "how much of this is modelled".** Every other
// module here computes a *rate*; this one computes what the rates are made of, so
// `chunksim training` and the GUI's methods overlay can show it and a reader can
// tell a method that is slow from one nothing has reached.
//
// ### The statuses, and why three of them are separated rather than lumped
//
//     modelled       this project computed it - a curve, a recipe, a counted mechanic
//     pinned         a hand correction in `overrides.json`, which outranks all of it
//     published      somebody's figure, joined by name
//     guess          a number chosen so there is one (`costing/rumours.py`, `stated`)
//     unpriced       nothing reached it; the 1,000/hr floor is what estimate uses
//     refused        nothing quoted it *on purpose*, and the row says whose call
//     unreachable    *this map* cannot do it, which is ordinary
//     uncompletable  *no* map can do it, which is a finding rather than a state
//
// **`refused` is `unpriced` with a reason, and separating them is the point.**
// Several models decline a method by name - Woodcutting's swaying tree is one
// object worth one experience, an impling is a wandering spawn nothing publishes
// a rate for, `costing/disclaimed.py` carries a page that disclaims itself. Each
// of those refusals was made *so that* the method would not be quoted a number,
// and every one of them then read as `unpriced` - the one word that means
// "somebody should go and close this". The two are opposite claims and the
// report now says which: **`unpriced` is a gap and `refused` is a decision**,
// with the deciding module's own sentence printed beside the row
// (`Heuristics.refused`).
//
// **It renames only what would otherwise be `unpriced`**, which is what keeps it
// honest and is the difference from `one-off`. A decoration has an arithmetic
// rate and is exempt anyway, so `one_off` is checked ahead of every priced tier;
// a refusal has no rate by construction, so it is checked last - and the day
// somebody finds the missing mechanic, the model wins and the refusal goes quiet
// without anything having to be edited. That is exactly what
// `costing/disclaimed.py` promises about its own entry.
//
// `guess` is separated from `modelled` because it is the one that should shrink
// and the one a reader most needs warning about: it looks exactly like a rate
// and is an admission. `pinned` is separated from `published` for the opposite
// reason - `overrides.json` is the top of the layering by design, so a pin is
// not a gap.
//
// **`uncompletable` and `unreachable` are the same test asked of different
// worlds, and only one of them is news.** A method a particular map cannot do is
// the ordinary condition of a chunk map. A method the *ceiling* cannot do -
// every rollable chunk unlocked - is a statement that no player could ever
// perform it, which is either a fact about the game or a defect here, and the
// report says which by naming the blocker (`MethodStatus.blocker`). See
// `blocker_for`: measured against the ceiling the 307 split into 134 wanting an
// item nothing provides (Leagues rewards, `Vorkath's stuffed head`), 108 behind
// a quest the ceiling cannot finish, 18 wanting an object, 13 in a chunk or
// section the roll set does not cover, and 34 with no stated requirement at all
// - and it is that last group, plus anything unexpected in the others, that is
// worth chasing.
//
// **Separating them from the priced statuses is the correction that mattered.**
// Every computed layer walks the derivation's `valid` set, so a challenge
// outside it is never offered to any of them and keeps whatever the raw scrape
// left in `Heuristics.training`. Reported as `published` that reads "somebody's
// guide decides this method", when the truth is "upstream's own gates put it out
// of reach and nothing here was ever asked". Measured against the ceiling -
// every rollable chunk, a real map's rules - **all 47 of the export's remaining
// `published` rows were this**, and not one reachable method anywhere was on a
// published figure. The distinction matters because the two are different work:
// a published row is a modelling gap, an unreachable one is a fact about the
// game (`Ancient brew` wants nihil dust, `Guthix rest` wants a quest the ceiling
// cannot finish).
//
// **`match` decides the status and `pinned` overrides it**, which is the same
// reading `training._modelled_tasks` takes: an override lands in `training`
// looking exactly like the guide row it replaced, so the *only* way to tell is
// `Heuristics.pinned`.
//
// ### What "unpriced" means depends on which question was asked
//
// Over one map it means "this map cannot price it" - the materials may be
// unreachable, or the model's own gate may not be held. Over the whole export
// (`chunksim training` with no map) it means "no map could", which is the useful
// form for deciding what to model next.
//
// Pure: takes a derivation and a priced `Heuristics` and returns rows.
#pragma once
#include "costing/gathering.hpp"
#include "costing/training.hpp"
#include "derive/pipeline.hpp"

namespace chunksim::costing {

namespace oneoff {
// `{task: why}` for every challenge exempt from being priced.
const OMap<const char*>& reasons();
// Why this one is, or `""` for a challenge that is not.
std::string reason(Sym task);
}  // namespace oneoff

namespace coverage {

// The statuses, worst first: the order rows are listed in.
enum class Status : std::uint8_t { Uncompletable, Unreachable, OneOff, Refused, Unpriced, Guess, Published, Pinned, Modelled };
// The statuses, least actionable first - so a table printing them reversed
// reads best-to-worst and ends on the three that are not the model's fault.
//
// `one-off` sits beside the two absent statuses rather than near `unpriced`
// for the same reason they do: it is a statement about the *challenge*, not
// about how well this project priced it. See `costing/oneoff.py`.
inline constexpr const char* kStatuses[] = {"uncompletable", "unreachable", "one-off", "refused", "unpriced",
                                            "guess",         "published",   "pinned",  "modelled"};
// What `blocker_for` can say, and the order it tries them in - most specific
// first, since a challenge behind a quest usually also lists the items that
// quest would hand over.
inline constexpr const char* kBlockers[] = {"rule",   "superseded", "task",     "item",
                                            "object", "npc",        "location", "unstated"};
// `active_tasks.DISPLAY_SKILLS`, sorted.
const std::vector<Sym>& skills();

struct StatusOf {
  bool pinned = false, reachable = true;
  Status absent = Status::Unreachable;
  bool one_off = false, refused = false;
};
// Which of `STATUSES` a rate belongs to.
//
// **`reachable` is checked first and overrules everything**, including a
// pin: no layer was asked about a challenge outside the derivation's `valid`
// set, so whatever sits in `Heuristics.training` for it is a leftover rather
// than a decision. See the module docstring for what reporting those as
// `published` was saying.
//
// **`one_off` is checked second**, ahead of every priced tier: a decoration
// a map cannot reach is still first of all unreachable, but one it *can*
// reach is exempt from being priced at all rather than priced badly. See
// `costing/oneoff.py`.
//
// **`refused` is checked last**, and only ever renames `unpriced`: a model
// that declined to quote a number has not thereby claimed a number somebody
// else computed is wrong. See the module docstring.
Status status_of(std::string_view match, const StatusOf& in = {});

// One primary training method and what priced it.
struct MethodStatus {
  Sym task = kNoSym, skill = kNoSym;
  // The level it opens at, per the export. `None` where the export says
  // nothing, which is rare and is not the same as level 1.
  std::optional<std::int64_t> level;
  // The headline rate, before what the method consumes is charged.
  double xp_per_hour = 0;
  std::string match, source;
  Status status = Status::Unpriced;
  std::string knob, blocker, blocked_by;
};

// What a derived world can provide, for explaining what it cannot do.
//
// Assembled once per report from a `Derived` - see `from_derived` - because
// `blocker_for` is asked about every primary challenge and each answer is a
// few set lookups.
struct Reachability {
  Reachability(const Derived& derived, const MapState& state);
  // Whether the world provides `name`, expanding a `[+]` family.
  //
  // **One member is enough**, which is upstream's own reading and the
  // derivation's - see `derive/challenges._compile_items`. A family with
  // no table is not satisfiable by anything, so it stays a blocker.
  bool has_item(std::string_view name) const;

  const Derived& derived;
  std::unordered_set<Sym> tasks, rules_off;
  // `Name[+]` -> its members, off the export's own family tables.
  //
  // **Without this a family reads as a missing item, and the name it
  // reports does not exist.** `Offer a ~|blessed bone shards|~ at the
  // libation bowl` asks for `Blessed wine[+]`, which the export defines as
  // `Jug of blessed wine` and `Jug of blessed sunfire wine` - and stripping
  // the marker asked the world for a bare "Blessed wine", which is not an
  // item anywhere and never could be. The derivation expands the family
  // (`derive/challenges._compile_items`); this is the *report*, and it was
  // naming a thing that does not exist as the reason.
  gathering::Families families;
};
// `(kind, what)` for why a world cannot do `challenge`.
//
// **Upstream's own requirement branches, in order, most decisive first.** A
// rule the player turned off is checked before anything, because upstream
// gates a whole family by naming the rule in its `Category` and the family's
// items are then beside the point - `Make a ~|rune felling axe|~ (alt)` is
// behind `Secondary Primary`, not behind its anvil. A missing `Tasks` entry
// comes next for the same reason: a quest-gated challenge routinely lists
// the items that quest hands over, so reporting the item would name a
// symptom.
//
// `unstated` is the one worth chasing: the challenge asks for nothing this
// can see and is still invalid, so it is a `Category` upstream applies for
// reasons not in `rules`, an unported pass, or a defect here.
std::pair<const char*, std::string> blocker_for(const Dict& challenge, const Reachability& reach);

// One skill's primary methods, worst first.
std::vector<MethodStatus> statuses_for(const ChunkInfo& info, const Heuristics& heuristics, Sym skill, const Dict& reachable,
                                       bool only_reachable, Status absent, const Reachability& reach);
// The best method for a skill at the level the map is at.
std::optional<TrainingOption> best_method(const Derived& derived, const ChunkInfo& info, const Heuristics& heuristics,
                                          const SkillLevels& levels, Sym skill);

}  // namespace coverage
}  // namespace chunksim::costing
