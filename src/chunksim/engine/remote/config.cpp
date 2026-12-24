// The scrape's findings, joined to the export and laid out as the config `chunksim estimate` reads.
//
// The other half of `costing/heuristics.hpp`, whose header says how a name is matched, what each
// branch means and why a default is left out rather than written: this is what writes the file
// that `heuristics::load` reads back. It sits here because it is the scrape's own vocabulary -
// guides, table rows, sheet columns - that it is made of.
#include <algorithm>
#include <limits>
#include <unordered_map>

#include "costing/gathering.hpp"
#include "costing/slayer.hpp"
#include "derive/search.hpp"
#include "derive/task_names.hpp"
#include "model/pycompat.hpp"
#include "remote/csv.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::scrape {
namespace {
using skill_tables::ShortcutInfo, skill_tables::SkillRow;
using text::Match, text::Regex;

constexpr double kPickpocketCycleSeconds = 3.5;
constexpr double kDartCycleSeconds = 0.6 / 10.0;
constexpr double kCookCycleSeconds = 77.2 / 28.0;

// --- matching names ---------------------------------------------------------------------------

using Words = std::set<std::string>;
Words words_of(std::string_view name) {
  static const Words filler = {"a", "an", "the", "of", "and", "with", "for", "in", "at", "to", "from", "into", "by", "on", "making", "make", "made", "killing", "kill", "buying", "buy", "casting", "cast", "creating", "create", "cooking", "cook", "crafting", "craft", "completing", "complete", "climbing", "climb", "participating", "participate", "raw"};
  static const Regex word("[a-z0-9']+");
  Words out;
  const std::string plain = normalise(name);
  for (const Match& found : word.all(plain))
    if (std::string held(found[0]); !filler.contains(held)) out.insert(std::move(held));
  return out;
}

// A set of names to be found in, its words worked out once.
class Candidates {
 public:
  void add(const std::string& key) {
    if (!places_.try_emplace(key, names_.size()).second) return;
    Name name{key, {}};
    for (const std::string& word : words_of(key)) name.stems.push_back(costing::slayer::stems(word));
    names_.push_back(std::move(name));
  }
  struct Found {
    std::size_t at;  // in the order they were added
    bool exact;
  };
  std::optional<Found> best(std::string_view name) const {
    const std::string wanted = normalise(name);
    if (wanted.empty()) return std::nullopt;
    if (const auto held = places_.find(wanted); held != places_.end()) return Found{held->second, true};
    std::vector<std::unordered_set<std::string>> mine;
    for (const std::string& word : words_of(name)) mine.push_back(costing::slayer::stems(word));
    if (mine.empty()) return std::nullopt;
    std::optional<std::size_t> same, contained;
    for (std::size_t at = 0; at < names_.size(); ++at) {
      const Name& other = names_[at];
      if (other.stems.empty() || !std::ranges::all_of(mine, [&](const auto& word) { return std::ranges::any_of(other.stems, [&](const auto& theirs) { return meet(word, theirs); }); })) continue;
      if (other.stems.size() == mine.size() && (!same || py::length(other.key) < py::length(names_[*same].key))) same = at;
      if (!contained || std::pair(other.stems.size(), std::string_view(other.key)) < std::pair(names_[*contained].stems.size(), std::string_view(names_[*contained].key))) contained = at;
    }
    if (same) return Found{*same, true};
    return contained ? std::optional(Found{*contained, false}) : std::nullopt;
  }

 private:
  struct Name {
    std::string key;
    std::vector<std::unordered_set<std::string>> stems;  // one a word
  };
  static bool meet(const std::unordered_set<std::string>& a, const std::unordered_set<std::string>& b) {
    return std::ranges::any_of(a, [&b](const std::string& stem) { return b.contains(stem); });
  }
  std::vector<Name> names_;
  std::unordered_map<std::string, std::size_t> places_;
};

// Values filed under names, looked up by the name or by the nearest thing to it.
template <class V>
class Lookup {
 public:
  void put(const std::string& key, const V* value) {
    names_.add(key);
    if (const auto held = std::ranges::find(keys_, key); held != keys_.end()) {
      values_[static_cast<std::size_t>(held - keys_.begin())] = value;
    } else {
      keys_.push_back(key);
      values_.push_back(value);
    }
  }
  const V* find(const std::string& key) const {
    const auto near = names_.best(key);
    return near ? values_[near->at] : nullptr;
  }

