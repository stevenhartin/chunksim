// Courier tasks: a maximum-ratio cycle over the ports a map can sail between.
//
// **The one Sailing method whose rate is a property of the map's shape rather
// than of an action.** A courier task is a crate carried from one port's ledger
// table to another's, and `remote/courier.py` scrapes all 432 of them with the
// coordinates that place their thirty ports. What this module does with them is
// decide which *circuit* of ports pays best, gate it on what the map holds, and
// turn that into an hourly figure.
//
// ### The experience law, which is measured rather than assumed
//
// `Courier tasks` says only that experience is "based on distance travelled",
// and that a task whose cargo is somewhere other than its notice board "will give
// double the experience" - the round trip the board implies rather than the one
// leg you sail. Both halves check out against the table:
//
// - The **doubling is exact.** Every port pair carrying both shapes pays the
//   displaced one exactly twice the plain one, to the rounding.
// - **Within a level band, base experience is proportional to sea distance.**
//   Regressed against the BFS hop count below, the median within-band `r` is
//   **0.978** across the twenty bands with six or more tasks. Against
//   straight-line distance it is 0.60 - routing round land is what makes it fit,
//   which is the evidence that the "distance travelled" the wiki means is the
//   sailing distance and not the map's.
//
// So a task's experience already carries its distance, and the only thing left to
// model is time.
//
// ### The route optimisation reduces to a maximum, and that is the finding
//
// This looks like a travelling-salesman problem and is not one, for two reasons
// that are both properties of the game rather than simplifications:
//
// - **The notice board is always either the cargo location or the destination** -
//   all 432 rows, no exceptions - so taking a task never costs a detour. Whichever
//   shape it is, its board sits on the leg you were going to sail anyway, and a
//   circuit is not needed to reach the boards that supply it.
// - **Repositioning is free.** `Boat#Teleportation` summons your boat to any
//   dock, which is why the optimisation guide calls a lesser teleport focus
//   "essential". So a leg can be run again without sailing back.
//
// A cycle's experience per second is a weighted mean of its legs', so it can
// never beat the best leg in it; and with a free return, the best leg is
// attainable on its own. `best_leg` is therefore the exact answer to "which route
// pays best", not an approximation of one - and a cycle solver over the same legs
// would return a strictly worse number for a route the player need not take.
//
// **What the circuits in the guide are for is supply, which is not geometry.**
// No leg carries more than one displaced task - 271 distinct legs, at most three
// tasks on any and at most one of those displaced - so a board cannot keep
// offering the same delivery, and the guide's answer is task storing and counting
// board resets rather than a better route. That is the gap between this model and
// a real player, and it is stated rather than fitted: the model prices somebody
// who always has the task its best leg wants.
//
// ### The sea, and what "the chunks in between" means here
//
// A port is a chunk, and sailing between two of them needs the water in between.
// `navigable_chunks` is upstream's own `rollingChunks['ocean']` plus every chunk
// declaring a `W` section, and `sea_hops` is a breadth-first search over **grid
// adjacency** between those chunks, restricted to the ones this map has unlocked.
//
// **Grid adjacency rather than the `sections` branch**, which is the one thing
// here that is not a port of upstream. That branch is walking connectivity: taken
// as a sailing graph it breaks the water into 56 components and cannot get a boat
// from Port Sarim to Lunar Isle at all. Grid adjacency over the same chunks is one
// component of 799 containing all twenty-two of upstream's ports, which is what
// open water should look like. Upstream does not model the sea between ports -
// `Complete ~|courier tasks|~` is gated on `PortTaskLocations[+]x2` and nothing
// else - so requiring the crossing is stricter than upstream, deliberately: a
// chunk map that owns two ports and none of the water between them cannot sail.
//
// ### The ports, from two sources that agree
//
// A **notice board** port is upstream's own `Take ~|port tasks|~ from X`
// challenge, which carries the chunk, the Sailing level and any quest, so its
// validity is the whole gate. Upstream has twenty-two of the wiki's twenty-three.
// A **ledger-only** port has no board and no upstream challenge - seven of them,
// Hosidius and Entrana among others - and is reachable when its chunk is
// unlocked. Where both sources speak they agree: the module's coordinate reduces
// to upstream's chunk on 17 of 22, and the five that differ are ports straddling
// a chunk boundary where upstream picked the board's side.
//
// ### The two constants, and what they cost
//
// `SECONDS_PER_HOP` and `TASK_SECONDS` are **fitted, not published**. Nothing
// anywhere states how long a chunk of open water takes or what a crate costs to
// collect and deposit, and the only quantitative anchor is the optimisation
// guide's "around 200k/hr" for a good route - one number against two unknowns.
// They are pinned by requiring that the ceiling map at level 99 reads
// `PUBLISHED_XP_PER_HOUR`, and that the cycle the model then picks is one the
// guide itself names. That second condition is a check on a *ranking* rather than
// a number, which is the most this evidence supports.
//
// So **every band is a `GUESS`** - `costing/tempoross.py`'s rule, twice over -
// and the figure should be read as "how much worse is this map's port set than a
// complete one", which the model answers well, rather than as a clock.
//
// **What is deliberately not modelled**: the guide is almost entirely about board
// management - task storing, counting board resets, cancelling through the
// captain's log - and its 200k assumes teleport-focus facilities on several
// boats, optimal crew, keg drinks and portal tech. None of that is geometry and
// none of it is here. The model prices a player who always has the tasks its
// cycle wants, which is the ceiling that board management chases.
//
// Pure: the valid set, the unlocked chunks and the scraped table, all handed in.
#include "costing/activities.hpp"

