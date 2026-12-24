// Group the non-skill task categories: Quest, Diary and Extra ("Other").
//
// These three work nothing like the skill categories `active_tasks.py` handles,
// which is why they get their own module. `calcCurrentChallenges2` **excludes**
// `Extra`/`Quest`/`Diary`/`BiS` from its per-skill loop outright
// (worker.js:8390), so there is no single highest-level winner to compute:
// upstream's panel renders *every* valid challenge in the category that isn't
// completed or backlogged (index.js:6702/6744/6767), grouped for display.
//
// Two details of that guard matter, and both were wrong here before:
//
// - It tests `completedChallenges` **alone** (index.js:6745), so a task merely
//   ticked this chunk still renders in the active list, just with its checkbox
//   set (index.js:6663). A terminal has no checkbox, so this module
//   **deliberately diverges**: a ticked task is reported as *completed*, sorted
//   to the front of its group and of the category, and marked
//   `challenges.CURRENT_CHUNK_SUFFIX` - the same treatment `bis.py` gives its own
//   current-chunk acquisitions. `CategoryTasks.current_chunk` names them, so the
//   panel's own count is still recoverable as `active_total + len(current_chunk)`
//   and the opt-in oracle test compares against that.
// - Completions are reported whether or not the challenge is still valid, the
//   same rule `active_tasks.py` follows: a requirement added by a later game
//   update must not erase the fact that the task was done.
//
// `Quest` gets two extra passes, both about the same fact - a quest is a step
// chain, so progress at one point settles everything before it:
//
// - `_implied_completions` closes the *recorded* completions transitively.
//   Ticking a quest off stores only `~|X|~ Complete the quest`, so every
//   prerequisite it reaches counts as done too.
// - `_superseded` is a port of upstream's `markSubTasks(..., false)`
//   (worker.js:485, called at :1486 for every fully-valid challenge). Being
//   able to *reach* a step means its prerequisites are behind you whether or
//   not anything recorded them; upstream writes `false` into the step's valid
//   value and the panel's `&& globalValids['Quest'][challenge]` guard hides it.
//   Only the furthest reachable step of a quest shows. It is kept as a set here
//   rather than written into `ChallengeResult.valid`, whose values mean
//   "requirements met" everywhere else and which `unlock.py`/`simulate.py` diff.
//   `[+]` families expand to **every** member (worker.js:498/512): `~|Shield of
//   Arrav|~ 3` needs `ShieldOfArrav2Final[+]`, the last step of either route,
//   and reaching it means whichever route you took is done - upstream cannot
//   tell which either. Note the family key is
//   `name.split('[+]x')[0].replace('[+]','') + '[+]'`: an existing `[+]` comes
//   *off* before one is appended, or `X[+]` looks up as `X[+][+]` and silently
//   finds nothing. Both passes are guarded on a matching `BaseQuest`.
//
// Together those two took `Quest` active from 94 to 7 to 0 on the real map, and
// 0 is right: only 13 quests are fully reachable there, and all 13 are done.
//
// `Diary` gets `_implied_completions` too, but seeded from a **tier completion
// only** (`_implies_from` - the challenges carrying a `Reward`, whose `Tasks`
// list every task in that tier). Real data had ten of Morytania Easy's eleven
// tasks marked individually plus the tier itself, leaving `Task 8` looking
// outstanding. An ordinary diary task implies nothing, its `Tasks` being
// ordinary requirements rather than a roster.
//
// Grouping mirrors the panel's own: `Quest` by `BaseQuest`; `Diary` by the
// diary and tier encoded in the name (`~|Morytania Diary#Elite|~ Task 5` ->
// *Morytania Diary - Elite*); `Extra` by its `Label` field, whose values are
// exactly the user-facing groups - `Collection Log`, `Permanent Unlockables`,
// `Untracked Uniques`, plus `Fill POH`/`Fill Stashes`/`BIS Skilling`/
// `Stuffables` when their rules are on. Which labels appear is already handled
// upstream of here: `challenges._category_gate_met` drops a challenge whose
// `Category` names a rule that is off.
//
// `Extra` is the export's own key and stays the key in `--export-json`;
// **`Other` is the display name** (`display_name`), and `chunksim tasks` accepts
// either.
#pragma once
#include "derive/active_tasks.hpp"

namespace chunksim {

struct TaskGroup {
  std::string name;
  std::vector<Sym> active, completed;
};
struct CategoryTasks {
  Sym category = kNoSym;
  std::vector<TaskGroup> groups;
  std::size_t active_total = 0, completed_total = 0;
  std::vector<Sym> current_chunk;
};
using OtherTasks = std::vector<CategoryTasks>;  // Diary, Quest, Extra

std::string_view display_name(std::string_view category);
// `challenge` may be null: a finished task the export no longer defines.
std::string group_of(std::string_view category, Sym name, const Challenge* challenge);
std::string task_text(Sym name, const Challenge* challenge);

OtherTasks classify_other_tasks(const ChunkInfo& info, const Nested& valid, const Dict& completed_challenges,
                                const Dict& checked_challenges, const Dict& backlog);

}  // namespace chunksim
