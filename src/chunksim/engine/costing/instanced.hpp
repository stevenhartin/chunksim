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
  double count = 1.0;
  double seconds = 0.0;
};
inline Plan fight(const char* name, const char* target, double count = 1.0) { return {name, target, count, 0.0}; }
inline Plan puzzle(const char* name, double seconds) { return {name, nullptr, 1.0, seconds}; }

struct Stage {
  std::string name;
  double seconds = 0;
  Sym target = kNoSym;
};
struct Encounter {
  std::string name;
  std::vector<Stage> stages;
  double seconds() const;
};
std::optional<Encounter> build(std::string name, const std::vector<Plan>& plans, const KillSeconds& kill_seconds,
                               const Mechanics& mechanics = {}, double attackers = 1.0);
}  // namespace encounter

using encounter::Encounter, encounter::KillSeconds, encounter::Mechanics, encounter::Plan;
using encounter::fight, encounter::puzzle;

namespace xeric {
enum class Mode { Normal, Challenge };
// The learner rate a guide states: three raids an hour.
inline constexpr double kPublishedSeconds = 3600.0 / 3.0;
// A solo challenge raid has to finish inside this to earn its extra rolls.
inline constexpr double kCmSoloTimeLimitSeconds = 70.0 * 60.0;
// No model may claim to be faster than the fastest anybody has been.
inline constexpr double kChallengeWorldRecordSeconds = 22.0 * 60.0 + 37.0;
const OMap<double>& challenge_only();
OMap<double> item_chances(Mode mode, bool fast);
std::optional<Encounter> run(Mode mode, const KillSeconds& kill_seconds);
}  // namespace xeric

namespace theatre {
inline constexpr double kPublishedSeconds = 3600.0 / 3.0;
inline constexpr int kPartySize = 3;
OMap<double> item_chances();
std::optional<Encounter> run(const KillSeconds& kill_seconds);
}  // namespace theatre

namespace tombs {
inline constexpr int kGuideRaidLevel = 300;
inline constexpr double kGuideRaidsPerHour = 1.75;
double scaled_raid_level(double raid_level);
double unique_chance(double points, double raid_level);
double guide_implied_points();
const OMap<double>& weights_at(int raid_level);
OMap<double> item_seconds();
std::optional<Encounter> run(const KillSeconds& kill_seconds);
}  // namespace tombs

namespace raids {
inline constexpr const char* kChambers = "Chambers of Xeric";
inline constexpr const char* kChallengeMode = "Chambers of Xeric (challenge)";
inline constexpr const char* kTheatre = "Theatre of Blood";
inline constexpr const char* kTombs = "Tombs of Amascut";
const OMap<double>& published_seconds();
std::vector<std::pair<const char*, OMap<double>>> by_raid(const OMap<double>& overrides);
}  // namespace raids

namespace tzhaar {
inline constexpr const char* kFightCaves = "Fight Caves";
inline constexpr const char* kInferno = "Inferno";
double run_seconds(std::string_view variant, const OMap<double>& overrides);
double kill_seconds(std::string_view variant, const OMap<double>& overrides);
std::optional<Encounter> run(const char* variant, const KillSeconds& kill_seconds);
std::vector<std::pair<const char*, OMap<double>>> by_place(const OMap<double>& overrides);
}  // namespace tzhaar

namespace colosseum {
inline constexpr const char* kFortisColosseum = "Fortis Colosseum";
inline constexpr double kPublishedSeconds = 3600.0 / 2.5;
std::optional<Encounter> run(const KillSeconds& kill_seconds);
OMap<double> item_seconds(const OMap<double>& overrides);
}  // namespace colosseum

namespace barrows {
inline constexpr const char* kBarrows = "Barrows";
OMap<double> item_seconds();
}
namespace moons {
inline constexpr const char* kPerilousMoons = "Perilous Moons";
OMap<double> item_seconds();
}
namespace gauntlet {
inline constexpr const char* kLobby = "Gauntlet Lobby";
inline constexpr const char* kRegular = "The Gauntlet";
inline constexpr const char* kCorrupted = "Corrupted Gauntlet";
inline constexpr const char* kHunllef = "Crystalline Hunllef";
inline constexpr const char* kCorruptedHunllef = "Corrupted Hunllef";
inline constexpr double kPublishedSeconds = 3600.0 / 7.0;
inline constexpr double kCorruptedSeconds = 3600.0 / 6.0;
std::optional<double> kill_seconds(std::string_view monster, const OMap<double>& overrides);
OMap<double> item_seconds();
}  // namespace gauntlet

namespace instanced {
bool is_run_only(Sym place);
// The run-only places, and every chunk that is one of them.
std::unordered_set<Sym> place_ids(const ChunkInfo& info);
std::string knob_for(Sym place);
std::optional<double> run_seconds(Sym place, const OMap<double>& overrides);
// Every run-only place, and what a completion takes; 0 where nobody has said.
OMap<double> all_run_seconds(const OMap<double>& overrides);
Sym place_of_boss(Sym monster);  // `kNoSym` for a boss anybody can walk up to
std::optional<double> kill_seconds(Sym monster, const OMap<double>& overrides);
// Everything a run hands out, by lower-cased item: `_run_priced_items` and the
// `activity_for` chain that names whose it is.
OMap<RaidItem> run_priced_items(const OMap<double>& overrides);
}  // namespace instanced

}  // namespace chunksim::costing
