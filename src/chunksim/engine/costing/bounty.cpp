// Bounty tasks: kill a sea monster until it drops what a port asked for.
//
// **Boat combat pays one Sailing experience for every point of damage dealt**,
// which is the fact the whole model turns on: a kill is worth the monster's
// hitpoints before the bounty pays anything, so `Boat combat`'s health table is
// half the rate and `remote/bounty.py` scrapes it beside the task list.
//
//     kills   = quantity / rarity            (both published, per task)
//     damage  = kills x hitpoints            (and the experience that damage pays)
//     seconds = damage / dps + the sail out and back
//     hours   = (damage + the bounties' own experience) / seconds
//
// **The bounty payout dominates.** Experience is a property of the *monster*
// rather than the task - all nine Albatross bounties pay 14,575 whatever the item
// or the quantity - and it runs 3,465 to 47,080 across the twenty. Against a
// Great white shark's 243 hitpoints over a hundred kills that is 24,300 of damage
// experience beside 80,740 of bounties, so what makes this a training method is
// the hand-in, not the fighting.
//
// ### What the map has to hold
//
// Three things, and the middle one is what upstream does not model:
//
// - **A notice board**, because a bounty is taken at one. Upstream's own
//   `Take ~|port tasks|~ from X` challenges are the gate, shared with
//   `costing/courier.py`.
// - **The monster**, which is `derived.source_index.monsters` - the derivation's
//   own answer about what this map's chunks contain.
// - **A sea route from a board to the monster's water**, over
//   `costing/courier.py`'s graph and restricted to chunks the map holds. Upstream
//   gates the challenge on one port location and a bounty monster and says
//   nothing about the water; requiring the crossing is deliberately stricter, and
//   it is also what prices the trip.
//
// The bounty itself is **not** tied to where it was taken - `Sailing training`
// says so outright, "once the task is accepted, all monsters of that type can
// drop it regardless of their location" - so the route is board to monster and
// back, and any board will do for the hand-in.
//
// ### Stacking is sequential, which is the trap
//
// A player holds three tasks at level 30, four at 56 and five at 84, and can take
// several for one monster provided they name different drops. It is tempting to
// treat that as parallel progress and it is not: the 17 June 2026 update made
// bounty items roll one at a time, so "you will not receive drops from the second
// task until all the drops for the first task are collected". Stacking therefore
// saves **the sail**, not the kills, and `_chosen` sums the kill counts rather
// than taking their maximum. Getting that backwards would roughly halve every
// figure here.
//
// ### The damage model, and the constant that fitted to nothing
//
// The player's own kill rate is `Heuristics.kills_per_hour`, which is the DPS
// bridge's answer where it has one - 19 of the 20 monsters - and `DEFAULT_KPH`
// where it does not. Multiplied by hitpoints that is damage an hour, and divided
// by 3,600 it is the player's damage a second, which is what `CANNON_DPS` is
// added to: the crew firing cannons while the player fights with ranged or magic,
// which is what `Sailing training` recommends and what the bridge is already
// modelling for the player's half.
//
// **`CANNON_DPS` is zero, and it is zero because it fitted there.** The only
// published figure for this method is that bounty tasks are "a middle ground
// between salvaging and trials, with optimal rates in-between the two" - so on
// the every-rollable-chunk map the answer must land between this project's own
// 88,923 for the Barracuda trials and 171,000 for salvage sorting. It reads
// **138,313 with no cannon term at all**, and five damage a second of crew would
// put it at 211,027, outside the band on the wrong side.
//
// The reason is structural rather than a coincidence: `kills_per_hour` is a
// *wall-clock* rate carrying banking and respawn (`dps_bridge.KillEstimate.
// overhead`), and boat combat has neither - a corpse is netted where it floats.
// So the overhead the bridge charges and the damage the crew adds are the same
// size and cancel, and no evidence here can separate them. The constant is kept
// as a named term rather than dropped, so the day somebody measures a crewmate's
// cannon it is one number and not a rewrite.
//
// Every band is a `GUESS`: the kill rate is the bridge's, the crew is unmeasured,
// and the only check is a range in a sentence.
//
// Pure: the valid set, the derivation and the scraped tables, all handed in.
#include "costing/activities.hpp"

