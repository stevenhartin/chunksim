#include "costing/item_walk.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <tuple>

#include "model/pycompat.hpp"
#include "model/rates.hpp"

namespace chunksim::costing {
namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kShopTripSeconds = 30.0, kShopTripItems = 27.0, kWorldHopSeconds = 10.0;
constexpr double kSpawnPickupSeconds = 0.6, kSpawnHopsPerHour = 3600.0 / kWorldHopSeconds;
constexpr double kShopRestockCutoff = 3600.0;
// Only what is made out of something has materials to show.
constexpr std::array<std::string_view, 2> kDrillableRoutes{"make", "recipe"};
constexpr double kDominantShare = 0.99, kPackUnits = 100.0;
constexpr std::size_t kMaxActive = 64;
constexpr int kMaxRounds = 8;
// `gathering.PROFILES`: skills whose unguided, non-primary outputs are refused.
constexpr const char* kGathering[] = {"Woodcutting", "Mining", "Fishing", "Hunter", "Thieving"};

std::string whole(double value) { return py::fixed(value, 0, true); }
using py::general;

// A challenge's materials as it names them, `*` and all.
std::vector<Sym> materials_of(const Challenge& c) {
  std::vector<Sym> out;
  if (const Value* refs = get(*c.raw, "Items"); refs != nullptr && refs->as_list() != nullptr)
    for (const Value& ref : *refs->list)
      if (ref.is_str()) out.push_back(ref.s);
  return out;
}
std::string unmarked(Sym material) { return py::replace_all(str(material), "*", ""); }

// How many of its output one go at a challenge hands over: a pack holds a
// hundred, unless what comes out is a roll on a table.
double pack_units(const Challenge& c) {
  if (c.output == kNoSym || str(c.output).ends_with(" loot")) return 1.0;
  const bool pack = std::ranges::any_of(
      materials_of(c), [](Sym material) { return py::lower(py::strip(unmarked(material))).ends_with(" pack"); });
  return pack ? kPackUnits : 1.0;
}

// `Attack potion(2)` -> (`Attack potion`, 2).
std::optional<std::pair<std::string, int>> dose_of(const std::string& name) {
  if (name.size() < 4 || name.back() != ')' || name[name.size() - 3] != '(') return std::nullopt;
  const char digit = name[name.size() - 2];
  if (digit < '1' || digit > '4') return std::nullopt;
  return std::pair(name.substr(0, name.size() - 3), digit - '0');
}

KillRate base_kills(const WalkInputs& in, Sym monster) {
  if (const KillRate* found = in.monsters.find(monster)) return *found;
  if (in.boss_monsters.contains(monster)) return {20.0, true};
  return {in.slayer_monsters.contains(monster) ? 60.0 : 150.0, true};
}
// A table can be keyed by the raid itself, which nothing gives a kill rate for: its run stands in.
double provider_kills_per_hour(const WalkInputs& in, Sym provider) {
  const KillRate rate = base_kills(in, provider);
  const double* run = rate.defaulted ? in.run_seconds.find(provider) : nullptr;
  return run != nullptr && *run != 0 ? 3600.0 / *run : rate.value;
}
Sym provider_knob(const WalkInputs& in, Sym provider) {
  return intern((in.run_seconds.contains(provider) ? "runs/" : "monsters/") + str(provider));
}

// One monster that drops an item, with everything about it settled but how many are wanted.
struct KillFact {
  std::int64_t at;
  Sym provider;
  double chance, per_kill, kph;
  const std::vector<Assignment>* masters;
  Sym knob = kNoSym;
};
double kills_for(double chance, double per_kill, double quantity, bool amortise) {
  return amortise ? quantity / per_kill : std::max(1 / chance, quantity / per_kill);
}
std::pair<double, const Assignment*> fact_hours(const KillFact& fact, double quantity, bool amortise) {
  const double kills = kills_for(fact.chance, fact.per_kill, quantity, amortise);
  if (fact.masters == nullptr) return {kills / fact.kph, nullptr};
  return on_task(*fact.masters, kills, fact.kph);
}

}  // namespace

std::pair<double, const Assignment*> on_task(const std::vector<Assignment>& masters, double kills, double kph) {
  double best = kInf;
  const Assignment* won = nullptr;
  for (const Assignment& master : masters) {
    const double hours = std::max(1.0, kills / master.count) * (master.wait + master.count / kph);
    if (hours < best) {
      best = hours;
      won = &master;
    }
  }
  return {best, won};
}

std::optional<double> parse_quantity(std::string_view raw) {
  std::string cleaned;
  for (std::size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] == '(')
      if (const std::size_t close = raw.find(')', i); close != std::string_view::npos) {
        i = close;
        continue;
      }
    if (raw[i] != ',') cleaned.push_back(raw[i]);
  }
  std::vector<double> numbers;
  std::string_view rest = py::strip(cleaned);
  if (rest.empty()) return std::nullopt;
  for (;;) {
    const std::size_t dash = rest.find('-');
    if (const std::string_view part = py::strip(rest.substr(0, dash)); !part.empty()) {
      const auto number = py::parse_float(part);
      if (!number || *number < 0) return std::nullopt;
      numbers.push_back(*number);
    }
    if (dash == std::string_view::npos) break;
    rest.remove_prefix(dash + 1);
  }
  if (numbers.empty()) return std::nullopt;
  return py::sum(numbers) / static_cast<double>(numbers.size());
}

// --- answers ----------------------------------------------------------------

