#include "derive/search.hpp"

#include <algorithm>
#include <unordered_map>

#include "model/pycompat.hpp"

namespace chunksim {
namespace {

constexpr double kMinRatio = 0.6, kExact = 3.0;
constexpr const char* kEntities[] = {"Monster", "NPC", "Object", "Shop", "Spawn"};
constexpr std::pair<std::string_view, const char*> kEntityTypes[] = {
    {"monster", "Monster"}, {"npc", "NPC"}, {"object", "Object"}, {"shop", "Shop"}};
const std::vector<Sym> kNowhere;

bool by_text(Sym a, Sym b) { return str(a) < str(b); }

std::u32string code_points(std::string_view text) {
  std::u32string out;
  for (std::size_t i = 0; i < text.size();) {
    const auto lead = static_cast<unsigned char>(text[i]);
    const std::size_t size = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    char32_t c = size == 1 ? lead : lead & (0xFF >> (size + 1));
    for (std::size_t k = 1; k < size && i + k < text.size(); ++k)
      c = (c << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
    out.push_back(c);
    i += size;
  }
  return out;
}

double score(std::string_view query, std::string_view candidate) {
  const std::string text = normalise(candidate);
  if (text == query) return kExact;
  if (text.starts_with(query)) return 2;
  if (text.find(query) != std::string::npos) return 1;
  const double ratio = sequence_ratio(query, text);
  return ratio >= kMinRatio ? ratio : 0;
}

bool place_available(Sym place, const SearchScope& scope) {
  const std::string& text = str(place);
  const std::size_t dash = text.find('-');
  const Sym chunk = intern(std::string_view(text).substr(0, dash));
  if (!scope.unlocked->contains(chunk)) return false;
  if (dash == std::string::npos || scope.derived == nullptr) return true;
  const Value* open = sub(scope.derived->reachable, chunk).find(intern(std::string_view(text).substr(dash + 1)));
  return open != nullptr && open->truthy();
}
std::vector<LocationHit> places(const std::vector<Sym>& at, const SearchScope& scope) {
  std::vector<LocationHit> out;
  for (const Sym place : at) out.push_back({place, place_available(place, scope)});
  return out;
}
bool any_open(const std::vector<LocationHit>& hits) {
  return std::ranges::any_of(hits, &LocationHit::available);
}
bool task_valid(const SearchScope& scope, Sym category, Sym name) {
  return scope.derived != nullptr && sub(scope.derived->challenges.valid, category).contains(name);
}
bool is_task(Sym route) { return str(route).starts_with("task:"); }

SourceHit source_hit(const WorldIndex& world, const ItemSource& source, const SearchScope& scope) {
  SourceHit out;
  out.source = source;
  const std::string& route = str(source.route);
  if (is_task(source.route)) {
    out.available = task_valid(scope, intern(std::string_view(route).substr(5)), source.name);
    return out;
  }
  if (route == "spawn") out.locations = places({source.name}, scope);
  else if (route == "shop") out.locations = places(world.places("Shop", source.name), scope);
  else if (route == "drop") out.locations = places(world.places("Monster", source.name), scope);
  else out.locations = places(world.entity_locations(source.name), scope);
  out.available = any_open(out.locations);
  return out;
}

}  // namespace

const std::vector<HandSource>& hand_sources() {
  static const std::vector<HandSource> sources{
      {"Magic secateurs", "shop", "Malignius Mortifer"},
      {"Raw bream", "task:Fishing", "Catch a ~|raw bream|~"},
  };
  return sources;
}

const std::vector<Sym>& WorldIndex::places(std::string_view category, Sym name) const {
  const auto* names = locations.find(intern(category));
  const auto* found = names == nullptr ? nullptr : names->find(name);
  return found == nullptr ? kNowhere : *found;
}
const std::vector<Sym>& WorldIndex::entity_locations(Sym name) const {
  for (const char* category : {"Monster", "NPC", "Object", "Shop"})
    if (const std::vector<Sym>& found = places(category, name); !found.empty()) return found;
  return kNowhere;
}

WorldIndex build_world_index(std::shared_ptr<const ChunkInfo> owner) {
  WorldIndex out;
  const ChunkInfo& info = *owner;
  const Dict& drop_tables = mapping(info.code_items(), "dropTables");
  const Sym shop = intern("shop"), drop = intern("drop"), spawn = intern("spawn");
  const auto add = [&](Sym item, Sym route, Sym name) { out.item_sources[item].push_back({route, name}); };
  const auto expand = [&](Sym item, auto&& each) {
    if (const Value* table = drop_tables.find(item); table != nullptr && table->as_dict() != nullptr)
      for (const auto& [inner, _] : *table->dict) each(inner);
    else
      each(item);
  };
  for (const HandSource& hand : hand_sources()) add(intern(hand.item), intern(hand.route), intern(hand.name));
  for (const auto& [monster, table] : mapping(info.data(), "drops"))
    if (table.as_dict() != nullptr)
      for (const auto& [item, _] : *table.dict) expand(item, [&](Sym made) { add(made, drop, monster); });
  OMap<Dict> contents;
  for (const auto& [skill, activities] : info.skill_items()) {
    if (activities.as_dict() == nullptr) continue;
    for (const auto& [activity, table] : *activities.dict)
      if (table.as_dict() != nullptr)
        for (const auto& [item, _] : *table.dict)
          expand(item, [&](Sym made) {
            add(made, skill, activity);
            contents[activity][made] = Value::boolean(true);
          });
  }
  for (const auto& [name, items] : mapping(info.data(), "shopItems"))
    if (items.as_dict() != nullptr)
      for (const auto& [item, _] : *items.dict) add(item, shop, name);

  for (const char* category : kEntities) out.locations[intern(category)];
  for (const auto& [chunk, body] : info.chunks()) {
    if (body.as_dict() == nullptr) continue;
    for (const char* key : {"Nickname", "Name"})
      if (const Value* name = get(*body.dict, key); name != nullptr && name->is_str()) {
        out.chunk_names[chunk] = name->s;
        break;
      }
    const auto block = [&](Sym place, const Dict& entry) {
      for (const char* category : kEntities)
        for (const auto& [name, _] : mapping(entry, category)) {
          std::vector<Sym>& held = out.locations[intern(category)][name];
          if (held.empty() || held.back() != place) held.push_back(place);
          if (std::string_view(category) == "Spawn") add(name, spawn, place);
        }
    };
    for (const auto& [section, entry] : mapping(*body.dict, "Sections"))
      if (entry.as_dict() != nullptr) block(intern(str(chunk) + "-" + str(section)), *entry.dict);
    block(chunk, *body.dict);
  }
  for (auto& [_, names] : out.locations)
    for (auto& [_n, held] : names) std::ranges::sort(held, by_text);

  for (const Category& category : info.categories()) {
    const Sym route = intern("task:" + str(category.name));
    for (const ChalId id : category.members) {
      const Challenge& c = info.at(id);
      if (c.output == kNoSym) continue;
      const Value* source = get(*c.raw, "Source");
      const bool sold = source != nullptr && source->is_str() && source->s == shop;
      const auto made = [&](Sym item) {
        add(item, route, c.name);
        if (sold) add(item, shop, c.name);
      };
      made(c.output);
      if (const Dict* inside = contents.find(c.output))
        for (const auto& [item, _] : *inside) made(item);
    }
  }
  for (const auto& [boss, _] : mapping(info.code_items(), "bossMonsters")) out.bosses.insert(boss);
  out.info = std::move(owner);
  return out;
}

std::string normalise(std::string_view name) {
  std::string text;
  for (std::size_t i = 0; i < name.size(); ++i) {
    if (i + 1 < name.size() && ((name[i] == '~' && name[i + 1] == '|') || (name[i] == '|' && name[i + 1] == '~'))) {
      ++i;
      continue;
    }
    text += name[i] == '#' || name[i] == '_' ? ' ' : name[i];
  }
  std::string out;
  for (const char c : text) {
    const bool space = c == ' ' || (c >= '\t' && c <= '\r');
    if (!space) out += c;
    else if (out.empty() || out.back() != ' ') out += ' ';
  }
  return py::lower(py::strip(out));
}

double sequence_ratio(std::string_view a_text, std::string_view b_text) {
  const std::u32string a = code_points(a_text), b = code_points(b_text);
  if (a.empty() && b.empty()) return 1.0;
  std::unordered_map<char32_t, std::vector<std::size_t>> places;
  for (std::size_t j = 0; j < b.size(); ++j) places[b[j]].push_back(j);
  // `autojunk`: in a long string, a character that is everywhere is ignored.
  if (b.size() >= 200) std::erase_if(places, [&](const auto& p) { return p.second.size() > b.size() / 100 + 1; });
  struct Span {
    std::size_t alo, ahi, blo, bhi;
  };
  std::vector<Span> pending{{0, a.size(), 0, b.size()}};
  std::vector<std::size_t> lengths(b.size() + 1, 0), next(b.size() + 1, 0);
  std::size_t matches = 0;
  while (!pending.empty()) {
    const auto [alo, ahi, blo, bhi] = pending.back();
    pending.pop_back();
    std::size_t besti = alo, bestj = blo, size = 0;
    std::ranges::fill(lengths, 0);
    for (std::size_t i = alo; i < ahi; ++i) {
      std::ranges::fill(next, 0);
      if (const auto at = places.find(a[i]); at != places.end())
        for (const std::size_t j : at->second) {
          if (j < blo) continue;
          if (j >= bhi) break;
          const std::size_t run = next[j + 1] = lengths[j] + 1;
          if (run > size) {
            besti = i + 1 - run;
            bestj = j + 1 - run;
            size = run;
          }
        }
      std::swap(lengths, next);
    }
    // Junk characters may still extend a match they did not start.
    while (besti > alo && bestj > blo && a[besti - 1] == b[bestj - 1]) --besti, --bestj, ++size;
    while (besti + size < ahi && bestj + size < bhi && a[besti + size] == b[bestj + size]) ++size;
    if (size == 0) continue;
    matches += size;
    if (alo < besti && blo < bestj) pending.push_back({alo, besti, blo, bestj});
    if (besti + size < ahi && bestj + size < bhi) pending.push_back({besti + size, ahi, bestj + size, bhi});
  }
  return 2.0 * static_cast<double>(matches) / static_cast<double>(a.size() + b.size());
}

std::vector<std::string> rank(std::string_view query, const std::vector<std::string>& candidates,
                              std::size_t limit) {
  const std::string text = normalise(query);
  std::vector<std::pair<double, std::string>> scored;
  if (!text.empty())
    for (const std::string& name : candidates)
      if (const double value = score(text, name); value > 0) scored.emplace_back(-value, name);
  std::ranges::stable_sort(scored);
  std::vector<std::string> out;
  for (const auto& [_, name] : scored)
    if (out.size() < limit) out.push_back(name);
  return out;
}

std::vector<SearchHit> search(const WorldIndex& world, std::string_view query, const SearchScope& scope) {
  const std::string text = normalise(query);
  std::vector<SearchHit> out;
  if (text.empty()) return out;
  const auto wanted = [&scope](std::string_view type) {
    return scope.types.empty() || std::ranges::find(scope.types, type) != scope.types.end();
  };
  struct Candidate {
    double score;
    std::string_view type;
    Sym category, name;
  };
  std::vector<Candidate> found;
  const auto consider = [&](std::string_view type, Sym category, Sym name) {
    if (const double value = score(text, str(name)); value > 0) found.push_back({value, type, category, name});
  };
  if (wanted("item")) {
    std::unordered_set<Sym> placed;
    for (const auto& [_, category] : kEntityTypes)
      for (const auto& [name, _n] : *world.locations.find(intern(category))) placed.insert(name);
    for (const auto& [name, sources] : world.item_sources)
      if (!placed.contains(name) || !std::ranges::all_of(sources, [](const ItemSource& s) { return is_task(s.route); }))
        consider("item", kNoSym, name);
  }
  for (const auto& [type, category] : kEntityTypes)
    if (wanted(type))
      for (const auto& [name, _] : *world.locations.find(intern(category))) consider(type, intern(category), name);
  if (wanted("task"))
    for (const Category& category : world.info->categories())
      for (const ChalId id : category.members) consider("task", category.name, world.info->at(id).name);
  if (std::ranges::any_of(found, [](const Candidate& c) { return c.score == kExact; }))
    std::erase_if(found, [](const Candidate& c) { return c.score != kExact; });
  std::ranges::stable_sort(found, [](const Candidate& a, const Candidate& b) {
    if (a.score != b.score) return a.score > b.score;
    if (a.type != b.type) return a.type < b.type;
    if (a.type == "task" && a.category != b.category)
      return str(a.category) + '\0' < str(b.category) + '\0';
    return str(a.name) < str(b.name);
  });
  const auto count = static_cast<long long>(found.size());
  const long long keep = scope.limit < 0 ? std::max(0LL, count + scope.limit) : std::min(count, scope.limit);
  for (long long i = 0; i < keep; ++i) {
    const Candidate& c = found[static_cast<std::size_t>(i)];
    SearchHit& hit = out.emplace_back();
    hit.type = c.type;
    hit.name = c.name;
    if (c.type == "item") {
      for (const ItemSource& source : *world.item_sources.find(c.name))
        hit.sources.push_back(source_hit(world, source, scope));
      hit.available = std::ranges::any_of(hit.sources, &SourceHit::available);
    } else if (c.type == "task") {
      hit.category = c.category;
      hit.available = task_valid(scope, c.category, c.name);
    } else {
      hit.locations = places(world.places(str(c.category), c.name), scope);
      hit.available = any_open(hit.locations);
      hit.boss = c.type == "monster" && world.bosses.contains(c.name);
      for (const auto& [item, sources] : world.item_sources)
        if (std::ranges::any_of(sources, [&](const ItemSource& s) { return s.name == c.name; }))
          hit.provides.push_back(item);
      std::ranges::sort(hit.provides, by_text);
    }
  }
  return out;
}

}  // namespace chunksim