namespace chunksim::costing::bounty {
namespace {

constexpr const char* kSkill = "Sailing";
// Upstream's own primary challenge.
constexpr const char* kTask = "Complete ~|bounty tasks|~";
constexpr const char* kMethod = "bounty tasks";
// One Sailing experience a point of damage - `Boat combat`, stated.
constexpr double kXpPerDamage = 1.0;
// `Bounty tasks`' own table: three slots at 30, four at 56, five at 84.
const std::vector<std::pair<int, int>> kTaskSlots = {{30, 3}, {56, 4}, {84, 5}};
// Damage a second the crew's cannons add to the player's own. **Fitted, and
// it fitted to zero** - see the module docstring, which is also why it is
// still here rather than deleted.
constexpr double kCannonDps = 0.0;
// The wiki's bounty table against upstream's export, in that direction. One
// entry, because one monster is spelled differently in the two vocabularies -
// `costing/recipe_rates.py`'s rule that an alias table runs one way and
// conflating the directions searches the wrong dictionary.
const Lut<const char*> kMonsterAliases = {{"Mogre (sea)", "Mogre (Sailing)"}};
constexpr double kSecondsPerHour = 3600.0;

// How many port tasks can be held at `level`, per the published table.
int slots_at(int level) {
  int most = 0;
  for (const auto& [gate, slots] : kTaskSlots)
    if (level >= gate) most = std::max(most, slots);
  return most;
}

struct Bounty {
  int level, experience;
  Sym board, monster, item;
  double kills;
};
using Hits = OMap<int>;

// `quantity` over a rarity written `1/10`: exact there, so one division is.
double kills_for(int quantity, std::string_view rarity) {
  const std::size_t slash = rarity.find('/');
  const double top = std::stod(std::string(rarity.substr(0, slash)));
  const double bottom = slash == std::string_view::npos ? 1.0 : std::stod(std::string(rarity.substr(slash + 1)));
  return top == 0 ? 0.0 : quantity * bottom / top;
}

Sym upstream_name(Sym monster) {
  const char* const* alias = kMonsterAliases.find(monster);
  return alias == nullptr ? monster : intern(*alias);
}

// The chunks each of these monsters stands in, sections included.
// `{monster: the chunks it is in}`, from the export's own placements.
//
// Both the whole-chunk and the per-section forms, because a sea monster
// turns up under either depending on whether its chunk is split.
std::unordered_map<Sym, std::vector<int>> monster_chunks(const Dict& chunks, const std::unordered_set<Sym>& wanted) {
  std::unordered_map<Sym, std::vector<int>> found;
  for (const auto& [chunk, entry] : chunks) {
    if (entry.as_dict() == nullptr) continue;
    const std::string& name = str(chunk);
    if (name.empty() || name.size() > 8 || !std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; })) continue;
    const auto note = [&](const Dict& body) {
      for (const auto& [monster, _] : mapping(body, "Monster"))
        if (wanted.contains(monster)) found[monster].push_back(std::stoi(name));
    };
    note(*entry.dict);
    for (const auto& [_, body] : mapping(*entry.dict, "Sections"))
      if (body.as_dict() != nullptr) note(*body.dict);
  }
  return found;
}

struct Hunt {
  Sym monster;
  double xp_per_hour;
};

// The nearest hour's worth of one monster: every task it offers at this level,
// one an item, cheapest first.
std::optional<double> hunt_rate(std::vector<const Bounty*> offered, int level, int health, int hops, double player_dps) {
  std::ranges::stable_sort(offered, {}, &Bounty::kills);
  std::unordered_set<Sym> items;
  std::vector<double> kills, paid;
  for (const Bounty* bounty : offered)
    if (bounty->level <= level && static_cast<int>(kills.size()) < slots_at(level) && items.insert(bounty->item).second) {
      kills.push_back(bounty->kills);
      paid.push_back(bounty->experience);
    }
  if (kills.empty()) return std::nullopt;
  const double dps = player_dps + kCannonDps, killed = py::sum(kills);
  const double seconds = dps <= 0 ? 0.0 : killed * health / dps + 2 * hops * courier::kSecondsPerHop;
  const double experience = killed * health * kXpPerDamage + py::sum(paid);
  return seconds > 0 ? experience * kSecondsPerHour / seconds : 0.0;
}

}  // namespace

