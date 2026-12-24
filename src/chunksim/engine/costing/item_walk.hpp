// What an item costs in hours, by the cheapest route there is.
//
// Port of the walk in `costing/estimate`: `_item_hours`, `_settle`,
// `_best_route` and every route under them.
//
// **A fixpoint over a table, with no depth bound that prices anything.** A
// route closing on a key still being priced reads last round's answer for it,
// so a cycle is a discarded path and never a discarded item. When a round
// ends, whatever read an answer that has since moved is thrown out and priced
// again.
//
// Three things here look like style and are answers:
//
// - **The first route at the minimum wins.** Buckets clamp per source, so a
//   different tie-break moves a total. Nothing may be reordered or pruned on
//   anything but a strict `>`.
// - **A `Memo` outlives the walk that filled it.** Python swaps a walk's
//   tables while keeping its fixpoint, and what is already settled stays
//   settled, so the two are separate objects here too.
// - **"Has this answer moved" compares the text as well as the hours.** A
//   `Detail` holds what the sentence is made of and is only written out when
//   somebody reads it - but where two differ in their parts, `same` compares
//   the sentences, because that is what Python compared.
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include "costing/heuristics.hpp"
#include "model/chunkinfo.hpp"
#include "model/flat.hpp"

namespace chunksim::costing {

struct Route {
  enum class Kind : std::uint8_t { Drop, Shop, Spawn, Task };
  Kind kind;
  Sym category = kNoSym;  // the challenge category, for `Task`
  Sym provider = kNoSym;
};

// The export-wide half: the same for every walk over one export.
struct World {
  std::shared_ptr<const ChunkInfo> info;
  OMap<std::vector<Route>> item_sources;
  OMap<std::vector<Sym>> shop_locations;
};

struct KillRate {
  double value;
  bool defaulted;
};
struct Assignment {  // one master who can send you there
  double wait, count;
  Sym master, task;
};
// The quickest way `kills` of a task-only monster can be arranged: no master, no way.
std::pair<double, const Assignment*> on_task(const std::vector<Assignment>& masters, double kills, double kills_per_hour);

struct RaidItem {
  double seconds;
  Sym activity = kNoSym;
  Sym knob = kNoSym;
};
struct RecipeMaterial {
  Sym name;
  double quantity;
};
struct RecipeRow {
  Sym page, output, skill;
  double output_quantity, experience;
  std::optional<double> ticks;
  std::vector<RecipeMaterial> materials;
  int level = 1;
  Sym variant = intern("");
  // Zero is a claim about the clock rather than a duration: see `ticks_for`.
  bool timed() const { return ticks && *ticks > 0; }
};
using Recipes = OMap<std::vector<RecipeRow>>;  // by skill

struct WalkInputs {
  std::shared_ptr<const World> world;
  // Rates.
  OMap<double> currency_per_hour, action_seconds, harvest_yield, rarities;
  OMap<OMap<ShopPrice>> shop_prices;
  OMap<ShopPrice> conversion_fees;
  OMap<KillRate> monsters;
  OMap<double> run_seconds;  // for the places that are only ever a run
  OMap<Superior> superiors;
  OMap<bool> boss_monsters, slayer_monsters;
  // This map.
  OMap<bool> available, reachable_lower, unlocked_chunks;
  OMap<OMap<bool>> reachable_sections;
  OMap<std::vector<Assignment>> task_gates;
  OMap<double> superior_table, superior_rolls, herb_seconds, yield_seconds;
  OMap<RaidItem> raids;                      // by lower-cased item
  // By lower-cased output. This and `by_lower` are the same for every world
  // of a run, so they are shared rather than copied.
  std::shared_ptr<const OMap<std::vector<RecipeRow>>> recipes = std::make_shared<OMap<std::vector<RecipeRow>>>();
  OMap<std::pair<Sym, double>> made_experience;
  std::shared_ptr<const OMap<Sym>> by_lower = std::make_shared<OMap<Sym>>();
};

struct Priced;
struct Detail {
  enum class Kind : std::uint8_t {
    Text, Earn, Raid, Herbs, Yield, Spawn, Shop, Kill, KillStack, KillMany, Superior, SuperiorTable,
    Recipe, Dose
  };
  Kind kind = Kind::Text;
  Sym a = kNoSym, b = kNoSym, task = kNoSym;
  double x = 0, y = 0, z = 0, w = 0;
  const Priced* child = nullptr;
};

// One answer. **Owns nothing**: a walk makes tens of thousands and throws them
// all away together, so what one points at is its `Memo`'s to free.
struct Priced {
  double hours = 0;
  Detail detail;
  Sym source = kNoSym;
  std::array<Sym, 3> own_knobs{kNoSym, kNoSym, kNoSym};  // before the inputs'
  Sym paid_skill = kNoSym;                               // what the last step pays, where it pays
  double paid = 0;
  bool experience_last = false;                          // a recipe pays after its inputs
  bool traced = false;                                   // the inputs are part of the answer
  std::span<const std::pair<const Priced*, Sym>> inputs;  // with the name each was asked for by
  std::pmr::memory_resource* pool = std::pmr::new_delete_resource();