std::string Priced::text() const {
  using Kind = Detail::Kind;
  const Detail& d = detail;
  const auto on_task = [&](std::string text) {
    return d.task == kNoSym ? text : text + " on " + str(d.task) + " task";
  };
  const auto many = [](double quantity) { return quantity > 1 ? ", " + whole(quantity) + "x" : std::string(); };
  switch (d.kind) {
    case Kind::Text: return str(d.a);
    case Kind::Earn: return "earn " + whole(d.x) + " " + str(d.a);
    case Kind::Raid: return (d.b == kNoSym ? "raid" : py::lower(str(d.b))) + ": " + whole(d.x) + " " + str(d.a);
    case Kind::Herbs: return "herb supply: " + whole(d.x) + " " + str(d.a);
    case Kind::Yield: return "yield: " + whole(d.x) + " " + str(d.a);
    case Kind::Spawn:
      return "spawn: " + str(d.a) + many(d.x) + " (" + general(d.y) + " per hop, " + whole(d.z) + "/hr)";
    case Kind::Shop:
      return "shop: " + str(d.a) + many(d.x) + " (" + whole(d.y) + "s earning + " + whole(d.z) + "s travel" +
             (d.w > 0 ? " + " + whole(d.w) + "s hops" : "") + ")";
    case Kind::Kill: return on_task(str(d.a) + " at 1/" + whole(d.x) + ", " + general(d.y) + "/hr");
    case Kind::KillStack:
      return on_task(str(d.a) + ": " + py::fixed(d.z, 1, true) + "/drop at 1/" + whole(d.x) + ", " + general(d.y) + "/hr");
    case Kind::KillMany: return on_task(str(d.a) + " x" + whole(d.x) + " kills, " + general(d.y) + "/hr");
    case Kind::Superior:
      return str(d.a) + " (superior) <- " + str(d.b) + " at 1/" + whole(d.x) + ", drop 1/" + whole(d.y);
    case Kind::SuperiorTable:
      return "superior table under " + str(d.a) + ", " + py::fixed(d.x, 1, true) + " rolls at 1 table roll per " +
             whole(d.y) + "h";
    case Kind::Recipe: return "make " + str(d.a) + " from " + str(d.b);
    case Kind::Dose: return whole(d.x) + " of " + whole(d.y) + " doses: " + d.child->text();
  }
  return {};
}

namespace {
void collect_knobs(const Priced& priced, std::vector<Sym>& out) {
  for (const Sym knob : priced.own_knobs)
    if (knob != kNoSym && std::ranges::find(out, knob) == out.end()) out.push_back(knob);
  if (priced.detail.child != nullptr) collect_knobs(*priced.detail.child, out);
  for (const auto& [input, _] : priced.inputs) collect_knobs(*input, out);
}
bool same_detail(const Detail& a, const Detail& b) {
  return a.kind == b.kind && a.a == b.a && a.b == b.b && a.task == b.task && a.x == b.x && a.y == b.y &&
         a.z == b.z && a.w == b.w && a.child == b.child;
}
}  // namespace

std::vector<Sym> Priced::knobs() const {
  std::vector<Sym> out;
  collect_knobs(*this, out);
  return out;
}

std::span<const std::pair<Sym, double>> Priced::experience() const {
  if (experienced_) return experience_;
  std::size_t count = paid_skill != kNoSym;
  if (detail.child != nullptr) count += detail.child->experience().size();
  for (const auto& [input, _] : inputs) count += input->experience().size();
  if (count != 0) {
    auto* held = std::pmr::polymorphic_allocator<>(pool).allocate_object<std::pair<Sym, double>>(count);
    auto* next = held;
    const auto put = [&](const std::pair<Sym, double>& entry) { std::construct_at(next++, entry); };
    if (paid_skill != kNoSym && !experience_last) put({paid_skill, paid});
    if (detail.child != nullptr) std::ranges::for_each(detail.child->experience(), put);
    for (const auto& [input, _] : inputs) std::ranges::for_each(input->experience(), put);
    if (paid_skill != kNoSym && experience_last) put({paid_skill, paid});
    experience_ = {held, count};
  }
  experienced_ = true;
  return experience_;
}

bool same(const Priced* a, const Priced* b) {
  if (a == b) return true;
  if (a == nullptr || b == nullptr) return false;
  if (a->hours != b->hours || a->source != b->source) return false;
  if (!same_detail(a->detail, b->detail) && a->text() != b->text()) return false;
  const bool a_children = a->traced && !a->inputs.empty(), b_children = b->traced && !b->inputs.empty();
  if (a_children != b_children) return false;
  if (a_children) {
    if (a->inputs.size() != b->inputs.size()) return false;
    for (std::size_t i = 0; i < a->inputs.size(); ++i)
      if (a->inputs[i].second != b->inputs[i].second || !same(a->inputs[i].first, b->inputs[i].first)) return false;
  }
  return a->knobs() == b->knobs() && std::ranges::equal(a->experience(), b->experience());
}

std::shared_ptr<Memo> make_memo() { return std::make_shared<Memo>(); }

// --- the walk -----------------------------------------------------------------

struct ItemWalk::Impl {
  std::shared_ptr<const WalkInputs> in_;
  std::shared_ptr<Memo> memo_;
  const WalkInputs& in;
  Memo& memo;
  const ChunkInfo& info;

  struct Rates { double chance, per_kill; };
  struct DropRow {
    Sym name;
    const Dict* table;
    std::vector<std::pair<double, double>> rolls;  // chance, stack
  };
  // A route that is no ordinary kill, with everything about it settled but how
  // many are wanted. One that is shut is never listed.
  struct Live {
    std::int64_t at = 0;
    Route::Kind kind;
    Sym provider, source, asked = kNoSym;              // `asked`: the route's own name for it
    std::array<Sym, 2> knobs{kNoSym, kNoSym};
    double each = 0, per_hour = 0;                     // a shop's seconds, a spawn's count; its rate
    std::optional<double> stock = {};                  // a shop's
    double spawn_rate = 0, chance = 0, per_kill = 0;   // a superior's
    const std::vector<Assignment>* masters = nullptr;  // where it is only met on task
    Sym base = kNoSym;
  };
  // A material: the name it was asked for by, and the item that is.
  struct Wanted { Sym name, item; };
  struct Task {
    std::int64_t at;
    Sym provider;
    bool refused, other_output;
    Sym made;
    double units, action, conversion, yield;
    bool has_output, has_action;
    std::vector<Wanted> items;
    const std::pair<Sym, double>* paid;
    Sym knob, make;
  };
  struct Dose { Sym item; double doses; };
  struct Recipe {
    const RecipeRow* row;
    Sym source;
    std::vector<Wanted> materials;
  };
  // Everything about an item that does not depend on how many are wanted.
  struct Item {
    std::vector<Sym> family;
    const double* currency = nullptr;
    const RaidItem* raid = nullptr;
    double herbs = 0, yield = 0, superior_share = 0;
    bool reachable = false;
    std::vector<KillFact> facts;
    std::vector<Live> live;
    std::vector<Task> tasks;
    double dose = 0;
    std::vector<Dose> doses;
    std::vector<Recipe> recipes;
  };

