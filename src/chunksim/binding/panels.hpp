// `chunksim._engine.panels`: one function for each question a panel asks.
//
// A `Shelf` is what a server keeps for as long as it runs - the parsed export,
// the task names, the digests every stored answer is filed under - and a
// `Prices` is the reference data for one map. Everything else is asked for
// per request and answered as plain data. The GIL is let go for anything that
// derives or prices, so a slow panel does not stop the page.
#pragma once
#include <nanobind/stl/tuple.h>

#include "binding/costing.hpp"
#include "binding/derive.hpp"
#include "costing/coverage.hpp"
#include "costing/drilldown.hpp"
#include "costing/instanced.hpp"
#include "costing/slayer.hpp"
#include "derive/active_tasks.hpp"
#include "derive/boosts.hpp"
#include "derive/other_tasks.hpp"
#include "derive/unlock.hpp"
#include "model/edits.hpp"
#include "model/experience.hpp"
#include "model/summary.hpp"
#include "remote/pages.hpp"
#include "runs/batch.hpp"
#include "runs/pool.hpp"
#include "store/derived_cache.hpp"

namespace chunksim::binding {

struct Prices {
  std::shared_ptr<const runs::Pricer> pricer;        // with the calculator, where there is one
  std::shared_ptr<const costing::ReferenceBlobs> blobs;
};
using DerivedRef = std::shared_ptr<const Derived>;

inline derived_cache::Pricing priced(const runs::World& shelf, const Prices& prices, const MapState& state, const Dict& unlocked,
                                     const Derived& derived, const cache::Root& root) {
  return derived_cache::enrich(
      [&] {
        runs::Pool pool(std::min(runs::available_cores(), 8u));
        costing::PricedState found = costing::priced_heuristics(prices.pricer->reference, state, derived, {}, pool.spread());
        return derived_cache::Pricing{std::move(found.heuristics), std::move(found.coverage)};
      },
      derived_cache::Keys(state, shelf.digests).enrichment(unlocked, prices.pricer->digests), {.root = root});
}

inline Value step_dict(const costing::MaterialStep& step, bool rated, Arena& arena) {
  List* children = arena.list();
  for (const costing::MaterialStep& child : step.children) children->push_back(step_dict(child, rated, arena));
  Obj out(arena);
  out("label", text_value(step.label))("detail", text_value(step.detail))("children", Value::of(children));
  if (!rated) return out("hours", Value::real(step.hours));
  return out("hours", Value::real(py::round(step.hours, 6)))("quantity", Value::real(step.quantity))(
      "source", text_value(step.source))("per_hour", Value::real(py::round(step.per_hour, 2)));
}

// Challenges out of a Python dict, compiled as the export's own are.
class Stated {
 public:
  explicit Stated(const std::vector<nb::handle>& given) {
    auto arena = std::make_shared<Arena>();
    Dict* rows = arena->dict();
    for (std::size_t i = 0; i < given.size(); ++i) (*rows)[name(i)] = Value::of(&dict_arg(given[i], *arena));
    const Dict* root = Obj(*arena)("challenges", Obj(*arena)("Stated", Value::of(rows))).operator Value().dict;
    info_.emplace(arena, root);
  }
  const Challenge& at(std::size_t i) const { return info_->at(info_->find(intern("Stated"), name(i))); }

