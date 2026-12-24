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
  Sym notice_board, monster, item;
  double kills;
};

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

// The scraped table as `Bounty`s.
std::vector<Bounty> bounties_from(const Dict& blob) {
  std::vector<Bounty> found;
  const Value* rows = get(blob, "tasks");
  if (rows == nullptr || rows->as_list() == nullptr) return found;
  for (const Value& row : *rows->list) {
    if (row.as_dict() == nullptr) continue;
    const auto name = [&](const char* field, const char* otherwise) {
      const Value* said = get(*row.dict, field);
      return said != nullptr && said->is_str() ? said->s : intern(otherwise);
    };
    const auto count = [&](const char* field) { return static_cast<int>(get(*row.dict, field)->num()); };
    found.push_back({count("level"), count("experience"), name("notice_board", ""), name("monster", ""),
                     name("item", ""), kills_for(count("quantity"), str(name("rarity", "1/1")))});
  }
  return found;
}

// `Boat combat`'s health table.
OMap<int> hitpoints_from(const Dict& blob) {
  OMap<int> found;
  for (const auto& [monster, health] : mapping(blob, "hitpoints")) found[monster] = static_cast<int>(health.num());
  return found;
}

// The tasks a player would hold for one monster, fewest kills first.
//
// **One per distinct item**, since two bounties for the same drop cannot be
// held at once, and no more than the level allows.
std::vector<Bounty> chosen(std::vector<Bounty> bounties, int level) {
  std::ranges::stable_sort(bounties, {}, &Bounty::kills);
  std::unordered_set<Sym> items;
  std::vector<Bounty> picked;
  for (const Bounty& bounty : bounties)
    if (bounty.level <= level && static_cast<int>(picked.size()) < slots_at(level) && items.insert(bounty.item).second)
      picked.push_back(bounty);
  return picked;
}

// One monster's best answer at a level.
struct Hunt {
  Sym monster;
  int hitpoints, hops;
  std::vector<Bounty> tasks;
  double player_dps = 0;
  double kills() const {
    std::vector<double> each;
    for (const Bounty& task : tasks) each.push_back(task.kills);
    return py::sum(each);
  }
  double seconds() const {
    const double dps = player_dps + kCannonDps;
    return dps <= 0 ? 0.0 : kills() * hitpoints / dps + 2 * hops * courier::kSecondsPerHop;
  }
  // The damage plus the hand-ins.
  double experience() const {
    std::vector<double> paid;
    for (const Bounty& task : tasks) paid.push_back(task.experience);
    return kills() * hitpoints * kXpPerDamage + py::sum(paid);
  }
  double xp_per_hour() const { return seconds() > 0 ? experience() * kSecondsPerHour / seconds() : 0.0; }
};

// One monster this map can hunt: all of a hunt that no level changes.
struct Quarry {
  Sym monster;
  int hitpoints, hops;
  double player_dps;
  std::vector<Bounty> offered;
};

// Every monster this map can hunt, whatever the level.
//
// `boards` is one sea-hop map per reachable notice board, so the trip charged
// is from the nearest board to the nearest water the monster is in.
std::vector<Quarry> quarries_for(const std::vector<Bounty>& bounties, const OMap<int>& hitpoints,
                                 const SourceTable& reachable_monsters,
                                 const std::unordered_map<Sym, std::vector<int>>& placements,
                                 const std::vector<courier::Hops>& boards, const OMap<double>& kills_per_hour) {
  OMap<std::vector<Bounty>> by_monster;
  for (const Bounty& bounty : bounties) by_monster[bounty.monster].push_back(bounty);
  std::vector<Quarry> found;
  for (const auto& [monster, offered] : by_monster) {
    const Sym upstream = upstream_name(monster);
    if (!reachable_monsters.contains(upstream)) continue;
    const int* health = hitpoints.find(monster);
    if (health == nullptr || *health == 0) health = hitpoints.find(upstream);
    if (health == nullptr || *health == 0) continue;
    std::optional<int> hops;
    if (const auto placed = placements.find(upstream); placed != placements.end())
      for (const int chunk : placed->second)
        for (const courier::Hops& from : boards)
          if (const auto at = from.find(chunk); at != from.end() && (!hops || at->second < *hops)) hops = at->second;
    const double* rate = kills_per_hour.find(upstream);
    if (hops && rate != nullptr && *rate > 0)
      found.push_back({monster, *health, *hops, *rate * *health / kSecondsPerHour, offered});
  }
  return found;
}

// Every one of them at `level`, priced.
std::vector<Hunt> hunts_for(const std::vector<Quarry>& quarries, int level) {
  std::vector<Hunt> found;
  for (const Quarry& q : quarries)
    if (auto tasks = chosen(q.offered, level); !tasks.empty())
      found.push_back({q.monster, q.hitpoints, q.hops, std::move(tasks), q.player_dps});
  return found;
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
  std::vector<Bounty> bounties = bounties_from(bounty_blob);
  const OMap<int> hitpoints = hitpoints_from(bounty_blob);
  if (bounties.empty() || hitpoints.empty()) return {};
  const OMap<courier::Port> ports = courier::ports_from(courier_blob);
  const courier::Seas seas(info, held);
  const courier::Reach reach = courier::reachable_ports(ports, valid, seas);
  if (reach.boards.empty()) return {};

  std::erase_if(bounties, [&](const Bounty& bounty) { return !reach.boards.contains(bounty.notice_board); });
  if (bounties.empty()) return {};
  std::set<int> levels;
  std::unordered_set<Sym> wanted;
  for (const Bounty& bounty : bounties) {
    levels.insert(bounty.level);
    wanted.insert(upstream_name(bounty.monster));
  }
  for (const auto& [gate, _] : kTaskSlots) levels.insert(gate);

  std::vector<courier::Hops> boards;
  for (const Sym name : reach.boards) boards.push_back(seas.hops_from(ports.find(name)->chunk));
  const auto placements = monster_chunks(info.chunks(), wanted);
  OMap<double> kills_per_hour;  // of `BountyMonster[+]`, the only ones asked about
  if (const Value* family = get(mapping(info.code_items(), "monstersPlus"), "BountyMonster[+]");
      family != nullptr && family->as_list() != nullptr)
    for (const Value& member : *family->list)
      if (member.is_str()) kills_per_hour[member.s] = heuristics.kills_per_hour(member.s).value;
  const std::vector<Quarry> quarries = quarries_for(bounties, hitpoints, monsters, placements, boards, kills_per_hour);
  double best = 0.0;
  for (const int level : levels) {
    const std::vector<Hunt> hunts = hunts_for(quarries, level);
    if (hunts.empty()) continue;
    const Hunt& hunt = *std::ranges::max_element(hunts, {}, &Hunt::xp_per_hour);
    if (hunt.xp_per_hour() <= best + 1.0) continue;
    best = hunt.xp_per_hour();
    out.add(kSkill, std::string(kMethod) + " (" + str(hunt.monster) + ")", best, level, guess(), kTask);
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::bounty
