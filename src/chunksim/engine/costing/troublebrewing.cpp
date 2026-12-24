// Trouble Brewing's Cooking, which is a woodcutting loop wearing a hat.
//
// **A minigame nothing tabulates, whose Cooking rate is nonetheless countable.**
// `costing/stated.py` carried the whole activity as one invented figure - 15,000
// an hour, applied to each of the eight skills the export lists a challenge for -
// and its own docstring said what to do about that: "a `GUESS` here is a
// placeholder for a page nobody has read yet, and the way to retire one is to go
// and read it". The pages exist and the chain is short:
//
//     chop a scrapey tree      -> 1 scrapey tree log,  25 Woodcutting xp
//     fletch the log, knife    -> 1 scrapey bark,      50 Fletching xp
//     deposit the bark         ->                     100 **Cooking** xp
//
// so an hour of Cooking here is an hour of *chopping*, and the Cooking figure is
// whatever bark you can produce times a hundred. Every link is one-to-one, which
// is what makes the count possible at all.
//
// ### What is published, and what this refuses to invent
//
// Two mechanics, both off the tree's own page: **log attempts occur every 4 game
// ticks**, and the tree has **a 1/8 chance to deplete** whenever a chop yields a
// log. The success chance is not invented either - the gathering tables already
// carry a `Scrapey tree` chart with a confirmed series per axe tier, the same one
// `gathering.rate_at` would spend, so the axe the map holds and the level it can
// swing it at both bind here exactly as they do everywhere else.
//
// **The fletch and the deposit are charged nothing, and that is a decision rather
// than an oversight.** Neither is timed anywhere: the wiki's `{{Recipe}}` for
// scrapey bark carries `ticks = ""`, and no page times walking to a hopper. So
// rather than invent two numbers this prices the parts it can and lets the rest
// be free - which makes the result an **arithmetic ceiling** rather than an
// estimate, the same standing `stated.py` gives Guardians of the Rift's 7,500.
// A real player is slower. Nothing here is quoted as though they were not.
//
// ### The ceiling, and a published figure that sits above it
//
// A game is 20 minutes and the wiki puts the lobby at 3 more, so "approximately
// 2-3 games can be completed per hour". **Two** is taken, the conservative end,
// which is 40 minutes of play in the hour. The fastest a scrapey tree can
// possibly hand over a log is one per 4 ticks, so 40 minutes is at most 1,000
// logs and at most **100,000 Cooking experience an hour** - before a single
// second is spent fletching, hopping to the next tree, or walking to a hopper.
//
// That matters because theoatrix's 1-99 Cooking guide puts Trouble Brewing at
// "around 200k XP per hour" with no requirements, and 200,000 needs *two* logs
// every four ticks. It is not a near miss to be split the difference with; it is
// outside what the mechanic allows, so it is not carried. **A community figure is
// still evidence and this is not a dismissal of it** - it is what happens when a
// number can be checked against the actions underneath it, which is the whole
// argument for modelling rather than scraping.
//
// ### Still a guess, for the reason the ceiling is one
//
// The rate is `GUESS` despite every input being published, because a ceiling
// quoted as a rate overstates every player who ever stops to do the rest of the
// minigame - and Trouble Brewing has a rest: it is a team game with a score, and
// a player chopping for the whole twenty minutes is playing it badly. The
// provenance is about how well the *rate* is known, not how well the mechanics
// are.
//
// **The other seven skills stay in `stated.py`.** Their challenges say
// `Participate in ~|Trouble Brewing|~ **for <skill> xp**` where Cooking's says
// none of that, because brewing the rum is the minigame and the rest are
// side-effects of running about doing it. Nothing here counts those.
//
// Pure: the tables, the export and the reachable set come in as arguments.
#include "costing/activities.hpp"