 private:
  Candidates names_;
  std::vector<std::string> keys_;
  std::vector<const V*> values_;
};

double hours_for_length(std::string_view length) {
  static const std::map<std::string_view, double> hours = {{"very short", 0.17}, {"short", 1.0}, {"medium", 2.0}, {"long", 4.0}, {"very long", 6.0}};
  static const Regex dash("\\s*[-\\x{2013}\\x{2014}]\\s*");
  const std::string cleaned = py::lower(py::strip(length));
  if (const auto found = hours.find(cleaned); found != hours.end()) return found->second;
  std::vector<double> ends;
  for (const std::string_view part : dash.split(cleaned))
    if (const auto found = hours.find(py::strip(part)); found != hours.end()) ends.push_back(found->second);
  return ends.empty() ? costing::kDefaultQuestHours : py::sum(ends) / static_cast<double>(ends.size());
}

// --- the challenges of one skill -----------------------------------------------------------------

bool primary(const Value& challenge) {
  const Value* flag = challenge.as_dict() == nullptr ? nullptr : get(*challenge.dict, "Primary");
  return flag != nullptr && flag->is_true();
}
// A skill's primary methods in name order.
std::vector<std::pair<std::string_view, const Dict*>> primaries(const ChunkInfo& info, std::string_view skill) {
  std::vector<std::pair<std::string_view, const Dict*>> out;
  for (const auto& [task, challenge] : mapping(mapping(info.data(), "challenges"), skill))
    if (primary(challenge)) out.emplace_back(str(task), challenge.dict);
  std::ranges::sort(out, {}, &std::pair<std::string_view, const Dict*>::first);
  return out;
}
std::vector<std::string> strings(const Dict& challenge, std::string_view key) {
  std::vector<std::string> out;
  if (const Value* held = get(challenge, key); held != nullptr && held->as_list() != nullptr)
    for (const Value& name : *held->list)
      if (name.is_str()) out.push_back(str(name.s));
  return out;
}

std::string cleaned(std::string_view name) {
  return py::lower(py::strip(py::replace_all(py::replace_all(name.substr(0, name.find('#')), "[+]", ""), "*", "")));
}
void keep_distinct(std::vector<std::string>& keys) {
  std::vector<std::string> out;
  for (std::string& key : keys)
    if (!key.empty() && !std::ranges::contains(out, key)) out.push_back(std::move(key));
  keys = std::move(out);
}

std::vector<std::string> output_keys(const Dict& challenge) {
  std::vector<std::string> out;
  for (const char* key : {"Output", "Output Object"})
    if (const Value* made = get(challenge, key); made != nullptr && made->is_str()) out.push_back(cleaned(str(made->s)));
  return out;
}
std::vector<std::string> join_keys(const Dict& challenge, std::string_view task) {
  static const Regex disambiguator("\\s*\\((?:Hunter|Prayer|Construction|Crafting|Cooking|Farming|Firemaking|Fishing|Fletching|Herblore|Magic|Mining|Runecraft|Slayer|Smithing|Thieving|Woodcutting|Agility|Attack|Defence|Strength|Hitpoints|Ranged|Sailing)\\)\\s*$", text::kIgnoreCase);
  std::vector<std::string> keys;
  if (const Value* output = get(challenge, "Output"); output != nullptr && output->is_str()) keys.push_back(cleaned(str(output->s)));
  for (const char* field : {"Objects", "NPCs", "Items"})
    for (const std::string& name : strings(challenge, field)) keys.push_back(cleaned(name));
  std::string spelled = strip_task_markup(task);
  if (spelled.starts_with("Access the ")) spelled.erase(0, 11);
  spelled = py::strip(std::string(spelled));
  const auto& aliases = skill_tables::course_aliases();
  const auto alias = aliases.find(spelled);
  keys.push_back(cleaned(alias == aliases.end() ? spelled : alias->second));
  for (std::size_t at = 0, count = keys.size(); at < count; ++at) keys.emplace_back(py::strip(disambiguator.sub(keys[at], "")));
  keep_distinct(keys);
  return keys;
}

// --- training rates ----------------------------------------------------------------------------------

using Training = OMap<OMap<costing::Rate>>;  // task -> skill, in the order they were rated: the file keeps it
costing::Rate rate_of(double value, std::string_view source, std::string_view match) { return {value, intern(source), intern(match)}; }

// What a skill's own tables say, and how each kind becomes an hourly rate.
struct Kind {
  std::string_view name;
  double cycle = 0;           // seconds an action takes, where the table states experience alone
  bool output_only = false;   // joined on what is made and nothing else
};
const std::map<std::string_view, std::vector<Kind>>& table_kinds() {
  static const std::map<std::string_view, std::vector<Kind>> kinds = {
      {"Agility", {{"courses"}}},
      {"Thieving", {{"stalls"}, {"pickpockets", kPickpocketCycleSeconds}, {"plunder"}}},
      {"Firemaking", {{"burning"}}},
      {"Woodcutting", {{"woodcutting"}}},
      {"Hunter", {{"hunter"}}},
      {"Fishing", {{"fishing"}}},
      {"Mining", {{"mining"}}},
      {"Herblore", {{"herblore"}}},
      {"Fletching", {{"darts", kDartCycleSeconds}}},
      {"Sailing", {{"sailing"}}},
      {"Cooking", {{"cooking", kCookCycleSeconds}}},
      {"Crafting", {{"glass", 0, true}}},
  };
  return kinds;
}
double burning_rate(double experience) {
  constexpr int kTicks = 4, kLogsPerTrip = 27;
  constexpr double kBankSeconds = 10.0;
  return kLogsPerTrip * experience * 3600.0 / (kLogsPerTrip * kTicks * 0.6 + kBankSeconds);
}

void add_tithe(const ChunkInfo& info, const std::vector<SkillRow>& bands, Training& rated) {
  std::vector<std::pair<int, double>> steps;
  for (const SkillRow& row : bands) steps.emplace_back(row.level, row.xp_per_hour.value_or(0));
  std::ranges::sort(steps);
  if (steps.empty()) return;
  for (const auto& [task, challenge] : primaries(info, "Farming")) {
    const Value* level = get(*challenge, "Level");
    if (level == nullptr || level->type != Value::Type::Int || !std::ranges::contains(strings(*challenge, "Category"), skill_tables::kTitheCategory)) continue;
    double rate = 0;
    for (const auto& [opens, paid] : steps)
      if (opens <= level->i) rate = paid;
    if (rate != 0) rated[intern(task)][intern("Farming")] = rate_of(rate, costing::kTitheSource, "computed");
  }
}

Training table_rates(const ChunkInfo& info, const skill_tables::Kinds& tables) {
  std::map<std::string_view, std::map<std::string, const SkillRow*>> lookup;
  for (const auto& [kind, rows] : tables)
    for (const SkillRow& row : rows) lookup[kind][py::lower(row.name)] = &row;
  Training rated;
  for (const auto& [skill, kinds] : table_kinds())
    for (const auto& [task, challenge] : primaries(info, skill)) {
      const auto keys = join_keys(*challenge, task), made = output_keys(*challenge);
      for (const Kind& kind : kinds) {
        const auto& rows = lookup[kind.name];
        const SkillRow* row = nullptr;
        for (const std::string& key : kind.output_only ? made : keys)
          if (const auto held = rows.find(key); held != rows.end()) {
            row = held->second;
            break;
          }
        if (row == nullptr) continue;
        const double value = kind.name == "burning" ? burning_rate(row->experience)
                             : kind.cycle == 0      ? row->xp_per_hour.value_or(0)
                                                    : row->experience * 3600.0 / kind.cycle;
        if (value > 0) rated[intern(task)][intern(skill)] = rate_of(value, "wiki:" + std::string(kind.name), "exact");
        break;
      }
    }
  if (const auto tithe = tables.find("tithe"); tithe != tables.end()) add_tithe(info, tithe->second, rated);
  return rated;
}

// The names an obstacle's object might be filed under, most particular first.
void shortcut_keys(const std::string& object, std::vector<std::string>& out) {
  static const Regex bracketed("^(.*?)\\s*\\(([^)]*)\\)\\s*$");
  std::vector<std::string> keys{object};
  const std::string base(py::strip(std::string_view(object).substr(0, object.find('#'))));
  keys.push_back(base);
  if (const auto inside = bracketed.match(base)) {
    const std::string head(py::strip((*inside)[1]));
    if (const std::string_view inner = (*inside)[2]; inner.contains(','))
      keys.push_back(head + " (" + std::string(py::strip(inner.substr(0, inner.find(',')))) + ")");
    keys.push_back(head);
  }
  keep_distinct(keys);
  std::ranges::move(keys, std::back_inserter(out));
}

// One shortcut attempt; see `costing/shortcuts.cpp`.
constexpr double kShortcutTicks = 8.0;
constexpr double kAttemptSeconds = kShortcutTicks * 0.6;

// What one attempt pays at `level`, the failures weighed in where a curve charts them.
double expected_experience(const ShortcutInfo& info, int level) {
  if (!info.low || !info.high) return info.experience;
  const double chance = costing::gathering::success_chance(level, *info.low, *info.high);
  return chance * info.experience + (1.0 - chance) * info.fail_experience;
}

double shortcut_rate(const ShortcutInfo& info, int level) {
  return expected_experience(info, level) * 3600.0 / kAttemptSeconds;
}

void add_shortcuts(const ChunkInfo& info, const std::vector<ShortcutInfo>& shortcuts, Training& rated) {
  std::map<std::string, const ShortcutInfo*> index;
  std::map<std::string, std::vector<const ShortcutInfo*>> versions;
  for (const ShortcutInfo& row : shortcuts) {
    index[py::lower(row.name)] = &row;
    versions[py::lower(std::string_view(row.name).substr(0, row.name.find('#')))].push_back(&row);
  }
  const auto& aliases = skill_tables::shortcut_aliases();
  for (const auto& [task, challenge] : primaries(info, "Agility")) {
    std::vector<std::string> offered;
    for (const std::string& object : strings(*challenge, "Objects")) shortcut_keys(object, offered);
    std::ranges::move(join_keys(*challenge, task), std::back_inserter(offered));
    for (std::size_t at = 0, count = offered.size(); at < count; ++at)
      if (const auto alias = aliases.find(offered[at]); alias != aliases.end()) offered.push_back(alias->second);
    const ShortcutInfo* found = nullptr;
    for (const std::string& key : offered)
      if (const auto held = index.find(py::lower(key)); held != index.end()) {
        found = held->second;
        break;
      }
    // A page of several obstacles is told apart by the level each needs.
    const Value* level = get(*challenge, "Level");
    for (std::size_t at = 0; at < offered.size() && found == nullptr && level != nullptr && level->is_num(); ++at)
      if (const auto held = versions.find(py::lower(offered[at])); held != versions.end())
        for (const ShortcutInfo* version : held->second)
          if (found == nullptr && version->level == level->num()) found = version;
    if (found == nullptr || found->experience <= 0) continue;
    if (const double rate = shortcut_rate(*found, found->level); rate > 0) rated[intern(task)][intern("Agility")] = rate_of(rate, "computed:shortcut", "modelled");
  }
}

struct Guide {
  std::string key;
  const std::string* title;
  const wiki::MmgRates* rates;
};
// The guides that state a rate, by activity, the faster of two for one activity.
std::vector<Guide> guide_index(const Findings& found) {
  std::vector<Guide> out;
  std::unordered_map<std::string, std::size_t> places;
  for (const auto& [title, rates] : found.guides) {
    if (!rates.kph) continue;
    const std::string key = normalise(rates.activity.empty() ? title : rates.activity);
    if (key.empty()) continue;
    const auto [place, fresh] = places.try_emplace(key, out.size());
    if (fresh) out.push_back({key, &title, &rates});
    else if (*rates.kph > *out[place->second].rates->kph) out[place->second] = {key, &title, &rates};
  }
  return out;
}

// What the guides claim for each method, and the seconds each action takes where one says.
void guide_rates(const ChunkInfo& info, const std::vector<Guide>& guides, Training& training, std::map<std::string_view, double>& actions) {
  struct Pool {
    Candidates names;
    std::vector<const Guide*> guides;
  };
  struct Claim {
    std::string_view task;
    Sym skill;
    const Guide* guide;
    bool exact;
    double rate;
    std::string activity;
  };
  std::map<Sym, Pool> pools;
  std::vector<Claim> claims;
  std::set<const Guide*> exact;
  std::map<const Guide*, std::set<std::string>> claimed_by;
  const auto primary = primary_training_tasks(info);
  for (const auto& [task, skill] : primary) {
    auto [place, fresh] = pools.try_emplace(skill);
    Pool& pool = place->second;
    if (fresh)
      for (const Guide& guide : guides)
        if (guide.rates->experience.contains(skill)) {
          pool.names.add(guide.key);
          pool.guides.push_back(&guide);
        }
    std::string activity = costing::activity_name(task);
    const auto found = pool.names.best(activity);
    if (!found) continue;
    const Guide* guide = pool.guides[found->at];
    const double paid = *guide->rates->experience.find(skill);
    if (found->exact) exact.insert(guide);
    else claimed_by[guide].insert(activity);
    claims.push_back({str(intern(task)), skill, guide, found->exact, guide->rates->per_hour.contains(skill) ? paid : paid * *guide->rates->kph, std::move(activity)});
  }
  for (const Claim& claim : claims) {
    // A guide somebody matches outright is about them, and of several near misses the longest name is nearest.
    if (!claim.exact && (exact.contains(claim.guide) || std::ranges::any_of(claimed_by[claim.guide], [&](const std::string& other) { return other != claim.activity && other.contains(claim.activity); }))) continue;
    if (claim.rate <= 0) continue;
    training[intern(claim.task)][claim.skill] = rate_of(claim.rate, "mmg:" + *claim.guide->title, claim.exact ? "exact" : "contained");
    if (const double kph = *claim.guide->rates->kph; kph > 0) actions[claim.task] = 3600.0 / kph;
  }
}

// --- the sections --------------------------------------------------------------------------------------

Value as_dict(const costing::Rate& rate, Arena& arena) {
  return Obj(arena)("value", Value::real(rate.value))("source", Value::string(rate.source))("match", Value::string(rate.match));
}
Value as_dict(const costing::ShopPrice& price, Arena& arena) {
  Obj out(arena);
  out("price", Value::real(price.price))("currency", Value::string(price.currency));
  if (price.stock) out("stock", Value::integer(static_cast<std::int64_t>(*price.stock)));
  if (price.restock_seconds) out("restock_seconds", Value::real(*price.restock_seconds));
  return out;
}

std::vector<Sym> sorted_keys(const auto& table) {
  std::vector<Sym> out;
  for (const auto& [name, _] : table) out.push_back(name);
  std::ranges::sort(out, {}, [](Sym name) -> const std::string& { return str(name); });
  return out;
}

Value quests_of(const ChunkInfo& info, const Findings& found, Arena& arena) {
  Obj out(arena);
  for (const std::string& quest : quest_names(info)) {
    const std::string& page = api::page(found.quest_pages, quest);
    const std::string length = wiki::quest_length(page);
    out(quest, Obj(arena)("hours", Value::real(hours_for_length(length)))("length", text_value(length))("difficulty", text_value(wiki::quest_difficulty(page)))(
                   "source", text_value(length.empty() ? "default" : "wiki")));
  }
  return out;
}

Value monsters_of(const ChunkInfo& info, const std::vector<Guide>& guides, const Dict& drops, const Dict& slayer, Arena& arena) {
  Candidates names;
  std::vector<const Guide*> kills;
  for (const Guide& guide : guides)
    if (guide.rates->counts_kills()) {
      names.add(guide.key);
      kills.push_back(&guide);
    }
  std::set<std::string_view> with_loot;
  for (const Dict* table : {&drops, &slayer})
    for (const auto& [monster, _] : *table) with_loot.insert(str(monster));
  Obj out(arena);
  for (const std::string_view monster : with_loot)
    if (const auto found = names.best(monster))
      out(monster, as_dict(rate_of(*kills[found->at]->rates->kph, "mmg:" + *kills[found->at]->title, found->exact ? "exact" : "contained"), arena));
  return out;
}

Value slayer_of(const ChunkInfo& info, const Findings& found, Arena& arena) {
  std::map<std::string, Lookup<wiki::Assignment>> sizes;
  Lookup<wiki::Assignment> anywhere;
  std::set<std::string> listed;
  for (const auto& [master, rows] : found.assignments)
    for (const wiki::Assignment& row : rows) {
      const std::string key = normalise(row.task);
      sizes[master].put(key, &row);
      if (listed.insert(key).second) anywhere.put(key, &row);
    }
  Lookup<MobRate> mobs;
  for (const auto& [task, rate] : found.mob_data) mobs.put(task, &rate);
  std::vector<std::pair<Words, Lookup<TaskLength>>> lengths;  // by the words of the sheet's label for a master
  for (const auto& [label, tasks] : found.task_lengths) {
    auto& entry = lengths.emplace_back(words_of(label), Lookup<TaskLength>{});
    for (const auto& [task, length] : tasks) entry.second.put(task, &length);
  }
  Obj out(arena);
  for (const auto& [master, tasks] : mapping(info.data(), "slayerMasterTasks")) {
    if (tasks.as_dict() == nullptr) continue;
    const Words called = words_of(str(master));
    const auto sheet = std::ranges::find_if(lengths, [&](const auto& entry) { return std::ranges::includes(called, entry.first); });
    Dict* entries = arena.dict();
    for (const auto& [task, _] : *tasks.dict) {
      const std::string key = normalise(std::string_view(str(task)).substr(0, str(task).find(" - ")));
      const TaskLength* length = sheet == lengths.end() ? nullptr : sheet->second.find(key);
      const wiki::Assignment* size = sizes[str(master)].find(key);
      if (size == nullptr) size = anywhere.find(key);
      const MobRate* rates = mobs.find(key);
      const double mean = length != nullptr ? length->mean_count() : size != nullptr ? size->mean_count() : 0.0;
      if (mean <= 0 && rates == nullptr) continue;
      std::string source = length != nullptr ? "lengths" : size != nullptr ? "wiki" : "";
      if (rates != nullptr) source += source.empty() ? "sheet" : "+sheet";
      (*entries)[task] = Obj(arena)("mean_count", Value::real(mean))("extended_count", Value::real(length != nullptr ? length->extended_count() : 0.0))(
          "extended", Value::boolean(false))("xp_per_kill", Value::real(rates != nullptr ? rates->xp_per_kill : 0.0))(
          "kills_per_hour", Value::real(rates != nullptr ? rates->kills_per_hour : 0.0))("source", text_value(source));
    }
    if (!entries->empty()) out(master, Value::of(entries));
  }
  return out;
}

// Each cast challenge joined to its spell's page, by name or by the one word the two spell differently.
OMap<costing::MaterialCost> spell_materials(const ChunkInfo& info, const OMap<combat_pages::SpellCost>& costs) {
  static const std::map<std::string, std::string> aliases = {{"ape atoll teleport", "ape atoll teleport (standard)"}, {"fenkenstain's castle teleport", "fenkenstrain's castle teleport"}, {"teleport block", "tele block"}};
  std::unordered_map<std::string, const combat_pages::SpellCost*> by_page;
  for (const auto& [name, cost] : costs) by_page[py::lower(str(name))] = &cost;
  OMap<costing::MaterialCost> out;
  for (const auto& [name, _] : mapping(mapping(info.data(), "challenges"), "Magic")) {
    std::string words(py::strip(strip_task_markup(str(name))));
    std::string spell;
    if (str(name).starts_with("Cast ")) spell = py::lower(py::strip(words.starts_with("Cast ") ? words.substr(5) : words));
    else if (py::lower(words).ends_with("with superheat item")) spell = "superheat item";
    auto cost = by_page.find(spell);
    if (cost == by_page.end())
      if (const auto alias = aliases.find(spell); alias != aliases.end()) cost = by_page.find(alias->second);
    if (cost == by_page.end()) continue;
    costing::MaterialCost& made = out[name];
    made = {cost->second->experience, {}, intern(cost->second->kind), cost->second->ticks};
    for (const auto& [item, count] : cost->second->items) made.items[item] = count;
  }
  return out;
}

Value spell_costs_of(const ChunkInfo& info, const OMap<combat_pages::SpellCost>& costs, Arena& arena) {
  const OMap<costing::MaterialCost> joined = spell_materials(info, costs);
  Obj out(arena);
  for (const Sym name : sorted_keys(joined)) {
    const costing::MaterialCost& held = *joined.find(name);
    Obj items(arena), entry(arena);
    for (const Sym item : sorted_keys(held.items)) items(item, Value::real(*held.items.find(item)));
    entry("experience", Value::real(held.experience))("items", items);
    if (!str(held.kind).empty()) entry("kind", text_value(str(held.kind)));
    if (held.ticks) entry("ticks", Value::real(*held.ticks));
    out(name, entry);
  }
  return out;
}

std::optional<double> sheet_number(const std::vector<std::string>& row, std::optional<std::size_t> at) {
  return at && *at < row.size() ? text::grouped(row[*at]) : std::nullopt;
}

}  // namespace