namespace chunksim::costing::courier {
namespace {

constexpr const char* kSkill = "Sailing";
// Upstream's own primary challenge for the activity.
constexpr const char* kTask = "Complete ~|courier tasks|~";
// What a band calls it.
constexpr const char* kMethod = "courier tasks";
// Upstream's per-port challenge, whose validity is the board gate.
constexpr const char* kBoardTask = "Take ~|port tasks|~ from {port}";
// How many tasks can be held at once, from `Courier tasks`' own table.
// **Published**, and the one part of the stacking that is not a guess.
const std::vector<std::pair<int, int>> kTaskSlots = {{1, 1}, {7, 2}, {28, 3}, {56, 4}, {84, 5}};
// The optimisation guide's figure for a good route on a complete map:
// "these tasks give 200k/h+ if not around that mark". The two constants below
// are fitted to reproduce it at the ceiling.
constexpr double kPublishedXpPerHour = 200000.0;
// Seconds a task costs beyond the sailing: taking it, collecting its crates,
// loading, unloading and depositing. **Fitted**, and the term that stops the
// model preferring one-hop legs between adjacent ports.
constexpr double kTaskSeconds = 26.1;
constexpr double kSecondsPerHour = 3600.0;

// How many tasks can be held at `level`, per the published table.
int slots_at(int level) {
  int most = 0;
  for (const auto& [gate, slots] : kTaskSlots)
    if (level >= gate) most = std::max(most, slots);
  return most;
}

struct Leg {
  Sym origin, destination;
  int hops, experience, tasks;
  double seconds() const { return hops * kSecondsPerHop + tasks * kTaskSeconds; }
};
struct Task {
  int level, experience;
  Sym notice_board, cargo, destination;
};

// The scraped table as `Task`s.
std::vector<Task> tasks_from(const Dict& blob) {
  std::vector<Task> found;
  if (const Value* rows = get(blob, "tasks"); rows != nullptr && rows->as_list() != nullptr)
    for (const Value& row : *rows->list)
      if (row.as_dict() != nullptr) {
        const auto name = [&](const char* field) { return get(*row.dict, field)->s; };
        const auto count = [&](const char* field) { return static_cast<int>(get(*row.dict, field)->num()); };
        found.push_back({count("level"), count("experience"), name("notice_board"), name("cargo"), name("destination")});
      }
  return found;
}

// A chunk's number, or -1 for a named area.
int number_of(Sym chunk) {
  const std::string& name = str(chunk);
  const bool plain = !name.empty() && name.size() < 9 && std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; });
  return plain ? std::stoi(name) : -1;
}

// Every chunk a boat can be in: upstream's ocean group plus any chunk
// declaring a `W` section, which is how a coastal chunk carries its water.
std::unordered_set<int> navigable_chunks(const ChunkInfo& info) {
  std::unordered_set<int> found;
  if (const Value* ocean = get(mapping(info.data(), "rollingChunks"), "ocean")) {
    if (ocean->as_list() != nullptr)
      for (const Value& chunk : *ocean->list) found.insert(chunk.is_str() ? number_of(chunk.s) : -1);
    if (ocean->as_dict() != nullptr)
      for (const auto& [chunk, _] : *ocean->dict) found.insert(number_of(chunk));
  }
  for (const ChunkSections& entry : info.sections())
    if (std::ranges::any_of(entry.sections, &SectionDef::water)) found.insert(number_of(entry.chunk));
  found.erase(-1);
  return found;
}

// Every sailing leg this map can run, with its best cargo.
//
// A task counts when its level is met, its board is a reachable board port,
// both its ends are reachable ports, and there is a sea route between them
// through chunks the map holds.
std::vector<Leg> legs_for(const std::vector<Task>& tasks, const OMap<Port>& ports, const Reach& reach,
                          const std::unordered_map<Sym, Hops>& distances, int level) {
  OMap<OMap<std::vector<int>>> grouped;
  std::vector<std::pair<Sym, Sym>> order;
  for (const Task& task : tasks) {
    if (task.level > level || !reach.boards.contains(task.notice_board)) continue;
    if (!reach.usable.contains(task.cargo) || !reach.usable.contains(task.destination)) continue;
    const Hops& from = distances.at(task.cargo);
    const auto hops = from.find(ports.find(task.destination)->chunk);
    if (hops == from.end() || hops->second <= 0) continue;
    std::vector<int>& held = grouped[task.cargo][task.destination];
    if (held.empty()) order.emplace_back(task.cargo, task.destination);
    held.push_back(task.experience);
  }
  std::vector<Leg> found;
  for (const auto& [origin, destination] : order) {
    std::vector<int>& paid = grouped[origin][destination];
    std::ranges::sort(paid, std::greater{});
    const int taken = std::min(slots_at(level), static_cast<int>(paid.size()));
    int experience = 0;
    for (int at = 0; at < taken; ++at) experience += paid[at];
    found.push_back({origin, destination, distances.at(origin).at(ports.find(destination)->chunk), experience, taken});
  }
  return found;
}