 private:
  static Sym name(std::size_t i) { return intern(std::to_string(i)); }
  std::optional<ChunkInfo> info_;
};

inline boosts::Context boosting(const MapState& state, const Derived& derived) {
  return {*state.info, *state.rules, derived.challenges.available_items, derived.index};
}

// The highest level each skill has already been taken to, by what is ticked
// and by what the map holds as its current method.
inline OMap<double> proven_levels(const MapState& state, const Derived& derived) {
  OMap<double> highest;
  const auto raise = [&](Sym skill, Sym name) {
    const ChunkInfo& info = *state.info;
    std::optional<double> level;
    const ChalId id = info.find(skill, name);
    const Challenge* challenge = id != kNoChal && info.at(id).defined ? &info.at(id) : nullptr;
    const Value* stated = challenge == nullptr ? nullptr : get(*challenge->raw, "Level");
    if (stated != nullptr && stated->is_strict_num())
      level = boosts::completed_ceiling(boosting(state, derived), skill, *challenge, stated->num());
    else
      level = level_proven_elsewhere(info, skill, name);
    if (level) {
      double& held = highest[skill];
      held = std::max(held, *level);
    }
  };
  for (const auto& [skill, names] : *state.completed_challenges)
    if (names.as_dict() != nullptr)
      for (const auto& [name, _] : *names.dict) raise(skill, name);
  for (const auto& [skill, tasks] : derived.tasks)
    if (tasks.active != kNoSym && !str(tasks.active).empty()) raise(skill, tasks.active);
  return highest;
}

inline void bind_panels(nb::module_& m) {
  auto p = m.def_submodule("panels");
  using runs::World;
  using Root = cache::Root;
  using Text = std::string;
  const auto root = "root"_a.none() = nb::none();
  const auto plain = [](const auto& result) {
    Arena arena;
    return from_value(as_dict(result, arena));
  };

  nb::class_<World>(p, "Shelf")
      .def("__init__", [](World* self, nb::handle chunkinfo, nb::handle tasks_map, const Text& chunkinfo_digest, const Text& tasks_digest) {
        auto arena = std::make_shared<Arena>();
        new (self) World();
        const Dict* data = &dict_arg(chunkinfo, *arena);
        self->info = std::make_shared<const ChunkInfo>(arena, data);
        self->tasks_map = firebase::reverse_tasks_map(dict_arg(tasks_map, *arena));
        self->digests = {chunkinfo_digest, tasks_digest};
      }, "chunkinfo"_a, "tasks_map"_a, "chunkinfo_digest"_a, "tasks_digest"_a)
      .def("search", [plain](const World&, const WorldIndex& index, const Text& query, const std::optional<std::vector<Text>>& types,
                             nb::handle unlocked, const Derived* derived, long long limit) {
        Arena arena;
        SearchScope options;
        if (derived != nullptr) options.unlocked = &dict_arg(unlocked, arena), options.derived = derived;
        if (types) options.types = *types;
        options.limit = limit;
        nb::list out;
        for (const SearchHit& hit : search(index, query, options)) out.append(plain(hit));
        return out;
      }, "index"_a, "query"_a, "types"_a.none(), "unlocked"_a.none(), "derived"_a.none(), "limit"_a)
      .def("index", [](const World& shelf) { return std::make_shared<WorldIndex>(build_world_index(shelf.info)); })
      .def("scrape", [](const World& shelf, nb::object say, double timeout) {
        Arena arena;
        const scrape::Result found = online([&] {
          return scrape::scrape(*shelf.info, arena, timeout, [&say](const std::string& step) {
            const nb::gil_scoped_acquire hold;
            say(step);
          });
        });
        return nb::make_tuple(from_value(Value::of(found.config)), tally(found.coverage), tally(found.sources), counted(found.counts),
                              found.sheet_error, found.summary());
      }, "say"_a, "timeout"_a = api::kDefaultTimeout);

  p.def("load_map", [](const World& shelf, nb::handle payload) {
    Arena arena;
    LoadedMap loaded = load_map_state(dict_arg(payload, arena), shelf.info, &shelf.tasks_map);
    const nb::object unlocked = from_value(Value::of(loaded.unlocked));
    return nb::make_tuple(std::make_shared<MapState>(std::move(loaded.state)), unlocked);
  }, "shelf"_a, "payload"_a);
  // The same map with nothing marked as ticked during the chunk in play.
  p.def("committed", [](const MapState& state) {
    auto out = std::make_shared<MapState>(state);
    out->checked_challenges = &kEmptyDict;
    return out;
  });
  p.def("derive", [](const World& shelf, const MapState& state, nb::handle unlocked, const Root& at) {
    Arena arena;
    const Dict& held = dict_arg(unlocked, arena);
    const nb::gil_scoped_release free;
    return std::const_pointer_cast<Derived>(derived_cache::derive(state, held, derived_cache::Keys(state, shelf.digests), {.root = at}));
  }, "shelf"_a, "state"_a, "unlocked"_a, root);

  // What a panel of tasks is drawn from.
  p.def("branches", [plain](const Derived& derived) {
    nb::dict out;
    out["other_tasks"] = plain(derived.other);
    out["task_classification"] = plain(derived.tasks);
    out["bis"] = plain(derived.bis);
    out["reachable_sections"] = plain(derived.reachable);
    out["expanded_chunks"] = from_value(Value::of(&derived.expanded));
    return out;
  });
  p.def("checked_challenges", [](const MapState& state) { return from_value(Value::of(state.checked_challenges)); });
  p.def("proven_levels", [](const MapState& state, const Derived& derived) { return binding::plain(proven_levels(state, derived)); });
  // `(level, boost)` for a method, or `None` where nothing states a level.
  p.def("requirement", [](const MapState& state, const Derived& derived, const Text& skill, const Text& name) -> nb::object {
    const Sym in = intern(skill), task = intern(name);
    const ChalId id = state.info->find(in, task);
    const Challenge* challenge = id != kNoChal && state.info->at(id).defined ? &state.info->at(id) : nullptr;
    const Value* level = sub(derived.challenges.valid, in).find(task);
    if (level == nullptr || !level->is_strict_num()) level = challenge == nullptr ? nullptr : get(*challenge->raw, "Level");
    if (level == nullptr || !level->is_strict_num()) return nb::none();
    const boosts::Best best = boosts::best_boost(boosting(state, derived), in, challenge, level->num());
    return nb::make_tuple(level->num(), best.best + best.saw);
  }, "state"_a, "derived"_a, "skill"_a, "name"_a);
  // Which of two challenges the active list keeps, and which group one is filed under - of
  // challenges handed over as the export writes them.
  p.def("wins_tie", [](nb::handle challenger, nb::handle incumbent) {
    const Stated stated({challenger, incumbent});
    return wins_tie(stated.at(0), stated.at(1), kEmptyDict);
  });
  p.def("group_of", [](const Text& category, const Text& name, nb::handle challenge) {
    const Stated stated({challenge});
    return group_of(category, intern(name), &stated.at(0));
  });
  p.def("area_connections", [](nb::handle unlocked, const World& shelf) {
    Arena arena;
    nb::dict out;
    for (const auto& [area, from] : area_connections(dict_arg(unlocked, arena), *shelf.info)) out[text_of(area)] = from_names(from);
    return out;
  });
  p.def("neighbours", [plain](const World& shelf, const MapState& state, nb::handle unlocked, const Derived& derived) {
    Arena arena;
    nb::list out;
    for (const Neighbour& found : eligible_neighbours(state, dict_arg(unlocked, arena), derived, SectionGraph(*shelf.info)))
      out.append(plain(found));
    return out;
  });
  p.def("compare", [plain](const Derived& before, const Derived& after, nb::handle was, nb::handle now, const Text& map1, const Text& map2) {
    Arena arena;
    const StateDelta delta = compare(before, after, dict_arg(was, arena), dict_arg(now, arena), map1, map2);
    nb::dict counts;
    for (const auto& [branch, sizes] : delta.counts()) counts[nb::str(branch.data(), branch.size())] = nb::make_tuple(sizes.first, sizes.second);
    return nb::make_tuple(counts, plain(delta));
  });
  nb::class_<UnlockDelta>(p, "UnlockDelta")
      .def("as_dict", [plain](const UnlockDelta& delta) { return plain(delta); })
      .def("counts", [](const UnlockDelta& delta) {
        std::size_t sections = 0;
        for (const auto& [_, opened] : delta.new_sections) sections += opened.size();
        return nb::make_tuple(delta.task_count(), sections, delta.bis_upgrades.size());
      });
  p.def("unlock", [](const World& shelf, const MapState& state, nb::handle unlocked, const Derived& before, const Text& chunk, const Root& at) {
    Arena arena;
    Dict held = dict_arg(unlocked, arena);
    const nb::gil_scoped_release free;
    held[intern(chunk)] = Value::boolean(true);
    const auto after = derived_cache::derive(state, held, derived_cache::Keys(state, shelf.digests), {.root = at});
    return delta_from(before, *after, intern(chunk), &state);
  }, "shelf"_a, "state"_a, "unlocked"_a, "before"_a, "chunk"_a, root);

  // --- prices ---

  // The numbers as they are written down, which reading needs no export for.
  using Layers = costing::ReferenceBlobs;
  p.def("layers", [](const Root& at, const std::optional<Text>& map_id) {
    return std::const_pointer_cast<Layers>(
        costing::load_reference(at, map_id ? std::optional<std::string_view>(*map_id) : std::nullopt));
  }, root, "map_id"_a.none() = nb::none());
  nb::class_<Prices>(p, "Prices")
      .def("__init__", [](Prices* self, const World& shelf, std::shared_ptr<Layers> layers, const Root& at, const std::optional<Text>& map_id) {
        const std::optional<std::string_view> id = map_id ? std::optional<std::string_view>(*map_id) : std::nullopt;
        new (self) Prices{std::make_shared<const runs::Pricer>(runs::Pricer{
                              costing::Reference(shelf.info, layers, costing::dps_bridge::kAvailable), derived_cache::pricing_digests(at, id)}),
                          layers};
      }, "shelf"_a, "layers"_a, root, "map_id"_a.none() = nb::none())
      .def_prop_ro("heuristics", [](const Prices& self) { return self.pricer->reference.heuristics; });
  p.def("price", [](const World& shelf, const Prices& prices, const MapState& state, nb::handle unlocked, const Derived& derived, const Root& at) {
    Arena arena;
    const Dict& held = dict_arg(unlocked, arena);
    const nb::gil_scoped_release free;
    return priced(shelf, prices, state, held, derived, at).heuristics;
  }, "shelf"_a, "prices"_a, "state"_a, "unlocked"_a, "derived"_a, root);
  p.def("estimate", [](const World& shelf, const Prices& prices, const MapState& state, nb::handle unlocked, const Derived& derived, const Root& at) {
    Arena arena;
    const Dict& held = dict_arg(unlocked, arena);
    Value answer, coverage;
    {
      const nb::gil_scoped_release free;
      const derived_cache::Pricing found = priced(shelf, prices, state, held, derived, at);
      answer = costing::as_dict(costing::estimate(prices.pricer->reference, state, derived, found.heuristics,
                                                  costing::effective_levels(state, *prices.blobs)), arena);
      if (found.coverage) coverage = costing::as_dict(*found.coverage, arena);
    }
    nb::dict out = nb::cast<nb::dict>(from_value(answer));
    out["scraped_rates"] = prices.blobs->scraped_found;
    out["dps"] = from_value(coverage);
    return out;
  }, "shelf"_a, "prices"_a, "state"_a, "unlocked"_a, "derived"_a, root);
  p.def("training", [](const World& shelf, const Prices& prices, const MapState& state, nb::handle unlocked, const Derived& derived,
                       const std::optional<Text>& skill, const Root& at) {
    namespace coverage = costing::coverage;
    Arena arena;
    const Dict& held = dict_arg(unlocked, arena);
    const costing::Heuristics rates = [&] {
      const nb::gil_scoped_release free;
      return priced(shelf, prices, state, held, derived, at).heuristics;
    }();
    const costing::SkillLevels levels = costing::effective_levels(state, *prices.blobs);
    nb::dict out, best, at_level, methods;
    for (const Sym name : coverage::skills()) {
      const int* level = levels.find(name);
      at_level[text_of(name)] = level == nullptr ? 1 : *level;
      const auto option = coverage::best_method(derived, *shelf.info, rates, levels, name);
      best[text_of(name)] = option ? from_value(costing::as_dict(*option, arena)) : nb::none();
    }
    if (skill && !skill->empty()) {
      nb::list options;
      for (const auto& option : costing::training_options(derived, *shelf.info, rates, intern(*skill)))
        options.append(from_value(costing::as_dict(option, arena)));
      methods[skill->c_str()] = options;
    }
    out["levels"] = at_level;
    out["best"] = best;
    out["methods"] = methods;
    return out;
  }, "shelf"_a, "prices"_a, "state"_a, "unlocked"_a, "derived"_a, "skill"_a.none() = nb::none(), root);
  p.def("training_options", [](const World& shelf, const Derived& derived, const costing::Heuristics& rates, const Text& skill) {
    Arena arena;
    nb::list out;
    for (const auto& option : costing::training_options(derived, *shelf.info, rates, intern(skill)))
      out.append(from_value(costing::as_dict(option, arena)));
    return out;
  });
  p.def("method_materials", [](const World& shelf, const Prices& prices, const MapState& state, nb::handle unlocked, const Derived& derived,
                               const Text& skill, const Text& task, const Root& at) {
    Arena arena;
    const Dict& held = dict_arg(unlocked, arena);
    Value out;
    {
      const nb::gil_scoped_release free;
      const auto rates = priced(shelf, prices, state, held, derived, at);
      if (const auto found = costing::method_materials(prices.pricer->reference, state, derived, rates.heuristics, intern(skill), intern(task)))
        out = step_dict(*found, true, arena);
    }
    return from_value(out);
  }, "shelf"_a, "prices"_a, "state"_a, "unlocked"_a, "derived"_a, "skill"_a, "task"_a, root);
  p.def("item_routes", [](const World& shelf, const Prices& prices, const MapState& state, nb::handle unlocked, const Derived& derived,
                          const Text& item, const Root& at) {
    Arena arena;
    const Dict& held = dict_arg(unlocked, arena);
    List* rows = arena.list();
    {
      const nb::gil_scoped_release free;
      costing::DrillDown walk(prices.pricer->reference, state, derived, priced(shelf, prices, state, held, derived, at).heuristics);
      for (const costing::ItemRoute& found : walk.routes(intern(item)))
        rows->push_back(Obj(arena)("route", text_value(found.route))("provider", name_value(found.provider))(
            "hours", Value::real(found.priced->hours))("detail", text_value(found.priced->text())));
    }
    return from_value(Value::of(rows));
  }, "shelf"_a, "prices"_a, "state"_a, "unlocked"_a, "derived"_a, "item"_a, root);
  p.def("route_materials", [](const World& shelf, const Prices& prices, const MapState& state, nb::handle unlocked, const Derived& derived,
                              const Text& item, const Text& route, const Text& provider, const Root& at) {
    Arena arena;
    const Dict& held = dict_arg(unlocked, arena);
    Value out;
    {
      const nb::gil_scoped_release free;
      costing::DrillDown walk(prices.pricer->reference, state, derived, priced(shelf, prices, state, held, derived, at).heuristics);
      if (const auto found = walk.step(intern(item), route, intern(provider))) out = step_dict(*found, false, arena);
    }
    return from_value(out);
  }, "shelf"_a, "prices"_a, "state"_a, "unlocked"_a, "derived"_a, "item"_a, "route"_a, "provider"_a, root);
  // What one roll of a run cost, itemised.
  p.def("roll_cost", [](const World& shelf, const Prices& prices, nb::handle payload, const std::vector<std::vector<Text>>& held,
                        const std::vector<Text>& ending, const Root& at) {
    Arena arena;
    const Dict& base = dict_arg(payload, arena);
    const auto opened = [](const std::vector<Text>& chunks) {
      Dict out;
      for (const Text& chunk : chunks) out[intern(chunk)] = Value::boolean(true);
      return out;
    };
    std::vector<Dict> steps;
    for (const auto& chunks : held) steps.push_back(opened(chunks));
    Value answer;
    {
      const nb::gil_scoped_release free;
      answer = costing::as_dict(runs::price_detail(shelf, *prices.pricer, base, steps, opened(ending), at), arena);
    }
    return from_value(answer);
  }, "shelf"_a, "prices"_a, "payload"_a, "held"_a, "ending"_a, root);

  // --- one number, for the box that edits it ---

  p.def("wait_hours", [](const World& shelf, const costing::Heuristics& rates, const MapState& state, const Derived& derived,
                         const Text& master, const Text& task) -> std::optional<double> {
    const costing::SkillLevels goals = costing::goal_levels(state, derived, costing::infer_levels(state));
    const int* combat = goals.find(intern("Combat"));
    for (const auto& found : costing::slayer::master_rates(
             *shelf.info, rates, {derived.index.monsters, derived.challenges.valid, goals, derived.expanded, derived.reachable,
                                  derived.index.npcs, combat == nullptr ? 126 : *combat}))
      if (str(found.master) == master) return found.hours_to_be_assigned(intern(task));
    return std::nullopt;
  });

  // What one override path resolves to, for the branches with a single number behind them.
  p.def("effective", [](const std::vector<Text>& parts, const costing::Heuristics& rates) -> std::optional<double> {
    const Text& branch = parts.at(0);
    const Sym key = intern(parts.at(1)), leaf = parts.size() > 2 ? intern(parts[2]) : kNoSym;
    const auto held = [](const OMap<double>& table, Sym name) -> std::optional<double> {
      const double* found = table.find(name);
      return found == nullptr ? std::nullopt : std::optional(*found);
    };
    if (branch == "monsters") return rates.kills_per_hour(key).value;
    if (branch == "quests") return rates.quest_hours(key).hours;
    if (branch == "currencies") return held(rates.currency_per_hour, key);
    if (branch == "actions") return held(rates.action_seconds, key).value_or(costing::kDefaultActionSeconds);
    if (branch == "rarities") return held(rates.rarities, intern(py::lower(parts[1])));
    if (branch == "runs") return costing::instanced::run_seconds(key, rates.run_seconds);
    if (branch == "superiors") {
      const auto* found = rates.superiors.find(key);
      return found == nullptr ? std::nullopt : std::optional(found->spawn_rate);
    }
    if (branch == "monster_stats") {
      const auto* found = rates.monster_stats.find(key);
      return found == nullptr ? std::nullopt : std::optional(found->hitpoints);
    }
    if (branch == "shops") {
      const auto* shop = rates.shop_prices.find(key);
      const auto* found = shop == nullptr ? nullptr : shop->find(leaf);
      return found == nullptr ? std::nullopt : std::optional(found->price);
    }
    if (branch == "slayer") {
      const auto* master = rates.slayer.find(key);
      const auto* found = master == nullptr ? nullptr : master->find(leaf);
      return found == nullptr ? std::nullopt : std::optional(found->kills_per_hour);
    }
    if (branch == "wait") {
      const auto* master = rates.wait_hours.find(key);
      return master == nullptr ? std::nullopt : held(*master, leaf);
    }
    if (branch == "training") {
      const auto* task = rates.training.find(key);
      if (const auto* pinned = task == nullptr ? nullptr : task->find(leaf)) return pinned->value;
      // The top of the curve: `training_bands` takes a running maximum.
      const std::string wanted = "training/" + parts[1] + "/" + parts.at(2);
      std::optional<double> best;
      for (const auto& [skill, methods] : rates.computed)
        for (const costing::ComputedMethod& method : methods)
          if (method.knob == wanted && method.xp_per_hour > 0) best = std::max(best.value_or(0.0), method.xp_per_hour);
      return best;
    }
    return std::nullopt;
  }, "parts"_a, "heuristics"_a);
  // Rates laid from a config alone, `computed` being `(skill, method, xp, level, knob)` rows.
  p.def("rates", [](nb::handle config, const std::vector<Text>& bosses,
                    const std::vector<std::tuple<Text, Text, double, int, Text>>& computed) {
    Arena arena;
    std::unordered_set<Sym> named;
    for (const Text& boss : bosses) named.insert(intern(boss));
    costing::Heuristics out = costing::load(dict_arg(config, arena), std::move(named));
    for (const auto& [skill, method, xp, level, knob] : computed) {
      costing::ComputedMethod row;
      row.method = intern(method), row.xp_per_hour = xp, row.level = level, row.knob = knob;
      out.computed[intern(skill)].push_back(std::move(row));
    }
    return out;
  }, "config"_a, "bosses"_a = std::vector<Text>{}, "computed"_a = std::vector<std::tuple<Text, Text, double, int, Text>>{});

  // --- levels ---

  p.def("player_levels", [](const MapState& state, const Prices& prices) {
    nb::dict out;
    for (const auto& [skill, found] : costing::resolve_levels(state, prices.blobs->levels(), prices.blobs->linked_experience, prices.blobs->set_experience))
      out[text_of(skill)] = nb::make_tuple(found.level, found.source, found.floor, found.experience);
    return out;
  });
  p.def("player", [](const Prices& prices) {
    nb::list set;
    for (const auto& [skill, _] : prices.blobs->set_experience) set.append(text_of(skill));
    return nb::make_tuple(prices.blobs->rsn == kNoSym ? "" : str(prices.blobs->rsn), !prices.blobs->linked_experience.empty(), set);
  });
  p.def("xp_for_level", &xp_for_level);
  p.def("level_for_xp", &level_for_xp);

  // --- maps ---

  p.def("summary", [](nb::handle payload) {
    Arena arena;
    const Summary found = summarise(dict_arg(payload, arena));
    nb::dict out, active;
    for (const auto& [name, count] : found.active_tasks) active[name.c_str()] = count;
    out["unlocked_chunks"] = found.unlocked_chunks;
    out["chunk_order_entries"] = found.chunk_order_entries;
    out["rules_enabled"] = found.rules_enabled;
    out["rules_total"] = found.rules_total;
    out["active_tasks"] = active;
    out["active_task_total"] = found.active_task_total();
    return out;
  });
  const auto options = [](const Text& name, const Text& base_map, const std::optional<Text>& fetched_at, const Dict& payload, const Root& at) {
    runs::SaveOptions out;
    out.name = name, out.base_map = base_map, out.base_fetched_at = fetched_at, out.payload = &payload, out.root = at;
    return out;
  };
  const auto chunk_syms = [](const std::vector<Text>& chunks) {
    std::vector<Sym> out;
    for (const Text& chunk : chunks) out.push_back(intern(chunk));
    return out;
  };
  const auto saved = [](const runs::Saved& found) {
    return nb::make_tuple(found.name, found.ticks, from_names(found.chunks), found.unlocked_chunks);
  };
  p.def("save_unlock", [=](const Text& name, nb::handle payload, const UnlockDelta& delta, const Text& base_map, const std::optional<Text>& fetched_at, const Root& at) {
    Arena arena;
    return saved(runs::save_unlock(options(name, base_map, fetched_at, dict_arg(payload, arena), at), delta));
  }, "name"_a, "payload"_a, "delta"_a, "base_map"_a, "base_fetched_at"_a.none() = nb::none(), root);
  p.def("save_edit", [=](const Text& name, nb::handle payload, nb::handle ticked, const std::vector<Text>& unlocked, const Text& base_map,
                         const std::optional<Text>& fetched_at, bool replace, const Root& at) {
    Arena arena;
    Ticks ticks;
    for (const auto& [category, names] : dict_arg(ticked, arena))
      if (names.as_list() != nullptr) {
        std::vector<Sym>& mine = ticks.emplace_back(category, std::vector<Sym>{}).second;
        for (const Value& task : *names.list) mine.push_back(task.s);
      }
    return saved(runs::save_edit(options(name, base_map, fetched_at, dict_arg(payload, arena), at), ticks, chunk_syms(unlocked), replace));
  }, "name"_a, "payload"_a, "ticked"_a, "unlocked"_a, "base_map"_a, "base_fetched_at"_a.none() = nb::none(), "replace"_a = false, root);
  p.def("save_snapshot", [=](const Text& name, nb::handle payload, nb::handle ledger, const std::vector<Text>& chunks, const Text& base_map, const Root& at) {
    Arena arena;
    const Value rolls = to_value(ledger, arena);
    return saved(runs::save_snapshot(options(name, base_map, std::nullopt, dict_arg(payload, arena), at), *rolls.list, chunk_syms(chunks)));
  }, "name"_a, "payload"_a, "ledger"_a, "chunks"_a, "base_map"_a, root);
}

}  // namespace chunksim::binding
