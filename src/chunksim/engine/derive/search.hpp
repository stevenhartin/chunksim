// World-wide fuzzy search across items, monsters, NPCs, objects, shops and tasks.
//
// Unlike `sources.py`'s `SourceIndex` (which only knows chunks you've already
// unlocked), this indexes the *entire* chunkinfo export - every route by which
// an item can be obtained, and every chunk an entity appears in - so a query
// can answer "where would I get this" as well as "do I have this yet".
//
// Item acquisition is spread across five routes in the export, and this module
// covers all of them (verified against the real export: monster drops alone
// account for 1,640 of 5,962 distinct items; `skillItems` - Slayer, Fishing,
// Thieving, ... - adds 882 more that appear nowhere else; challenge `Output`
// adds a further 2,347 crafted/cooked/smithed items unobtainable any other
// way):
//
// - `drops[monster][drop][quantity]` - monster kills, expanded through
//   `codeItems.dropTables` when `drop` names a table rather than a literal
//   item (the same expansion `sources.py` does for the unlocked case).
// - `skillItems[skill][activity][drop][quantity]` - non-combat-drop skilling
//   sources, entirely separate from `drops`. `activity` is *not* reliably a
//   monster - for Mining it's a rock/object ("Gem rocks"), for Fishing a
//   fishing spot (an NPC, oddly - "Fish shoal"), for Slayer it usually is a
//   monster ("Aquanite") - so resolving its location tries Monster/NPC/Object
//   in turn rather than assuming one category.
// - `shopItems[shop]` - shop stock (1,385 items). `HAND_SHOP_SOURCES` adds one more by hand, for a shop the export never states exists at all - see its own docstring.
// - `HAND_TASK_SOURCES` adds one more, for a challenge that produces an item and states no `Output` for it to be found under - see its own docstring.
// - a chunk's (or chunk section's) `Spawn` block - fixed ground spawns (357
//   items); the spawn's own chunk-section *is* its location, so this route
//   needs no further lookup.
// - a challenge's `Output` field - crafted/cooked/smithed/produced items,
//   keyed by the producing challenge rather than a place at all; "available"
//   for this route means the challenge is currently valid, not that some
//   chunk is unlocked. **A second, `shop`-routed copy is added wherever the
//   challenge's own `Source` says `"shop"`** - 46 of them, a real shop upstream
//   itself flags as one even where its `Output` names a loot table rather than
//   an item (`~|Castle Wars Ticket Exchange|~`'s is `Castle Wars tickets
//   loot`). That distinction is what lets `estimate._route_hours` price the
//   item as a deterministic purchase instead of as a roll of a table that was
//   never really random - see `costing/heuristics.DEFAULT_SHOP_PRICES` for the
//   one shop this currently prices; the other 45 gain the route for free and
//   price nothing until their own figures are supplied.
//
// Because `sources.py` covers only 3 of those 5 routes, **this module's
// availability marking is a strict superset of `chunksim sources`'s**: a query can
// report an item available that `chunksim sources` would never list. "Abyssal whip"
// is the concrete case - a `skillItems.Slayer` drop appearing nowhere in
// `drops`.
//
// Entity locations (`Monster`/`NPC`/`Object`/`Shop`/`Spawn` blocks) are read
// directly off `chunkinfo.json`'s `chunks`, walking both the top-level block
// and every `Sections[n]` block - 505 of 2,222 chunks nest their contents
// there instead (see `sections.py`).
//
// Fuzzy matching is a small stdlib ladder (exact, prefix, substring, then
// `difflib.SequenceMatcher` for typos) - no new dependency, and it resolves
// real cases cleanly: "abyssal whip" and bare "whip" both find "Abyssal whip";
// "rune platebdy" (typo) still finds "Rune platebody". Names are normalised
// first (`~|...|~` markup and `#`/`_` variant separators stripped), since
// 11,614 of 14,692 challenge names carry that markup and would otherwise never
// match a plain-language query.
#pragma once
#include <array>
#include <unordered_set>

#include "derive/pipeline.hpp"

namespace chunksim {

struct ItemSource {
  Sym route = kNoSym;  // `shop`, `drop`, `spawn`, `task:<category>` or a skill
  Sym name = kNoSym;
};
struct WorldIndex {
  OMap<std::vector<ItemSource>> item_sources;
  OMap<OMap<std::vector<Sym>>> locations;  // entity category -> name -> places, sorted
  OMap<Sym> chunk_names;
  std::unordered_set<Sym> bosses;
  std::shared_ptr<const ChunkInfo> info;
  const std::vector<Sym>& places(std::string_view category, Sym name) const;
  const std::vector<Sym>& entity_locations(Sym name) const;
};
WorldIndex build_world_index(std::shared_ptr<const ChunkInfo> info);

// Two sources upstream leaves out of the export and names by hand.
struct HandSource {
  const char *item, *route, *name;
};
const std::vector<HandSource>& hand_sources();

std::string normalise(std::string_view name);
// `difflib.SequenceMatcher(None, a, b).ratio()`, over code points.
double sequence_ratio(std::string_view a, std::string_view b);
std::vector<std::string> rank(std::string_view query, const std::vector<std::string>& candidates,
                              std::size_t limit);

struct LocationHit {
  Sym place = kNoSym;
  bool available = false;
};
struct SourceHit {
  ItemSource source;
  bool available = false;
  std::vector<LocationHit> locations;
};
struct SearchHit {
  std::string_view type;
  Sym name = kNoSym;
  bool available = false;
  std::vector<SourceHit> sources;      // an item's
  std::vector<LocationHit> locations;  // an entity's
  std::vector<Sym> provides;
  bool boss = false;                   // a monster's
  Sym category = kNoSym;               // a task's
};
inline constexpr std::array<std::string_view, 6> kSearchTypes{"item", "monster", "npc", "object", "shop", "task"};

struct SearchScope {
  const Dict* unlocked = &kEmptyDict;
  const Derived* derived = nullptr;
  std::vector<std::string> types;  // empty means every one
  long long limit = 10;
};
std::vector<SearchHit> search(const WorldIndex& world, std::string_view query, const SearchScope& scope);

}  // namespace chunksim