namespace chunksim::costing::troublebrewing {
namespace {

// The export's own name for the Cooking challenge, and the skill it pays.
// **The bare one**: the other seven end `for <skill> xp`.
constexpr const char* kTask = "Participate in ~|Trouble Brewing|~";
constexpr const char* kSkill = "Cooking";
// What a band calls it.
constexpr const char* kActivity = "Trouble Brewing";
// The chart's key in `Tables.curves`, and the axe family the export defines.
constexpr const char* kCurve = "scrapey tree";
constexpr const char* kAxeFamily = "Axe[+]";
// Minutes one game lasts, and games an hour. The page gives a 20-minute game
// with a 3-minute interval and "approximately 2-3 games ... per hour"; **two**
// is the conservative end, and 2 x 20 is the 40 minutes of play an hour this
// counts.
constexpr double kGameMinutes = 20.0;
constexpr double kGamesPerHour = 2.0;
// Ticks between chop attempts - the tree's own "log attempts occur every 4
// game ticks", which happens to be Woodcutting's usual roll.
constexpr double kChopTicks = 4.0;
// One game tick, in seconds.
constexpr double kTickSeconds = 0.6;
// "a 1/8 chance to deplete whenever someone chopping the tree receives a log",
// so eight logs share one move to the next tree.
constexpr double kDepleteChance = 1.0 / 8.0;
// Seconds spent getting to the next tree when one goes.
// `gathering.PROFILES["Woodcutting"].node_seconds`, repeated rather than
// imported for the reason `barbarian.ROLL_TICKS` is - and it is a *hop* rather
// than the tree's 14.4-second respawn, because a player walks to the next one.
constexpr double kHopSeconds = 2.4;
// Cooking experience one bark pays when deposited, and the one-to-one chain
// that makes bark a synonym for logs.
constexpr double kBarkExperience = 100.0;
// The level upstream opens the challenge at. Nothing about Cooking gates this;
// what gates it is holding an axe, which the curve already asks about.
constexpr int kOpensAt = 1;



// The chance one attempt lands a log, on the best axe held that `level` can
// swing. **The same series `gathering.rate_at` would spend.**
double chop_chance(const Tables& tables, const ChunkInfo& info, int level, const SourceTable& available) {
  const auto* curves = tables.curve(kCurve);
  const Sym axe = gathering::best_tool(info, intern(kAxeFamily), level, gathering::lowered(available));
  if (curves == nullptr || curves->empty() || axe == kNoSym || str(axe).empty()) return 0.0;
  const auto& series = gathering::tool_curve(*curves, *gathering::profiles().find(intern("Woodcutting")), axe);
  return success_chance(level, series.low, series.high);
}

// Logs landed in an hour of playing, the hops between trees included.
double logs_per_hour(double chance) {
  if (chance <= 0) return 0.0;
  const double seconds = kChopTicks * kTickSeconds / chance + kDepleteChance * kHopSeconds;
  return kGamesPerHour * kGameMinutes * 60.0 / seconds;
}

double xp_per_hour(const Tables& tables, const ChunkInfo& info, int level, const SourceTable& available) {
  return logs_per_hour(chop_chance(tables, info, level, available)) * kBarkExperience;
}

}  // namespace

// `{"Cooking": band}` where a map can reach Trouble Brewing and an axe.
//
// **One flat band, and the Woodcutting level is handed in.** Nothing about
// this moves with Cooking - the deposit pays 100 whoever does it - so there
// is no curve to band. What moves it is the chop chance, which is a fact
// about the player's *Woodcutting* and their axe at the moment they are
// asked, exactly as `sacredeel.py` takes a Fishing level for a Cooking rate.
Methods methods(const Tables& tables, const ChunkInfo& info, const Nested& valid, const SourceTable& available,
                int woodcutting) {
  Offers out;
  if (!offered(valid, kSkill, kTask)) return {};
  if (const double rate = xp_per_hour(tables, info, woodcutting, available); rate > 0)
    out.add(kSkill, kActivity, rate, kOpensAt, guess(), kTask);
  return std::move(out.found);
}

}  // namespace chunksim::costing::troublebrewing