// The leg paying the most experience a second, or nothing for no route.
//
// The whole optimisation - see the module docstring for why a circuit cannot
// beat this and does not need to.
std::optional<Leg> best_leg(const std::vector<Leg>& legs) {
  std::optional<Leg> chosen;
  for (const Leg& leg : legs)
    if (leg.seconds() > 0 && (!chosen || leg.experience / leg.seconds() > chosen->experience / chosen->seconds()))
      chosen = leg;
  return chosen;
}

// `leg` as experience an hour.
double rate_of(const Leg& leg) {
  return leg.seconds() > 0 ? leg.experience * kSecondsPerHour / leg.seconds() : 0.0;
}

}  // namespace

// The scraped port table.
OMap<Port> ports_from(const Dict& blob) {
  OMap<Port> out;
  for (const auto& [name, row] : mapping(blob, "ports"))
    if (row.as_dict() != nullptr)
      if (const Value* chunk = get(*row.dict, "chunk")) {
        const Value* board = get(*row.dict, "board");
        out[name] = {std::stoi(chunk->is_str() ? str(chunk->s) : std::to_string(chunk->i)),
                     board != nullptr && board->truthy()};
      }
  return out;
}

Seas::Seas(const ChunkInfo& info, const Dict& held) {
  const std::unordered_set<int> navigable = navigable_chunks(info);
  for (const auto& [chunk, on] : held)
    if (on.truthy())
      if (const int at = number_of(chunk); at >= 0) {
        owned_.insert(at);
        if (navigable.contains(at)) open_.insert(at);
      }
}

Hops Seas::hops_from(int source) const {
  Hops seen;
  if (!open_.contains(source)) return seen;
  seen[source] = 0;
  std::vector<int> queue{source};
  for (std::size_t at = 0; at < queue.size(); ++at)
    for (const int step : {-256, 256, -1, 1})
      if (const int next = queue[at] + step; open_.contains(next) && seen.emplace(next, seen[queue[at]] + 1).second)
        queue.push_back(next);
  return seen;
}

// `(every reachable port, those with a usable notice board)`.
//
// **A board is upstream's gate and nothing else.** `Take ~|port tasks|~ from
// X` carries the chunk, the Sailing level and any quest, so its validity is
// the whole question and no level is compared here - `costing/wintertodt.py`'s
// reason. A ledger-only port has no such challenge and is reachable when its
// chunk is unlocked, which is the most the export says about it.
Reach reachable_ports(const OMap<Port>& ports, const Nested& valid, const Seas& seas) {
  Reach out;
  for (const auto& [name, port] : ports)
    if (port.board && offered(valid, kSkill, py::replace_all(kBoardTask, "{port}", str(name)))) {
      out.usable.insert(name);
      out.boards.insert(name);
    } else if (seas.holds(port.chunk)) {
      out.usable.insert(name);
    }
  return out;
}

// `{"Sailing": bands}`, one per level where the best route improves.
//
// Nothing at all unless upstream's own challenge is valid, which already
// asserts `PortTaskLocations[+]x2` - two ports with boards. This adds the
// crossing between them, which upstream does not model.
Methods methods(const Nested& valid, const Dict& held, const ChunkInfo& info, const Dict& blob) {
  Offers out;
  if (!offered(valid, kSkill, kTask)) return {};
  const std::vector<Task> tasks = tasks_from(blob);
  const OMap<Port> ports = ports_from(blob);
  if (tasks.empty() || ports.empty()) return {};
  const Seas seas(info, held);
  const Reach reach = reachable_ports(ports, valid, seas);
  if (reach.boards.size() < 2) return {};
  std::unordered_map<Sym, Hops> distances;
  for (const Sym name : reach.usable) distances[name] = seas.hops_from(ports.find(name)->chunk);
  std::set<int> levels;
  for (const Task& task : tasks) levels.insert(task.level);
  for (const auto& [slot, _] : kTaskSlots) levels.insert(slot);
  double best = 0.0;
  for (const int level : levels) {
    const auto chosen = best_leg(legs_for(tasks, ports, reach, distances, level));
    if (!chosen) continue;
    const double rate = rate_of(*chosen);
    if (rate <= best + 1.0) continue;
    best = rate;
    out.add(kSkill, std::string(kMethod) + " (" + str(chosen->origin) + " to " + str(chosen->destination) + ")", rate,
            level, guess(), kTask);
  }
  return std::move(out.found);
}

}  // namespace chunksim::costing::courier