  std::deque<Item> items;  // held by reference across the walk, so none may move
  FlatMap<Sym, const Item*, MixHash> item_at;
  FlatMap<Sym, Sym, MixHash> resolved;
  FlatMap<std::uint64_t, std::optional<Rates>, MixHash> drop_rates;
  std::unordered_map<Sym, std::vector<DropRow>> drop_rows;
  FlatMap<std::uint64_t, std::optional<double>, MixHash> currency_rates;
  FlatMap<Sym, bool, MixHash> open_locations, open_shops;
  FlatMap<std::uint64_t, Sym, MixHash> waits;
  std::vector<const Dict*> drop_tables_by_source;
  const Dict& tables;
  const Dict& families;

  Impl(std::shared_ptr<const WalkInputs> inputs, std::shared_ptr<Memo> shared)
      : in_(std::move(inputs)), memo_(std::move(shared)), in(*in_), memo(*memo_), info(*in.world->info),
        tables(mapping(info.code_items(), "dropTables")), families(mapping(info.code_items(), "itemsPlus")) {
    drop_tables_by_source.push_back(&mapping(info.data(), "drops"));
    for (const auto& [skill, _] : info.skill_items())
      drop_tables_by_source.push_back(&mapping(info.skill_items(), skill));
  }

  static std::uint64_t pair_key(Sym a, Sym b) { return std::uint64_t{a} << 32 | b; }

  Sym resolve(Sym item) {
    if (const Sym* held = resolved.find(item)) return *held;
    const Sym lowered = find_sym(py::lower(py::strip(str(item))));
    const Sym* found = lowered == kNoSym ? nullptr : in.by_lower->find(lowered);
    return *resolved.try_emplace(item, found == nullptr ? item : *found).first;
  }

  // --- rates ---

  std::optional<double> probability(const Value& raw) const {
    const std::string text = rates::py_str(raw);
    const double ratio = rates::parse_ratio(std::string_view(text).substr(0, text.find('@')));
    if (!std::isnan(ratio)) return 0 < ratio && ratio <= 1 ? std::optional(ratio) : std::nullopt;
    const Sym word = find_sym(py::lower(py::strip(text)));
    const double* known = word == kNoSym ? nullptr : in.rarities.find(word);
    return known == nullptr ? std::nullopt : std::optional(*known);
  }

  const std::vector<DropRow>& rows(Sym monster) {
    const auto it = drop_rows.find(monster);
    if (it != drop_rows.end()) return it->second;
    std::vector<DropRow> out;
    for (const Dict* source : drop_tables_by_source)
      for (const auto& [name, quantities] : mapping(*source, monster)) {
        if (quantities.as_dict() == nullptr) continue;
        DropRow row{name, nullptr, {}};
        if (const Value* table = tables.find(name)) row.table = table->as_dict();
        for (const auto& [count, raw] : *quantities.dict)
          if (const auto chance = probability(raw)) {
            const double stack = parse_quantity(str(count)).value_or(0.0);
            row.rolls.emplace_back(*chance, stack != 0 ? stack : 1.0);
          }
        out.push_back(std::move(row));
      }
    return drop_rows.emplace(monster, std::move(out)).first->second;
  }

  std::optional<Rates> rates_for(Sym monster, Sym item) {
    const std::uint64_t key = pair_key(monster, item);
    if (const auto* held = drop_rates.find(key)) return *held;
    std::optional<Rates> best;
    for (const DropRow& row : rows(monster)) {
      std::optional<double> within;
      if (row.name != item) {
        const Value* raw = row.table == nullptr ? nullptr : row.table->find(item);
        if (raw != nullptr && raw->type != Value::Type::Null) within = probability(*raw);
        if (!within) continue;
      }
      for (const auto& [roll, stack] : row.rolls) {
        const double chance = within ? roll * *within : roll;
        const Rates found{chance, chance * stack};
        best = best ? Rates{std::max(best->chance, found.chance), std::max(best->per_kill, found.per_kill)} : found;
      }
    }
    return *drop_rates.try_emplace(key, best).first;
  }

  std::optional<double> currency_rate(Sym currency, Sym shop) {
    const std::uint64_t key = pair_key(currency, shop);
    if (const auto* held = currency_rates.find(key)) return *held;
    std::optional<double> out;
    const std::string qualified = shop == kNoSym ? std::string() : str(shop) + ":" + str(currency);
    if (const Sym sym = qualified.empty() ? kNoSym : find_sym(qualified); sym != kNoSym)
      if (const double* rate = in.currency_per_hour.find(sym)) out = *rate;
    if (!out)
      if (const double* rate = in.currency_per_hour.find(currency)) out = *rate;
    if (!out) {
      const std::string first = py::lower(qualified), second = py::lower(str(currency));
      for (const auto& [name, rate] : in.currency_per_hour)
        if (const std::string lowered = py::lower(str(name)); lowered == first || lowered == second) {
          out = rate;
          break;
        }
    }
    return *currency_rates.try_emplace(key, out).first;
  }

