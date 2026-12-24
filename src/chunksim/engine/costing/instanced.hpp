// The places that are only ever a run: raids, wave minigames, and what a
// completion of each takes. One namespace per module, as `activities.hpp` is.
//
// `encounter::build` turns a list of rooms into a run's length given how long
// each fight takes, which only the combat calculator can say. Without it every
// place falls back on a published figure.
#pragma once
#include <functional>

#include "costing/item_walk.hpp"

namespace chunksim::costing {

namespace encounter {
// Seconds to kill a named target, or nothing where nobody can price the fight.
using KillSeconds = std::function<std::optional<double>(Sym target)>;

struct Mechanic {
  double uptime = 1.0;
  double idle_seconds = 0.0;
  double seconds(double time_to_kill) const;
};
using Mechanics = OMap<Mechanic>;

struct Plan {  // a fight, or - with no target - a room that is only time
  std::string name;
  const char* target = nullptr;
  // How many of it the room holds. Fractional where a room holds a varying
  // number and the mean is what a run costs.
  double count = 1.0;
  double seconds = 0.0;
  double points = 0.0;
};
inline Plan fight(std::string name, const char* target, double count = 1.0, double points = 0.0) {
  return {std::move(name), target, count, 0.0, points};
}
inline Plan puzzle(std::string name, double seconds, double points = 0.0) {
  return {std::move(name), nullptr, 1.0, seconds, points};
}

struct Stage {
  std::string name;
  double seconds = 0;
  double points = 0;
  std::string target;  // empty for a puzzle
};
struct Encounter {
  std::string name;
  std::vector<Stage> stages;
  double seconds() const;
  double points() const;
};
std::optional<Encounter> build(std::string name, const std::vector<Plan>& plans, const KillSeconds& kill_seconds,
                               const Mechanics& mechanics = {}, double attackers = 1.0);

// What a caller is trying to make fast. **Defaulting to the whole collection
// log** because that is the goal a chunk map actually has: a unique is a means
// to it, and experience is a by-product.
inline constexpr const char* kGreenLog = "green-log";
inline constexpr const char* kExperience = "experience";
inline constexpr const char* kUnique = "unique";
struct Objective {
  std::string kind = kGreenLog;
  std::string item;  // the one wanted, for `kUnique`
};
inline const Objective kFullLog = {};
Objective for_unique(std::string item);

double expected_runs(double chance);
double runs_for_all(const std::vector<double>& chances);
std::vector<double> chances_of(const OMap<double>& items);
std::optional<double> runs_for(const OMap<double>& chances, const Objective& objective);

// One run's answer at one setting: a raid's mode or level, a minigame's variant.
struct Answer {
  std::string setting;
  Encounter run;
  double runs = 0;
  std::string bound_by = "drops";  // or `cape`, where the completions it wants are what decides
  double entry_seconds = 0;        // paid once, before the first
  double seconds() const;
  double hours() const;
};
// The one that finishes first, of those that finish.
std::optional<Answer> soonest(const std::vector<Answer>& found);

// Item names as they are looked up: three vocabularies meet over a reward and
// they do not agree on its capitals.
std::unordered_set<Sym> lowered(const OMap<double>& items);
}  // namespace encounter

using encounter::Encounter, encounter::KillSeconds, encounter::Mechanics, encounter::Objective, encounter::Plan;
using encounter::fight, encounter::kFullLog, encounter::puzzle;
// What prices a fight, where the setting changes the monsters' own health.
using KillSecondsFor = std::function<KillSeconds(std::string_view mode)>;

namespace xeric {
inline constexpr const char* kNormal = "normal";
inline constexpr const char* kChallenge = "challenge";
// The learner rate a guide states: three raids an hour.
inline constexpr double kPublishedSeconds = 3600.0 / 3.0;
// A solo challenge raid has to finish inside this to earn its extra rolls.
inline constexpr double kCmSoloTimeLimitSeconds = 70.0 * 60.0;
// No model may claim to be faster than the fastest anybody has been.
inline constexpr double kChallengeWorldRecordSeconds = 22.0 * 60.0 + 37.0;
const OMap<double>& challenge_only();
OMap<double> item_chances(std::string_view mode, bool fast = true);
std::optional<Encounter> run(std::string_view mode, const KillSeconds& kill_seconds, double party_size = 1);
std::optional<encounter::Answer> answer(std::string_view mode, const KillSecondsFor& kill_seconds_for,
                                        const Objective& objective = kFullLog, int party_size = 1);
std::optional<encounter::Answer> best(const KillSecondsFor& kill_seconds_for, const Objective& objective = kFullLog,
                                      int party_size = 1);
}  // namespace xeric

namespace theatre {
inline constexpr const char* kEntry = "entry";
inline constexpr const char* kNormal = "normal";
inline constexpr const char* kHard = "hard";
inline constexpr double kPublishedSeconds = 3600.0 / 3.0;
inline constexpr int kPartySize = 3;
OMap<double> item_chances(std::string_view mode, int party_size = kPartySize);
std::optional<Encounter> run(std::string_view mode, const KillSeconds& kill_seconds, int party_size = kPartySize);
std::optional<encounter::Answer> answer(std::string_view mode, const KillSeconds& kill_seconds,
                                        const Objective& objective = kFullLog, int party_size = kPartySize);
std::optional<encounter::Answer> best(const KillSeconds& kill_seconds, const Objective& objective = kFullLog,
                                      int party_size = kPartySize);
}  // namespace theatre

namespace tombs {
inline constexpr int kGuideRaidLevel = 300;
inline constexpr double kGuideRaidsPerHour = 1.75;
// `(seconds, hitpoints)` of a fight: here the health is the score.
using Stats = std::pair<double, double>;
using StatsFor = std::function<std::optional<Stats>(Sym target)>;
using StatsAt = std::function<StatsFor(int raid_level)>;
const char* tier_of(int raid_level);
double scaled_raid_level(double raid_level);
double unique_chance(double points, double raid_level);
double guide_implied_points();
const OMap<double>& weights_at(int raid_level);
OMap<double> item_seconds();
double points_for(const OMap<Stats>& stats);
std::optional<Encounter> run(int raid_level, const KillSeconds& kill_seconds, double party_size = 1);
std::optional<encounter::Answer> answer(int raid_level, const StatsFor& stats_for, const Objective& objective = kFullLog,
                                        int party_size = 1);
std::optional<encounter::Answer> best(const StatsAt& stats_at, const Objective& objective = kFullLog, int party_size = 1);
}  // namespace tombs

namespace raids {
inline constexpr const char* kChambers = "Chambers of Xeric";
inline constexpr const char* kChallengeMode = "Chambers of Xeric (challenge)";
inline constexpr const char* kTheatre = "Theatre of Blood";
inline constexpr const char* kTombs = "Tombs of Amascut";
const OMap<double>& published_seconds();
OMap<double> item_seconds(const OMap<double>& overrides = {});
Sym activity_for(Sym item);

struct RaidAnswer {
  std::string raid;
  std::string setting;  // the mode or raid level that won
  double run_seconds = 0, runs = 0;
  std::string bound_by;
  double hours() const { return run_seconds * runs / 3600.0; }
};
struct Comparison {
  std::vector<RaidAnswer> answers;
  double hours() const;
};
Comparison compare(const KillSecondsFor& chambers, const KillSeconds& theatre_seconds, const tombs::StatsAt& tombs_stats,
                   const Objective& objective = kFullLog);
std::optional<RaidAnswer> slowest(const Comparison& comparison);
std::optional<RaidAnswer> best_for(const Comparison& comparison);
}  // namespace raids

namespace tzhaar {
inline constexpr const char* kFightCaves = "Fight Caves";
inline constexpr const char* kInferno = "Inferno";
double run_seconds(std::string_view variant, const OMap<double>& overrides = {});
std::optional<double> kill_seconds(std::string_view monster, const OMap<double>& overrides = {});
std::optional<Encounter> run(std::string_view variant, const KillSeconds& kill_seconds);
std::optional<encounter::Answer> answer(std::string_view variant, const KillSeconds& kill_seconds,
                                        const Objective& objective = kFullLog);
OMap<double> item_seconds(const OMap<double>& overrides = {});
Sym activity_for(Sym item);
}  // namespace tzhaar

namespace colosseum {
inline constexpr const char* kFortisColosseum = "Fortis Colosseum";
inline constexpr double kPublishedRunsPerHour = 2.5;
inline constexpr double kPublishedSeconds = 3600.0 / kPublishedRunsPerHour;
std::optional<Encounter> run(const KillSeconds& kill_seconds);
std::optional<encounter::Answer> answer(const KillSeconds& kill_seconds, const Objective& objective = kFullLog);
OMap<double> item_seconds(const OMap<double>& overrides = {});
Sym activity_for(Sym item);
}  // namespace colosseum

namespace barrows {
inline constexpr const char* kBarrows = "Barrows";
std::optional<Encounter> run(const KillSeconds& kill_seconds);
std::optional<encounter::Answer> answer(const KillSeconds& kill_seconds, const Objective& objective = kFullLog);
OMap<double> item_seconds();
Sym activity_for(Sym item);
}  // namespace barrows
namespace moons {
inline constexpr const char* kPerilousMoons = "Perilous Moons";
std::optional<Encounter> run(const KillSeconds& kill_seconds);
std::optional<encounter::Answer> answer(const KillSeconds& kill_seconds, const Objective& objective = kFullLog);
OMap<double> item_seconds();
Sym activity_for(Sym item);
}  // namespace moons
namespace gauntlet {
inline constexpr const char* kLobby = "Gauntlet Lobby";
inline constexpr const char* kRegular = "The Gauntlet";
inline constexpr const char* kCorrupted = "Corrupted Gauntlet";
inline constexpr const char* kHunllef = "Crystalline Hunllef";
inline constexpr const char* kCorruptedHunllef = "Corrupted Hunllef";
double total_seconds(std::string_view variant, const OMap<double>& overrides = {});
std::optional<double> kill_seconds(std::string_view monster, const OMap<double>& overrides = {});
std::optional<Encounter> run(std::string_view variant, const KillSeconds& kill_seconds);
std::optional<encounter::Answer> answer(std::string_view variant, const KillSeconds& kill_seconds,
                                        const Objective& objective = kFullLog);
OMap<double> item_seconds();
Sym activity_for(Sym item);
}  // namespace gauntlet

namespace instanced {
// The knob branch a run's duration is edited under.
inline constexpr const char* kKnobBranch = "runs";
bool is_run_only(Sym place);
// The run-only places, and every chunk that is one of them.
std::unordered_set<Sym> place_ids(const ChunkInfo& info);
bool run_only(const std::vector<Sym>& where, const std::unordered_set<Sym>& places);
std::string knob_for(Sym place);
std::optional<double> run_seconds(Sym place, const OMap<double>& overrides = {});
// Every run-only place, and what a completion takes; 0 where nobody has said.
OMap<double> all_run_seconds(const OMap<double>& overrides);
Sym place_of_boss(Sym monster);  // `kNoSym` for a boss anybody can walk up to
std::optional<double> kill_seconds(Sym monster, const OMap<double>& overrides = {});
std::vector<Sym> unpriced_bosses();
// Everything a run hands out, by lower-cased item: `_run_priced_items` and the
// `activity_for` chain that names whose it is.
OMap<RaidItem> run_priced_items(const OMap<double>& overrides);
}  // namespace instanced

}  // namespace chunksim::costing