  std::string text() const;
  std::vector<Sym> knobs() const;
  std::span<const std::pair<Sym, double>> experience() const;

 private:
  mutable std::span<const std::pair<Sym, double>> experience_;
  mutable bool experienced_ = false;
};
static_assert(std::is_trivially_destructible_v<Priced>);
bool same(const Priced* a, const Priced* b);

// --- what has been settled ----------------------------------------------------

struct ItemRoute {
  const char* route = "";
  Sym provider = kNoSym;
  const Priced* priced = nullptr;
};

struct Key {
  Sym item;
  double quantity;
  bool amortise, trace;
  bool operator==(const Key&) const = default;
};
struct KeyHash {
  std::size_t operator()(const Key& key) const {
    std::uint64_t bits = std::bit_cast<std::uint64_t>(key.quantity);
    bits ^= (std::uint64_t{key.item} << 2 | std::uint64_t{key.amortise} << 1 | std::uint64_t{key.trace}) * 0x9E3779B97F4A7C15ull;
    bits ^= bits >> 32;
    return static_cast<std::size_t>(bits * 0xD6E8FEB86659FD93ull);
  }
};
using KeyId = std::uint32_t;

class Memo {
 public:
  struct State {
    Key key;
    const Priced* settled = nullptr;
    const Priced* belief = nullptr;
    const Priced* read = nullptr;
    bool is_settled = false, active = false, was_read = false, stale = false;
    std::vector<KeyId> readset;  // sorted
  };
  struct Leaf {
    const Priced* priced = nullptr;
    std::int64_t at = -1;
  };

  KeyId id(const Key& key) {
    const auto [id, fresh] = ids_.try_emplace(key, static_cast<KeyId>(states.size()));
    if (fresh) states.push_back(State{.key = key, .readset = {}});
    return *id;
  }
  Priced& make() {
    Priced& out = *std::pmr::polymorphic_allocator<>(&pool_).new_object<Priced>();
    out.pool = &pool_;
    return out;
  }
  // `items`, kept as long as the answers are.
  template <class T>
  std::span<const T> keep(std::span<const T> items) {
    if (items.empty()) return {};
    T* held = std::pmr::polymorphic_allocator<>(&pool_).allocate_object<T>(items.size());
    std::ranges::uninitialized_copy(items, std::span(held, items.size()));
    return {held, items.size()};
  }

  std::vector<State> states;  // moves as it grows: index it again after anything that asks for another
  std::vector<KeyId> reads;
  std::vector<KeyId> dependents;  // everything holding a readset
  std::vector<std::vector<KeyId>> pending;
  std::size_t active = 0;
  FlatMap<Key, Leaf, KeyHash> leaves;

 private:
  FlatMap<Key, KeyId, KeyHash> ids_;
  std::pmr::monotonic_buffer_resource pool_{std::size_t{1} << 16};
};
std::shared_ptr<Memo> make_memo();

class ItemWalk {
 public:
  ItemWalk(std::shared_ptr<const WalkInputs> inputs, std::shared_ptr<Memo> memo);
  ~ItemWalk();
  // Null where there is no route. The answer lives as long as the memo.
  const Priced* hours(Sym item, double quantity, bool amortise, bool trace);
  Sym resolve(Sym item);
  // The best chance and the best yield a kill has of an item, which need not
  // be the same row's.
  std::optional<std::pair<double, double>> drop_rates(Sym monster, Sym item);
  // What one kill yields of each of several items.
  std::vector<double> pooled_yields(Sym monster, const std::vector<Sym>& wanted);
  // Every way to come by one of `item`, the quickest first - where `hours`
  // answers with the first of these alone.
  std::vector<ItemRoute> routes(Sym item);
  // One of those routes with its materials traced, or null for one that has
  // none to show: only a `make` and a `recipe` are made out of anything.
  const Priced* candidate(Sym item, std::string_view route, Sym provider);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// "1,234-5,678 (noted)" -> their mean; nothing where it is not a quantity.
std::optional<double> parse_quantity(std::string_view raw);

}  // namespace chunksim::costing