  bool location_open(Sym location) {
    if (const bool* held = open_locations.find(location)) return *held;
    const std::string& text = str(location);
    const std::size_t dash = text.find('-');
    const Sym chunk = find_sym(std::string_view(text).substr(0, dash));
    bool open = chunk != kNoSym && in.unlocked_chunks.contains(chunk);
    if (open && dash != std::string::npos) {
      const std::string_view section = std::string_view(text).substr(dash + 1);
      if (!section.empty() && section != "0") {
        const OMap<bool>* sections = in.reachable_sections.find(chunk);
        const Sym sym = find_sym(section);
        const bool* reached = sections == nullptr || sym == kNoSym ? nullptr : sections->find(sym);
        open = reached != nullptr && *reached;
      }
    }
    open_locations.try_emplace(location, open);
    return open;
  }
  bool shop_open(Sym shop) {
    if (const bool* held = open_shops.find(shop)) return *held;
    const std::vector<Sym>* locations = in.world->shop_locations.find(shop);
    const bool open = locations == nullptr || locations->empty() ||
                      std::ranges::any_of(*locations, [&](Sym at) { return location_open(at); });
    open_shops.try_emplace(shop, open);
    return open;
  }

  // --- once per item ---

  const Item& item_of(Sym item) {
    if (const Item* const* held = item_at.find(item)) return **held;
    Item& out = items.emplace_back();
    item_at.try_emplace(item, &out);
    const std::string& name = str(item);
    if (const Value* family = families.find(item); family != nullptr && family->as_list() != nullptr)
      for (const Value& member : *family->list)
        if (member.is_str()) out.family.push_back(member.s);
    if (const Value* family = families.find(item);
        family != nullptr && family->as_list() != nullptr && !family->list->empty())
      return out;
    out.currency = in.currency_per_hour.find(item);
    const Sym lowered = intern(py::lower(name));
    out.raid = in.raids.find(lowered);
    if (const double* v = in.herb_seconds.find(item)) out.herbs = *v;
    if (const double* v = in.yield_seconds.find(item)) out.yield = *v;
    if (const double* v = in.superior_table.find(item)) out.superior_share = *v;
    out.reachable = in.reachable_lower.contains(lowered);
    if (const std::vector<RecipeRow>* rows = in.recipes->find(lowered))
      for (const RecipeRow& row : *rows) {
        Recipe& made = out.recipes.emplace_back(&row, intern("recipe:" + str(row.output)));
        for (const RecipeMaterial& material : row.materials) made.materials.push_back({material.name, resolve(material.name)});
      }
    if (const auto dosed = dose_of(name)) {
      out.dose = dosed->second;
      for (int other = 1; other <= 4; ++other)
        if (other != out.dose)
          out.doses.push_back({intern(dosed->first + "(" + std::to_string(other) + ")"), static_cast<double>(other)});
    }
    if (const std::vector<Route>* sources = in.world->item_sources.find(item))
      for (std::size_t i = 0; i < sources->size(); ++i) add_source(out, item, (*sources)[i], static_cast<std::int64_t>(i));
    return out;
  }

  void add_source(Item& out, Sym item, const Route& route, std::int64_t at) {
    if (route.kind == Route::Kind::Task) {
      const ChalId id = info.find(route.category, route.provider);
      if (id != kNoChal && info.at(id).defined) out.tasks.push_back(task_of(item, route, info.at(id), at));
      return;
    }
    if (route.kind != Route::Kind::Drop) {
      if (!out.reachable) return;
      if (auto found = route.kind == Route::Kind::Spawn ? spawned(route.provider, item) : sold(route.provider, item)) {
        found->at = at, found->asked = route.provider;
        out.live.push_back(*found);
      }
      return;
    }
    if (!in.available.contains(route.provider)) {
      if (const Superior* superior = in.superiors.find(route.provider))
        if (auto found = superior_of(*superior, item)) {
          found->at = at, found->asked = route.provider;
          out.live.push_back(*found);
        }
      return;
    }
    const auto rates = rates_for(route.provider, item);
    if (!rates || rates->chance <= 0 || rates->per_kill <= 0) return;
    const double kph = provider_kills_per_hour(in, route.provider);
    if (kph <= 0) return;
    const std::vector<Assignment>* masters = in.task_gates.find(route.provider);
    if (masters != nullptr && masters->empty()) return;
    out.facts.push_back({at, route.provider, rates->chance, rates->per_kill, kph, masters, provider_knob(in, route.provider)});
  }

  std::optional<Live> spawned(Sym location, Sym item) {
    if (!location_open(location)) return std::nullopt;
    Live out{.kind = Route::Kind::Spawn, .provider = location, .source = intern("spawn:" + str(location))};
    out.each = spawn_count(location, item);
    out.per_hour = std::min(3600.0 / kSpawnPickupSeconds, kSpawnHopsPerHour * std::max(1.0, out.each));
    return out;
  }
  std::optional<Live> sold(Sym shop, Sym item) {
    const OMap<ShopPrice>* stockist = in.shop_prices.find(shop);
    const ShopPrice* entry = stockist == nullptr ? nullptr : stockist->find(item);
    if (entry == nullptr) return std::nullopt;
    const auto rate = currency_rate(entry->currency, shop);
    if (!rate || *rate <= 0 || !shop_open(shop)) return std::nullopt;
    if (entry->restock_seconds && *entry->restock_seconds > kShopRestockCutoff) return std::nullopt;
    if (entry->stock && *entry->stock <= 0) return std::nullopt;
    Live out{.kind = Route::Kind::Shop, .provider = shop, .source = intern("shop:" + str(shop))};
    out.knobs[0] = intern("shops/" + str(shop) + "/" + str(item));
    out.each = entry->price * 3600.0 / *rate;
    if (entry->stock) out.stock = static_cast<double>(*entry->stock);
    return out;
  }
  std::optional<Live> superior_of(const Superior& superior, Sym item) {
    if (superior.spawn_rate <= 0 || !in.available.contains(superior.base)) return std::nullopt;
    const auto rates = rates_for(superior.name, item);
    if (!rates || rates->chance <= 0 || rates->per_kill <= 0) return std::nullopt;
    const double kph = base_kills(in, superior.base).value;
    if (kph <= 0) return std::nullopt;
    Live out{.kind = Route::Kind::Drop, .provider = superior.name, .source = superior.base};
    out.knobs = {intern("superiors/" + str(superior.name)), intern("monsters/" + str(superior.base))};
    out.per_hour = kph;
    out.spawn_rate = superior.spawn_rate, out.chance = rates->chance, out.per_kill = rates->per_kill;
    out.masters = in.task_gates.find(superior.base);
    out.base = superior.base;
    return out;
  }