std::vector<std::string> quest_names(const ChunkInfo& info) {
  std::set<std::string> out;
  for (const auto& [_, challenge] : mapping(mapping(info.data(), "challenges"), "Quest"))
    if (challenge.as_dict() != nullptr)
      if (const Value* quest = get(*challenge.dict, "BaseQuest"); quest != nullptr && quest->is_str()) out.insert(str(quest->s));
  return {out.begin(), out.end()};
}
std::map<std::string, Sym> primary_training_tasks(const ChunkInfo& info) {
  std::map<std::string, Sym> out;
  for (const auto& [skill, challenges] : mapping(info.data(), "challenges"))
    if (challenges.as_dict() != nullptr)
      for (const auto& [name, challenge] : *challenges.dict)
        if (primary(challenge)) out[str(name)] = skill;
  return out;
}

MobData parse_mob_data(std::string_view csv) {
  constexpr const char *kTask = "Task", *kXp = "XP/Kill", *kKph = "Raw Kills/Hour", *kXpHour = "Raw XP/Hour", *kQuality = "Data Quality";
  const auto rows = text::csv_rows(csv);
  const std::vector<std::string> none;
  const auto first = std::ranges::find_if(rows, [](const auto& row) { return !row.empty(); });
  const std::vector<std::string>& headers = first == rows.end() ? none : *first;
  const auto column = [&headers](std::string_view name) -> std::optional<std::size_t> {
    const auto held = std::ranges::find(headers.rbegin(), headers.rend(), name);
    return held == headers.rend() ? std::nullopt : std::optional(static_cast<std::size_t>(headers.rend() - held - 1));
  };
  std::string missing;
  for (const char* name : {kKph, kTask, kXp})
    if (!column(name)) (missing += missing.empty() ? "" : ", ") += py::repr(std::string_view(name));
  if (!missing.empty())
    throw SheetFormatError("slayer sheet is missing column(s) [" + missing + "]; it has probably been restructured - correct the values by hand instead");
  MobData out;
  std::vector<std::pair<double, double>> scores;
  std::unordered_map<std::string, std::size_t> places;
  for (auto row = first + 1; row != rows.end(); ++row) {
    const std::string task(*column(kTask) < row->size() ? py::strip((*row)[*column(kTask)]) : std::string_view{});
    const auto xp = sheet_number(*row, column(kXp)), kph = sheet_number(*row, column(kKph));
    if (task.empty() || !xp || !kph || *kph <= 0) continue;
    const double stated = sheet_number(*row, column(kXpHour)).value_or(0);
    const std::pair score{stated != 0 ? stated : *xp * *kph, sheet_number(*row, column(kQuality)).value_or(0)};
    const auto [place, fresh] = places.try_emplace(normalise(task), out.size());
    if (fresh) {
      out.emplace_back(place->first, MobRate{*xp, *kph});
      scores.push_back(score);
    } else if (score > scores[place->second]) {
      out[place->second].second = {*xp, *kph};
      scores[place->second] = score;
    }
  }
  return out;
}