// `{"Sailing": bands}`, one per level where the best hunt improves.
//
// Nothing unless upstream's own challenge is valid, which already asserts a
// port location and a bounty monster. This adds the water between them.
Methods methods(const Nested& valid, const SourceTable& monsters, const Dict& held, const ChunkInfo& info,
                const Dict& courier_blob, const Dict& bounty_blob, const Heuristics& heuristics) {
  Offers out;
  if (!offered(valid, kSkill, kTask)) return {};
  const Dict& hitpoints = mapping(bounty_blob, "hitpoints");
  const Value* rows = get(bounty_blob, "tasks");
  if (rows == nullptr || rows->as_list() == nullptr || hitpoints.empty()) return {};
  const OMap<courier::Port> ports = courier::ports_from(courier_blob);
  const courier::Seas seas(info, held);
  const courier::Reach reach = courier::reachable_ports(ports, valid, seas);
  if (reach.boards.empty()) return {};

  std::vector<Bounty> bounties;
  OMap<std::vector<const Bounty*>> by_monster;
  std::set<int> levels;
  for (const Value& row : *rows->list) {
    if (row.as_dict() == nullptr) continue;
    const auto name = [&](const char* field, const char* otherwise) {
      const Value* said = get(*row.dict, field);
      return said != nullptr && said->is_str() ? said->s : intern(otherwise);
    };
    const auto count = [&](const char* field) { return static_cast<int>(get(*row.dict, field)->num()); };
    if (const Sym board = name("notice_board", ""); reach.boards.contains(board))
      bounties.push_back({count("level"), count("experience"), board, name("monster", ""), name("item", ""),
                          kills_for(count("quantity"), str(name("rarity", "1/1")))});
  }
  if (bounties.empty()) return {};
  std::unordered_set<Sym> wanted;
  for (const Bounty& bounty : bounties) {
    by_monster[bounty.monster].push_back(&bounty);
    levels.insert(bounty.level);
    wanted.insert(upstream_name(bounty.monster));
  }
  for (const auto& [gate, _] : kTaskSlots) levels.insert(gate);

  std::vector<courier::Hops> boards;
  for (const Sym name : reach.boards) boards.push_back(seas.hops_from(ports.find(name)->chunk));
  const auto placements = monster_chunks(info.chunks(), wanted);
  std::unordered_set<Sym> rated;  // `BountyMonster[+]`, the only ones asked about
  if (const Value* family = get(mapping(info.code_items(), "monstersPlus"), "BountyMonster[+]");
      family != nullptr && family->as_list() != nullptr)
    for (const Value& member : *family->list)
      if (member.is_str()) rated.insert(member.s);

  struct Quarry {
    Sym monster;
    int health, hops;
    double dps;
    const std::vector<const Bounty*>* offered;
  };
  std::vector<Quarry> quarries;
  for (const auto& [monster, offered] : by_monster) {
    const Sym upstream = upstream_name(monster);
    if (!monsters.contains(upstream) || !rated.contains(upstream)) continue;
    const auto health_of = [&](Sym name) {
      const Value* said = hitpoints.find(name);
      return said == nullptr ? 0 : static_cast<int>(said->num());
    };
    int health = health_of(monster);
    if (health == 0) health = health_of(upstream);
    if (health == 0) continue;
    std::optional<int> hops;
    if (const auto placed = placements.find(upstream); placed != placements.end())
      for (const int chunk : placed->second)
        for (const courier::Hops& from : boards)
          if (const auto at = from.find(chunk); at != from.end() && (!hops || at->second < *hops)) hops = at->second;
    const double rate = heuristics.kills_per_hour(upstream).value;
    if (hops && rate > 0) quarries.push_back({monster, health, *hops, rate * health / kSecondsPerHour, &offered});
  }
  double best = 0.0;
  for (const int level : levels) {
    std::optional<Hunt> chosen;
    for (const Quarry& q : quarries)
      if (const auto rate = hunt_rate(*q.offered, level, q.health, q.hops, q.dps); rate && (!chosen || *rate > chosen->xp_per_hour))
        chosen = Hunt{q.monster, *rate};
    if (!chosen || chosen->xp_per_hour <= best + 1.0) continue;
    best = chosen->xp_per_hour;
    out.add(kSkill, std::string(kMethod) + " (" + str(chosen->monster) + ")", best, level, guess(), kTask);
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::bounty