  Task task_of(Sym item, const Route& route, const Challenge& c, std::int64_t at) {
    Task out{};
    out.at = at;
    out.provider = route.provider;
    out.made = c.output;
    out.has_output = c.output != kNoSym;
    const double* action = in.action_seconds.find(route.provider);
    out.has_action = action != nullptr;
    out.action = action != nullptr ? *action : kDefaultActionSeconds;
    bool consumed = false;
    for (const Sym material : materials_of(c)) {
      consumed = consumed || str(material).find('*') != std::string::npos;
      const Sym name = intern(unmarked(material));
      out.items.push_back({name, resolve(name)});
    }
    out.units = pack_units(c);
    const bool makes_it = out.has_output && c.output == item;
    if (makes_it && !out.has_action) {
      const Value* monsters = get(*c.raw, "Monsters");
      const List* named = monsters == nullptr ? nullptr : monsters->as_list();
      const bool fights = named != nullptr && !named->empty() &&
                          std::ranges::none_of(*named, [&](const Value& m) { return m.is_str() && m.s == item; });
      const bool gathers = std::ranges::find(kGathering, str(route.category)) != std::end(kGathering);
      out.refused = (fights && !consumed) || (gathers && !c.primary);
    }
    out.other_output = out.has_output && c.output != item;
    if (out.other_output && !out.has_action) out.refused = true;
    if (out.has_output)
      if (const ShopPrice* fee = in.conversion_fees.find(c.output)) {
        const auto rate = currency_rate(fee->currency, kNoSym);
        out.conversion = !rate || *rate <= 0 ? kInf : fee->price * 3600.0 / *rate;
      }
    const double* yield = in.harvest_yield.find(route.provider);
    out.yield = yield == nullptr ? 1.0 : *yield;
    out.paid = in.made_experience.find(route.provider);
    out.knob = intern("actions/" + str(route.provider));
    out.make = intern("make:" + str(route.provider));
    return out;
  }

  // --- the fixpoint ---

  const Priced* item_hours(Sym item, double quantity, bool amortise, bool trace) {
    return resolved_hours(resolve(item), quantity, amortise, trace);
  }
  const Priced* resolved_hours(Sym item, double quantity, bool amortise, bool trace) {
    const KeyId id = memo.id({item, quantity, amortise, trace});
    if (memo.active != 0) return settle(id);
    const Priced* found = nullptr;
    for (int round = 0; round < kMaxRounds; ++round) {
      for (const KeyId read : memo.reads) memo.states[read].was_read = false;
      memo.reads.clear();
      found = settle(id);
      std::vector<KeyId> stale;
      for (const KeyId read : memo.reads) {
        Memo::State& state = memo.states[read];
        if (!same(state.is_settled ? state.settled : state.belief, state.read)) {
          state.stale = true;
          stale.push_back(read);
        }
      }
      if (stale.empty()) break;
      std::vector<KeyId> kept;
      for (const KeyId held : memo.dependents) {
        Memo::State& state = memo.states[held];
        if (state.is_settled &&
            std::ranges::any_of(state.readset, [&](KeyId read) { return memo.states[read].stale; })) {
          state.belief = state.settled;
          state.settled = nullptr;
          state.is_settled = false;
          state.readset.clear();
        } else {
          kept.push_back(held);
        }
      }
      memo.dependents = std::move(kept);
      for (const KeyId read : stale) memo.states[read].stale = false;
    }
    return found;
  }

  static void merge(std::vector<KeyId>& into, const std::vector<KeyId>& from) {
    const auto middle = static_cast<std::ptrdiff_t>(into.size());
    into.insert(into.end(), from.begin(), from.end());
    std::inplace_merge(into.begin(), into.begin() + middle, into.end());
    into.erase(std::ranges::unique(into).begin(), into.end());
  }

  const Priced* settle(KeyId id) {
    if (Memo::State& state = memo.states[id]; state.is_settled) {
      return state.settled;
    } else if (state.active || memo.active >= kMaxActive) {
      if (!state.was_read) {
        state.was_read = true;
        state.read = state.belief;
        memo.reads.push_back(id);
      }
      if (!memo.pending.empty()) {
        std::vector<KeyId>& top = memo.pending.back();
        const auto at = std::ranges::lower_bound(top, id);
        if (at == top.end() || *at != id) top.insert(at, id);
      }
      return state.belief;
    } else {
      state.active = true;
    }
    ++memo.active;
    memo.pending.emplace_back();
    const Priced* found = best_route(Key(memo.states[id].key));
    Memo::State& state = memo.states[id];  // the walk may have moved it
    state.active = false;
    --memo.active;
    std::vector<KeyId> read = std::move(memo.pending.back());
    memo.pending.pop_back();
    if (!read.empty()) {
      if (!memo.pending.empty()) merge(memo.pending.back(), read);
      if (state.readset.empty()) memo.dependents.push_back(id);
      state.readset = std::move(read);
    }
    state.settled = found;
    state.is_settled = true;
    return found;
  }

  // --- routes ---

  Priced& leaf(double hours, Detail detail, Sym source, Sym knob = kNoSym, Sym second = kNoSym) {
    Priced& out = memo.make();
    out.hours = hours;
    out.detail = detail;
    out.source = source;
    out.own_knobs[0] = knob;
    out.own_knobs[1] = second;
    return out;
  }

