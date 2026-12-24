// What a herb costs, when farming them is time-gated and killing is not.
//
// **Herbs are the input Herblore is made of, and neither way of getting them is
// an ordinary gathering loop.** The item walk had two routes and both were
// wrong on their own:
//
// - **Farming**, which it priced at the clicking alone - 60 seconds a patch over
//   8.8 herbs, so 6.8 seconds a herb. That is the *active* cost and says nothing
//   about the eighty minutes a herb takes to grow. You cannot do it back to back.
// - **Drops**, priced per herb, which asks "how long to get a ranarr" of a table
//   that hands out thirteen herbs without being asked which.
//
// **So this models the cycle rather than either action.** A herb run is
// `RUN_SETUP_MINUTES` to bank and gear up plus `PATCH_MINUTES` a patch, and it
// returns `farming.HERBS_PER_SEED` from each - four patches is six minutes for
// 35.2 herbs. The rest of the eighty minutes is not idle: it is spent on the
// best *active* herb source the map reaches, and the two together are what a
// player actually gets an hour.
//
// **The drops are pooled, and that is the point of them.** A monster's herb
// table is non-discriminatory - thirteen herbs, and you take what falls - so the
// question is never "how long for a ranarr" but "which source drops the most
// herbs". Pricing each herb separately asks a question the game does not pose,
// and answers it with the rarity of one line of a table nobody rolls for
// individually. `pooled_rate` sums a source's whole herb table; a herb is a herb.
//
// **A consequence worth stating: a herb costs the same whichever it is.** That
// is right for a *climb*, where you brew whatever your herbs allow, and wrong
// for a single goal that needs one ranarr. The estimate's Herblore hours are the
// first question, so that is the one this answers.
//
// Pure: the patch count and the active rate come in as arguments.
#include "costing/activities.hpp"
#include "costing/supplies.hpp"

namespace chunksim::costing::herbs {
namespace {

// Minutes a herb patch takes to grow. The gate the farming route ignored.
constexpr double kHerbCycleMinutes = 80.0;
// Minutes a run costs before the first patch - teleport to a bank, gear up.
constexpr double kRunSetupMinutes = 2.0;
// Minutes each patch costs once you are running: travel, pick, replant.
constexpr double kPatchMinutes = 1.0;
// The prefix every uncleaned herb shares, in the export and on the wiki.
constexpr const char* kGrimyPrefix = "grimy ";

// Minutes one herb run takes with `patches` patches, or 0 for none.
double run_minutes(int patches) { return patches > 0 ? kRunSetupMinutes + kPatchMinutes * patches : 0.0; }

// Herbs an hour from `patches` patches plus the best active source.
//
// One eighty-minute cycle is a run and then whatever is left of the cycle
// spent killing. With four patches: six minutes for 35.2 herbs, then
// seventy-four minutes of the active rate.
double herbs_per_hour(int patches, double active_per_hour) {
  const double run = std::min(run_minutes(patches), kHerbCycleMinutes);
  const double farmed = farming::kHerbsPerSeed * patches;
  const double killed = active_per_hour * (kHerbCycleMinutes - run) / 60.0;
  return (farmed + killed) * 60.0 / kHerbCycleMinutes;
}

// Seconds one herb costs, or `0.0` when there is no way to get any.
double seconds_per_herb(int patches, double active_per_hour) {
  const double per_hour = herbs_per_hour(patches, active_per_hour);
  return per_hour > 0 ? 3600.0 / per_hour : 0.0;
}

}  // namespace

// Every uncleaned herb among `items`, which is what the pool is over.
std::vector<Sym> herb_items(const SourceTable& items) {
  std::vector<Sym> found;
  for (const auto& [item, _] : items)
    if (py::lower(str(item)).starts_with(kGrimyPrefix)) found.push_back(item);
  std::ranges::sort(found, {}, [](Sym item) -> const std::string& { return str(item); });
  return found;
}

// How many of the export's twelve herb patches this map can stand in.
//
// **A location is a chunk or a chunk *and a section*.** The export writes
// both - `13141` is a whole chunk, `11321-2` is section 2 of chunk 11321 -
// and comparing the second against the unlocked-chunk keys silently matches
// nothing. That undercounted the every-rollable-chunk map at 5 patches of
// 12, which is the shape of mistake `derive/sections.py` exists to prevent:
// unlocking a chunk only makes section `0` reachable.
int patch_count(const std::vector<Sym>& locations, const Dict& unlocked, const Nested& sections) {
  int found = 0;
  for (const Sym place : locations) {
    const std::string& text = str(place);
    const std::size_t dash = text.find('-');
    const Sym chunk = intern(std::string_view(text).substr(0, dash));
    if (dash != std::string::npos && dash + 1 < text.size()) {
      const Value* open = sub(sections, chunk).find(intern(std::string_view(text).substr(dash + 1)));
      found += open != nullptr && open->truthy();
    } else {
      found += unlocked.contains(chunk);
    }
  }
  return found;
}

// `{herb: seconds}` - one figure, applied to every herb alike.
OMap<double> costs(const std::vector<Sym>& herbs, int patches, double active_per_hour) {
  const double seconds = seconds_per_herb(patches, active_per_hour);
  OMap<double> found;
  if (seconds > 0)
    for (const Sym herb : herbs) found[herb] = seconds;
  return found;
}

// **Summed across herbs, never taken one at a time.** A chaos druid's table
// is one roll that lands on some herb; asking it for ranarr specifically
// prices a line of the table rather than the activity. Measured on the
// every-rollable-chunk map the best is a little over 300 herbs an hour.
std::pair<Sym, double> pooled_rate(const OMap<bool>& providers, const std::vector<Sym>& herbs, const PooledYields& yields_of,
                                   const std::function<double(Sym provider)>& kills_per_hour) {
  std::pair<Sym, double> best{kNoSym, 0.0};
  for (const auto& [provider, _] : providers) {
    const double rate = kills_per_hour(provider);
    if (rate <= 0) continue;
    if (const double found = py::sum(yields_of(provider, herbs)) * rate; found > best.second) best = {provider, found};
  }
  return best;
}

}  // namespace chunksim::costing::herbs