TaskLengths parse_task_lengths(std::string_view csv) {
  TaskLengths out;
  const auto rows = text::csv_rows(csv);
  if (rows.empty()) return out;
  const std::vector<std::string>& header = rows[0];
  std::vector<std::size_t> starts;
  for (std::size_t at = 0; at < header.size(); ++at)
    if (py::strip(header[at]).ends_with(" Tasks")) starts.push_back(at);
  for (std::size_t position = 0; position < starts.size(); ++position) {
    const std::size_t start = starts[position], end = position + 1 < starts.size() ? starts[position + 1] : header.size();
    std::string_view master = py::strip(header[start]);
    master = py::strip(master.substr(0, master.size() - 6));
    auto held = std::ranges::find(out, master, &TaskLengths::value_type::first);
    if (held == out.end()) held = out.insert(out.end(), {std::string(master), {}});
    std::map<std::string, std::size_t> columns;
    for (std::size_t at = start + 1; at < end; ++at) columns[py::lower(py::strip(header[at]))] = at;
    const auto column = [&columns](const char* name) {
      const auto found = columns.find(name);
      return found == columns.end() ? std::nullopt : std::optional(found->second);
    };
    if (!column("min") || !column("max")) continue;
    for (std::size_t at = 1; at < rows.size(); ++at) {
      const std::string task(start < rows[at].size() ? py::strip(rows[at][start]) : std::string_view{});
      const std::string key = normalise(task);
      if (task.empty() || std::ranges::contains(held->second, key, &std::pair<std::string, TaskLength>::first)) continue;
      const auto low = sheet_number(rows[at], column("min")), high = sheet_number(rows[at], column("max"));
      if (!low || !high) continue;
      TaskLength length{std::min(*low, *high), std::max(*low, *high), 0, 0};
      const auto longer_low = sheet_number(rows[at], column("emin")), longer_high = sheet_number(rows[at], column("emax"));
      if (longer_low && longer_high) {
        length.extended_low = std::min(*longer_low, *longer_high);
        length.extended_high = std::max(*longer_low, *longer_high);
      }
      held->second.emplace_back(key, length);
    }
  }
  return out;
}