  const Priced* earned(const Item& it, Sym item, double quantity) {
    return &leaf(quantity / *it.currency, {.kind = Detail::Kind::Earn, .a = item, .x = quantity},
                 intern("currency:" + str(item)), intern("currencies/" + str(item)));
  }
  const Priced* raided(const Item& it, Sym item, double quantity) {
    const RaidItem& raid = *it.raid;
    return &leaf(quantity * raid.seconds / 3600.0,
                 {.kind = Detail::Kind::Raid, .a = item, .b = raid.activity, .x = quantity},
                 raid.activity == kNoSym ? intern("raids") : raid.activity, raid.knob);
  }
  const Priced* steeped(const Item& it, Sym item, double quantity) {
    return &leaf(quantity * it.herbs / 3600.0, {.kind = Detail::Kind::Herbs, .a = item, .x = quantity},
                 intern("herbs"), intern("actions/herbs"));
  }
  const Priced* yielded(const Item& it, Sym item, double quantity) {
    return &leaf(quantity * it.yield / 3600.0, {.kind = Detail::Kind::Yield, .a = item, .x = quantity},
                 intern("yield"), intern("actions/yields"));
  }

  const Priced* best_route(const Key& key) {
    const Sym item = key.item;
    const double quantity = key.quantity;
    const bool amortise = key.amortise;
    const Item& it = item_of(item);
    if (!it.family.empty()) {
      const Priced* cheapest = nullptr;
      for (const Sym member : it.family) {
        const Priced* priced = item_hours(member, quantity, amortise, key.trace);
        if (priced != nullptr && (cheapest == nullptr || priced->hours < cheapest->hours)) cheapest = priced;
      }
      return cheapest;
    }
    if (it.currency != nullptr) {
      if (*it.currency <= 0) return nullptr;
      return earned(it, item, quantity);
    }
    if (it.raid != nullptr && it.raid->seconds != 0) return raided(it, item, quantity);
    if (it.herbs != 0) return steeped(it, item, quantity);
    if (it.superior_share != 0)
      if (const Priced* shared = superior_table(it.superior_share, quantity)) return shared;

    const Memo::Leaf held = leaf_route(it, item, quantity, amortise);
    const Priced* best = held.priced;
    std::int64_t best_at = held.at;
    for (const Task& task : it.tasks) {
      const Priced* priced = task_hours(item, task, quantity, amortise, key.trace, [&](double hours) {
        return best == nullptr || hours < best->hours || (hours == best->hours && task.at < best_at);
      });
      if (priced != nullptr) {
        best = priced;
        best_at = task.at;
      }
    }
    if (const Priced* decanted = dose_hours(it, quantity, amortise);
        decanted != nullptr && (best == nullptr || decanted->hours < best->hours))
      best = decanted;
    if (best == nullptr) best = recipe_hours(it, item, quantity, amortise, key.trace);
    if (best == nullptr && it.yield != 0) best = yielded(it, item, quantity);
    return best;
  }

  const Priced* superior_table(double share, double quantity) {
    double best = 0;
    Sym master = kNoSym;
    const double wanted = std::max(1.0, quantity);
    for (const auto& [name, rolls] : in.superior_rolls) {
      if (rolls <= 0) continue;
      const double hours = wanted / share / rolls;
      if (master == kNoSym || hours < best) {
        best = hours;
        master = name;
      }
    }
    if (master == kNoSym) return nullptr;
    return &leaf(best,
                 {.kind = Detail::Kind::SuperiorTable, .a = master, .x = wanted / share,
                  .y = 1 / *in.superior_rolls.find(master)},
                 intern("superiors:" + str(master)), intern("slayer/" + str(master)));
  }

  // Every route that does not go back through the walk, so it is settled for
  // good the first time an amount is asked about. Each is costed as a number,
  // and only the one that won is written out as an answer.
  Memo::Leaf leaf_route(const Item& it, Sym item, double quantity, bool amortise) {
    if (it.facts.empty() && it.live.empty()) return {};
    const Key key{item, quantity, amortise, false};
    if (const Memo::Leaf* found = memo.leaves.find(key)) return *found;
    double best = kInf;
    std::int64_t best_at = -1;
    const KillFact* won = nullptr;
    const Live* live_won = nullptr;
    const Assignment* assignment = nullptr;
    for (const KillFact& fact : it.facts) {
      const auto [hours, sent] = fact_hours(fact, quantity, amortise);
      if (hours < best) {
        best = hours;
        best_at = fact.at;
        won = &fact;
        assignment = sent;
      }
    }
    for (const Live& live : it.live) {
      const LiveCost cost = live_cost(live, quantity, amortise);
      if (cost.open && (cost.hours < best || (cost.hours == best && live.at < best_at))) {
        best = cost.hours;
        best_at = live.at;
        live_won = &live;
      }
    }
    Memo::Leaf held;
    if (live_won != nullptr) held = {live_priced(*live_won, quantity, amortise), best_at};
    else if (won != nullptr) held = {fact_priced(*won, quantity, amortise, assignment), best_at};
    memo.leaves.try_emplace(key, held);
    return held;
  }

  Sym wait_knob(const Assignment& sent) {
    const std::uint64_t key = pair_key(sent.master, sent.task);
    if (const Sym* held = waits.find(key)) return *held;
    return *waits.try_emplace(key, intern("wait/" + str(sent.master) + "/" + str(sent.task))).first;
  }

  const Priced* fact_priced(const KillFact& fact, double quantity, bool amortise, const Assignment* sent) {
    const double kills = kills_for(fact.chance, fact.per_kill, quantity, amortise);
    Detail detail{.kind = Detail::Kind::Kill, .a = fact.provider, .x = 1 / fact.chance, .y = fact.kph};
    if (amortise && fact.per_kill > fact.chance) {
      detail.kind = Detail::Kind::KillStack;
      detail.z = fact.per_kill / fact.chance;
    } else if (kills > 1 / fact.chance) {
      detail.kind = Detail::Kind::KillMany;
      detail.x = kills;
    }
    if (fact.masters == nullptr) return &leaf(kills / fact.kph, detail, fact.provider, fact.knob);
    detail.task = sent->task;
    return &leaf(on_task(*fact.masters, kills, fact.kph).first, detail, fact.provider, fact.knob, wait_knob(*sent));
  }

  struct LiveCost {
    double hours = 0, travel = 0, hops = 0;
    const Assignment* sent = nullptr;
    bool open = true;
  };
  static LiveCost live_cost(const Live& live, double quantity, bool amortise) {
    LiveCost out;
    if (live.kind == Route::Kind::Spawn) {
      out.hours = live.per_hour > 0 ? quantity / live.per_hour : 0.0;
    } else if (live.kind == Route::Kind::Drop) {
      const double kills = 1 / live.spawn_rate * kills_for(live.chance, live.per_kill, quantity, amortise);
      out.hours = kills / live.per_hour;
      if (live.masters != nullptr) {
        std::tie(out.hours, out.sent) = on_task(*live.masters, kills, live.per_hour);
        out.open = out.sent != nullptr;
      }
    } else {
      double trips = quantity / kShopTripItems;
      if (!amortise) trips = std::max(1.0, std::ceil(trips));
      out.travel = trips * kShopTripSeconds;
      if (live.stock) {
        double visits = quantity / *live.stock;
        if (!amortise) visits = std::max(0.0, std::ceil(visits) - 1.0);
        out.hops = visits * kWorldHopSeconds;
      }
      out.hours = (live.each * quantity + out.travel + out.hops) / 3600.0;
    }
    return out;
  }
  const Priced* live_priced(const Live& live, double quantity, bool amortise) {
    const LiveCost cost = live_cost(live, quantity, amortise);
    if (!cost.open) return nullptr;
    Detail detail;
    if (live.kind == Route::Kind::Spawn)
      detail = {.kind = Detail::Kind::Spawn, .a = live.provider, .x = quantity, .y = live.each, .z = live.per_hour};
    else if (live.kind == Route::Kind::Shop)
      detail = {.kind = Detail::Kind::Shop, .a = live.provider, .x = quantity, .y = live.each * quantity,
                .z = cost.travel, .w = cost.hops};
    else
      detail = {.kind = Detail::Kind::Superior, .a = live.provider, .b = live.base, .x = 1 / live.spawn_rate,
                .y = 1 / live.chance};
    Priced& out = leaf(cost.hours, detail, live.source, live.knobs[0], live.knobs[1]);
    if (cost.sent != nullptr) out.own_knobs[2] = wait_knob(*cost.sent);
    return &out;
  }

  double spawn_count(Sym location, Sym item) const {
    const std::string& text = str(location);
    const std::size_t dash = text.find('-');
    const Dict* entry = &mapping(info.chunks(), std::string_view(text).substr(0, dash));
    if (dash != std::string::npos && dash + 1 < text.size())
      entry = &mapping(mapping(*entry, "Sections"), std::string_view(text).substr(dash + 1));
    const Value* count = mapping(*entry, "Spawn").find(item);
    return count != nullptr && count->is_num() ? count->num() : 1.0;
  }

  // The materials of the route being priced, on a stack shared with the routes
  // it was asked from.
  using Input = std::pair<const Priced*, Sym>;
  std::vector<Input> asked;
  struct Inputs {
    Impl& walk;
    std::size_t from;
    explicit Inputs(Impl& of) : walk(of), from(of.asked.size()) {}
    ~Inputs() { walk.asked.resize(from); }
    Inputs(const Inputs&) = delete;
    Inputs& operator=(const Inputs&) = delete;
    std::span<const Input> kept() const { return walk.memo.keep(std::span<const Input>(walk.asked).subspan(from)); }
  };
  static constexpr auto kAlways = [](double) { return true; };

  // Null where the challenge is no route, or where `wins` says its hours are
  // beaten already. **Its materials are priced either way**: what a walk has
  // asked for is part of what it settles.
  template <class Wins>
  const Priced* task_hours(Sym item, const Task& task, double quantity, bool amortise, bool trace, Wins&& wins) {
    if (task.refused) return nullptr;
    if (task.other_output) {
      const auto rates = rates_for(task.made, item);
      if (!rates || rates->chance < 1.0) return nullptr;
      const double share = amortise ? rates->per_kill : rates->chance;
      if (share <= 0) return nullptr;
      quantity = quantity / share;
    }
    if (task.units > 1) quantity = quantity / task.units;
    double total = 0;
    const Inputs inputs(*this);
    const Priced* heaviest = nullptr;
    for (const Wanted& wanted : task.items) {
      const Priced* priced = resolved_hours(wanted.item, quantity, amortise, trace);
      if (priced == nullptr) return nullptr;
      total += priced->hours;
      if (heaviest == nullptr || priced->hours > heaviest->hours) heaviest = priced;
      asked.emplace_back(priced, wanted.name);
    }
    total += task.action * quantity / 3600.0;
    if (task.has_output) {
      const double fee = task.conversion * quantity / 3600.0;
      if (!std::isfinite(fee)) return nullptr;
      total += fee;
    }
    const double hours = task.yield > 1.0 ? total / task.yield : total;
    if (!wins(hours)) return nullptr;
    Sym source = task.make;
    if (heaviest != nullptr && total > 0 && heaviest->hours / total >= kDominantShare &&
        !str(heaviest->source).empty() && !str(heaviest->source).starts_with("make:"))
      source = heaviest->source;
    Priced& out = leaf(hours, {.a = task.provider}, source, task.knob);
    if (task.paid != nullptr) {
      out.paid_skill = task.paid->first;
      out.paid = task.paid->second * quantity / task.yield;
    }
    out.inputs = inputs.kept();
    out.traced = trace;
    return &out;
  }

  const Priced* dose_hours(const Item& it, double quantity, bool amortise) {
    const Priced* best = nullptr;
    double from = 0;
    for (const Dose& other : it.doses) {
      const Priced* priced = item_hours(other.item, quantity * it.dose / other.doses, amortise, false);
      if (priced != nullptr && (best == nullptr || priced->hours < best->hours)) {
        best = priced;
        from = other.doses;
      }
    }
    if (best == nullptr) return nullptr;
    return &leaf(best->hours, {.kind = Detail::Kind::Dose, .x = it.dose, .y = from, .child = best}, best->source);
  }