const Dict* build_config(const ChunkInfo& info, const Findings& found, Arena& arena) {
  const Dict &drops = mapping(info.data(), "drops"), &slayer = mapping(mapping(info.data(), "skillItems"), "Slayer");
  const std::vector<Guide> guides = guide_index(found);
  Training training;
  std::map<std::string_view, double> actions;
  guide_rates(info, guides, training, actions);
  Training tabled = table_rates(info, found.tables);
  add_shortcuts(info, found.shortcuts, tabled);
  for (const auto& [task, skills] : tabled)
    for (const auto& [skill, rate] : skills) {
      // A guide about exactly this outranks a table that also names it.
      OMap<costing::Rate>& mine = training[task];
      if (const costing::Rate* held = mine.find(skill); held == nullptr || str(held->match) != "exact") mine[skill] = rate;
    }

  Obj trained(arena), action_table(arena), superiors(arena), gotr(arena), burning(arena), pickpockets(arena), rarities(arena), stats(arena), shops(arena), conversions(arena), currencies(arena);
  for (const auto& [task, skills] : training) {
    Obj by_skill(arena);
    for (const auto& [skill, rate] : skills) by_skill(skill, as_dict(rate, arena));
    trained(task, by_skill);
  }
  for (const auto& [task, seconds] : actions) action_table(task, Value::real(seconds));
  for (const auto& [superior, base] : found.superiors)
    if (get(slayer, superior) != nullptr) superiors(superior, Obj(arena)("base", text_value(base))("spawn_rate", Value::real(costing::kDefaultSuperiorSpawnRate)));
  if (const auto rows = found.tables.find("gotr"); rows != found.tables.end())
    for (const SkillRow& row : rows->second)
      if (row.xp_per_hour.value_or(0) != 0) gotr(std::to_string(row.level), Value::real(py::round(*row.xp_per_hour, 1)));
  if (const auto rows = found.tables.find("burning"); rows != found.tables.end())
    for (const SkillRow& row : rows->second)
      if (row.experience != 0) burning(row.name, Value::real(row.experience));
  for (const auto& [name, curve] : found.pickpockets)
    pickpockets(name, Obj(arena)("level", Value::integer(curve.level))("experience", Value::real(curve.experience))("low", Value::real(curve.low))("high", Value::real(curve.high)));
  for (const auto& [word, chance] : costing::rarity_probability()) rarities(word, Value::real(chance));
  for (const Sym name : sorted_keys(found.monster_stats)) {
    if (!drops.contains(name) && !slayer.contains(name)) continue;
    const costing::MonsterStats& entry = *found.monster_stats.find(name);
    Obj row(arena);
    row("hitpoints", Value::real(entry.hitpoints))("experience_bonus", Value::real(entry.experience_bonus));
    if (entry.combat_level > 0) row("combat_level", Value::real(entry.combat_level));
    stats(name, row);
  }
  const Dict& stocked = mapping(info.data(), "shopItems");
  for (const Sym shop : sorted_keys(found.shop_prices)) {
    if (!stocked.contains(shop)) continue;
    const auto& items = *found.shop_prices.find(shop);
    Obj sold(arena);
    for (const Sym item : sorted_keys(items)) sold(item, as_dict(*items.find(item), arena));
    shops(shop, sold);
  }
  for (const Sym item : sorted_keys(found.conversion_fees)) conversions(item, as_dict(*found.conversion_fees.find(item), arena));
  for (const auto& [currency, rate] : costing::default_currency_per_hour()) currencies(currency, Value::real(rate));
  if (found.mark_rate.value_or(0) != 0) currencies("Mark of grace", Value::real(*found.mark_rate));
  List *spells = arena.list(), *crops = arena.list(), *bones = arena.list(), *altars = arena.list();
  for (const costing::AttackSpell& spell : found.spells)
    spells->push_back(Obj(arena)("name", Value::string(spell.name))("level", Value::integer(spell.level))("experience", Value::real(spell.experience))("spellbook", Value::string(spell.spellbook)));
  for (const costing::Crop& crop : found.crops)
    crops->push_back(Obj(arena)("name", Value::string(crop.name))("patch", Value::string(crop.patch))("level", Value::integer(crop.level))("experience", Value::real(crop.experience))(
        "plant_experience", Value::real(crop.plant_experience))("seed", Value::string(crop.seed))("seeds_per_patch", Value::real(crop.seeds_per_patch)));
  for (const costing::Bone& bone : found.bones)
    bones->push_back(Obj(arena)("name", Value::string(bone.name))("experience", Value::real(bone.experience))("level", Value::integer(bone.level)));
  for (const costing::Altar& altar : found.altars)
    altars->push_back(Obj(arena)("name", Value::string(altar.name))("base", Value::real(altar.base))("lit", Value::real(altar.lit)));
  const Value out = Obj(arena)("quests", quests_of(info, found, arena))("monsters", monsters_of(info, guides, drops, slayer, arena))("training", trained)(
      "slayer", slayer_of(info, found, arena))("superiors", superiors)("gotr", gotr)("burning", burning)("pickpockets", pickpockets)("rarities", rarities)(
      "monster_stats", stats)("spells", Value::of(spells))("spell_costs", spell_costs_of(info, found.spell_costs, arena))("shops", shops)("actions", action_table)(
      "conversions", conversions)("currencies", currencies)("crops", Value::of(crops))("bones", Value::of(bones))("altars", Value::of(altars));
  return out.dict;
}

namespace {
void walk(const Value& left, const Value& right, const std::string& path, std::vector<std::string>& out) {
  if (left.as_dict() != nullptr && right.as_dict() != nullptr) {
    for (const auto& [key, value] : *right.dict)
      if (const Value* held = left.dict->find(key)) walk(*held, value, path.empty() ? str(key) : path + "." + str(key), out);
  } else if (!deep_equal(left, right)) {
    out.push_back(path + ": " + text::repr(left) + " -> " + text::repr(right));
  }
}
}  // namespace

std::vector<std::string> disagreements(const Dict& scraped, const Dict& overrides) {
  std::vector<std::string> out;
  walk(Value::of(&scraped), Value::of(&overrides), "", out);
  std::ranges::sort(out);
  return out;
}

}  // namespace chunksim::scrape