  const Priced* recipe_hours(const Item& it, Sym item, double quantity, bool amortise, bool trace) {
    const Priced* best = nullptr;
    for (const Recipe& known : it.recipes) {
      const RecipeRow& recipe = *known.row;
      const double made = std::max(recipe.output_quantity, 1.0);
      double total = 0;
      const Inputs inputs(*this);
      bool failed = false;
      for (std::size_t i = 0; i < known.materials.size(); ++i) {
        const Priced* priced =
            resolved_hours(known.materials[i].item, quantity * recipe.materials[i].quantity / made, amortise, trace);
        if (priced == nullptr) {
          failed = true;
          break;
        }
        total += priced->hours;
        asked.emplace_back(priced, known.materials[i].name);
      }
      if (failed) continue;
      const double seconds = recipe.ticks ? 0.6 * *recipe.ticks : kDefaultActionSeconds;
      total += seconds * quantity / made / 3600.0;
      if (best != nullptr && !(total < best->hours)) continue;
      Priced& out = leaf(total, {.kind = Detail::Kind::Recipe, .a = item, .b = recipe.page},
                         known.source);
      if (recipe.experience > 0) {
        out.paid_skill = recipe.skill;
        out.paid = recipe.experience * quantity / made;
      }
      out.experience_last = true;
      out.inputs = inputs.kept();
      out.traced = trace;
      best = &out;
    }
    return best;
  }

  std::vector<ItemRoute> routes(Sym item) {
    const Item& it = item_of(item);
    std::vector<ItemRoute> out;
    const auto offer = [&](const char* route, Sym provider, const Priced* priced) {
      if (priced != nullptr) out.push_back({route, provider, priced});
    };
    const auto fastest_first = [&] {
      std::ranges::stable_sort(out, {}, [](const ItemRoute& found) { return found.priced->hours; });
      return out;
    };
    if (!it.family.empty()) {
      for (const Sym member : it.family) offer("family", member, item_hours(member, 1.0, true, false));
      return fastest_first();
    }
    if (it.currency != nullptr && *it.currency > 0) offer("currency", item, earned(it, item, 1.0));
    if (it.raid != nullptr && it.raid->seconds != 0) {
      const Priced* raid = raided(it, item, 1.0);
      offer("raid", raid->source, raid);
    }
    if (it.herbs != 0) offer("herb", intern("Herb patches"), steeped(it, item, 1.0));
    if (it.superior_share != 0)
      if (const Priced* shared = superior_table(it.superior_share, 1.0)) offer("superior", shared->source, shared);

    // Upstream's own order, which is what settles two routes of one price.
    std::vector<std::pair<std::int64_t, ItemRoute>> listed;
    for (const KillFact& fact : it.facts)
      listed.push_back({fact.at, {"kill", fact.provider, fact_priced(fact, 1.0, true, fact_hours(fact, 1.0, true).second)}});
    for (const Live& live : it.live) {
      listed.push_back({live.at, {live.kind == Route::Kind::Spawn ? "spawn" : live.kind == Route::Kind::Shop ? "shop" : "kill",
                                  live.asked, live_priced(live, 1.0, true)}});
    }
    for (const Task& task : it.tasks)
      listed.push_back({task.at, {"make", task.provider, task_hours(item, task, 1.0, true, false, kAlways)}});
    std::ranges::stable_sort(listed, {}, &std::pair<std::int64_t, ItemRoute>::first);
    for (const auto& [_, found] : listed) offer(found.route, found.provider, found.priced);
    offer("dose", item, dose_hours(it, 1.0, true));
    if (out.empty()) offer("recipe", item, recipe_hours(it, item, 1.0, true, false));
    if (out.empty() && it.yield != 0) offer("yield", item, yielded(it, item, 1.0));
    return fastest_first();
  }

  const Priced* candidate(Sym item, std::string_view route, Sym provider) {
    if (!std::ranges::contains(kDrillableRoutes, route)) return nullptr;
    const Item& it = item_of(item);
    if (route == "make") {
      const auto task = std::ranges::find(it.tasks, provider, &Task::provider);
      return task == it.tasks.end() ? nullptr : task_hours(item, *task, 1.0, true, true, kAlways);
    }
    return recipe_hours(it, item, 1.0, true, true);
  }
};

ItemWalk::ItemWalk(std::shared_ptr<const WalkInputs> inputs, std::shared_ptr<Memo> memo)
    : impl_(std::make_unique<Impl>(std::move(inputs), std::move(memo))) {}
ItemWalk::~ItemWalk() = default;
const Priced* ItemWalk::hours(Sym item, double quantity, bool amortise, bool trace) {
  return impl_->item_hours(item, quantity, amortise, trace);
}
Sym ItemWalk::resolve(Sym item) { return impl_->resolve(item); }
std::optional<std::pair<double, double>> ItemWalk::drop_rates(Sym monster, Sym item) {
  const auto found = impl_->rates_for(monster, item);
  return found ? std::optional(std::pair(found->chance, found->per_kill)) : std::nullopt;
}
std::vector<ItemRoute> ItemWalk::routes(Sym item) { return impl_->routes(item); }
const Priced* ItemWalk::candidate(Sym item, std::string_view route, Sym provider) {
  return impl_->candidate(item, route, provider);
}
std::vector<double> ItemWalk::pooled_yields(Sym monster, const std::vector<Sym>& wanted) {
  std::vector<double> best(wanted.size(), 0.0);
  for (const Impl::DropRow& row : impl_->rows(monster))
    for (std::size_t i = 0; i < wanted.size(); ++i) {
      double within = 1.0;
      if (row.name != wanted[i]) {
        const Value* raw = row.table == nullptr ? nullptr : row.table->find(wanted[i]);
        const auto chance = raw == nullptr || raw->type == Value::Type::Null ? std::nullopt : impl_->probability(*raw);
        if (!chance) continue;
        within = *chance;
      }
      for (const auto& [roll, stack] : row.rolls)
        best[i] = std::max(best[i], (row.name == wanted[i] ? roll : roll * within) * stack);
    }
  return best;
}

}  // namespace chunksim::costing
