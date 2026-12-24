// `costing/` as Python sees it: plain data out, for the shadow comparison.
#pragma once
#include "binding/convert.hpp"
#include "costing/as_dict.hpp"
#include "costing/gathering.hpp"
#include "costing/heuristics.hpp"
#include "costing/estimate.hpp"
#include "costing/inputs.hpp"
#include "derive/pipeline.hpp"

namespace chunksim::binding {

inline nb::object name_of(Sym sym) { return sym == kNoSym ? nb::none() : nb::object(nb::str(str(sym).c_str())); }
inline nb::object plain(double value) { return nb::float_(value); }
inline nb::object plain(Sym value) { return name_of(value); }
inline nb::object plain(const std::optional<double>& value) { return value ? nb::object(nb::float_(*value)) : nb::none(); }
inline nb::object plain(const costing::Rate& r) { return nb::make_tuple(r.value, name_of(r.source), name_of(r.match)); }
inline nb::object plain(const costing::QuestRate& r) {
  return nb::make_tuple(r.hours, name_of(r.length), name_of(r.difficulty), name_of(r.source));
}
inline nb::object plain(const costing::Superior& s) { return nb::make_tuple(name_of(s.name), name_of(s.base), s.spawn_rate); }
inline nb::object plain(const costing::SlayerTask& t) {
  return nb::make_tuple(t.mean_count, t.xp_per_kill, t.kills_per_hour, name_of(t.source), t.extended_count, t.extended);
}
inline nb::object plain(const costing::MonsterStats& m) {
  return nb::make_tuple(name_of(m.name), m.hitpoints, m.experience_bonus, m.combat_level);
}
inline nb::object plain(const costing::AttackSpell& s) {
  return nb::make_tuple(name_of(s.name), s.level, s.experience, name_of(s.spellbook));
}
inline nb::object plain(const costing::Bone& b) { return nb::make_tuple(name_of(b.name), b.experience, b.level); }
inline nb::object plain(const costing::Altar& a) { return nb::make_tuple(name_of(a.name), a.base, a.lit); }
inline nb::object plain(const costing::Crop& c) {
  return nb::make_tuple(name_of(c.name), name_of(c.patch), c.level, c.experience, c.plant_experience, name_of(c.seed),
                        c.seeds_per_patch);
}
inline nb::object plain(const costing::Pickpocket& p) { return nb::make_tuple(p.level, p.experience, p.low, p.high); }
inline nb::object plain(const costing::ShopPrice& p) {
  return nb::make_tuple(p.price, name_of(p.currency), plain(p.stock), plain(p.restock_seconds));
}
inline nb::object plain(const costing::ComputedMethod& m) {
  return nb::make_tuple(name_of(m.method), m.xp_per_hour, m.level ? nb::object(nb::int_(*m.level)) : nb::none(),
                        name_of(m.match), m.knob);
}
inline nb::object plain(const costing::gathering::NodeRate& r) {
  return nb::make_tuple(name_of(r.task), name_of(r.skill), r.level, r.xp_per_hour, r.experience, r.chance,
                        r.roll_seconds, r.duty, r.node, r.tool, r.bank_seconds_per_item, name_of(r.provenance));
}
template <class V> nb::object plain(const OMap<V>& table);
inline nb::object plain(const costing::MaterialCost& c) {
  return nb::make_tuple(c.experience, plain(c.items), name_of(c.kind), plain(c.ticks));
}
template <class T>
nb::object plain(const std::vector<T>& items);
inline nb::object plain(const std::string& text) { return nb::str(text.c_str(), text.size()); }
inline nb::object plain(const costing::slayer::TaskRate& t) {
  return nb::make_tuple(name_of(t.task), t.weight, t.mean_count, t.xp_per_kill, t.kills_per_hour, t.defaulted);
}
inline nb::object plain(const costing::slayer::MasterRate& m) {
  return nb::make_tuple(name_of(m.master), m.xp_per_hour, plain(m.tasks), m.coverage);
}
inline nb::object plain(const costing::TaskEstimate& t) {
  return nb::make_tuple(t.task, t.bucket, t.hours, t.detail, plain(t.knobs));
}
inline nb::object plain(const costing::ItemEstimate& i) {
  return nb::make_tuple(i.item, i.bucket, i.hours, i.detail, i.source, plain(i.tasks), i.group, plain(i.knobs));
}
inline nb::object plain(const costing::TrainingBand& b) {
  return nb::make_tuple(b.level_from, b.level_to, b.xp, b.xp_per_hour, b.method, name_of(b.match), b.published_xp_per_hour,
                        b.knob);
}
inline nb::object plain(const costing::SkillEstimate& s) {
  return nb::make_tuple(name_of(s.skill), name_of(s.goal), s.current_level, s.target_level, s.xp, s.xp_per_hour, s.method,
                        s.hours, s.defaulted, plain(s.bands), s.floor_xp, s.xp_from_quests, s.days, s.xp_from_combat,
                        plain(s.knobs), s.effective_level);
}
inline nb::object plain(const costing::UnpricedSkill& s) {
  return nb::make_tuple(name_of(s.skill), name_of(s.goal), s.current_level, s.target_level, s.xp, s.reason);
}
inline nb::object plain(const costing::LampGrant& l) { return nb::make_tuple(l.quest, plain(l.skills), l.xp, l.count); }
template <class T>
nb::object plain(const std::vector<T>& items) {
  nb::list out;
  for (const T& item : items) out.append(plain(item));
  return nb::tuple(out);
}
template <class V>
nb::object plain(const OMap<V>& table) {
  nb::dict out;
  for (const auto& [name, value] : table) out[name_of(name)] = plain(value);
  return out;
}

inline nb::dict plain(const costing::Heuristics& h) {
  nb::dict out, gotr;
  for (const auto& [level, rate] : h.gotr) gotr[nb::int_(level)] = rate;
  out["gotr"] = gotr;
#define CHUNKSIM_FIELD(name) out[#name] = plain(h.name)
  CHUNKSIM_FIELD(quests); CHUNKSIM_FIELD(monsters); CHUNKSIM_FIELD(superiors); CHUNKSIM_FIELD(training);
  CHUNKSIM_FIELD(slayer); CHUNKSIM_FIELD(wait_hours); CHUNKSIM_FIELD(rarities); CHUNKSIM_FIELD(master_points);
  CHUNKSIM_FIELD(master_skip_costs); CHUNKSIM_FIELD(monster_stats); CHUNKSIM_FIELD(spells);
  CHUNKSIM_FIELD(spell_costs); CHUNKSIM_FIELD(combat); CHUNKSIM_FIELD(computed);
  CHUNKSIM_FIELD(material_seconds_per_xp); CHUNKSIM_FIELD(bones); CHUNKSIM_FIELD(altars); CHUNKSIM_FIELD(crops);
  CHUNKSIM_FIELD(farming_schedule); CHUNKSIM_FIELD(shop_prices); CHUNKSIM_FIELD(action_seconds);
  CHUNKSIM_FIELD(run_seconds); CHUNKSIM_FIELD(harvest_yield); CHUNKSIM_FIELD(material_xp_per_xp);
  CHUNKSIM_FIELD(burning); CHUNKSIM_FIELD(pickpockets); CHUNKSIM_FIELD(conversion_fees);
  CHUNKSIM_FIELD(currency_per_hour); CHUNKSIM_FIELD(combat_damage); CHUNKSIM_FIELD(unroutable);
  CHUNKSIM_FIELD(refused);
#undef CHUNKSIM_FIELD
  return out;
}

inline nb::dict plain(const costing::EstimateResult& r) {
  nb::dict out, buckets, sources;
  out["tasks"] = plain(r.tasks);
  out["items"] = plain(r.items);
  out["skills"] = plain(r.skills);
  out["slayer"] = r.slayer ? plain(*r.slayer) : nb::none();
  out["slayer_masters"] = plain(r.slayer_masters);
  out["superior_spawns"] = plain(r.superior_spawns);
  out["superior_rolls"] = plain(r.superior_rolls);
  out["unpriced"] = plain(r.unpriced);
  out["unpriced_skills"] = plain(r.unpriced_skills);
  out["unallocated_quest_xp"] = plain(r.unallocated_quest_xp);
  for (const auto& [bucket, hours] : r.buckets()) {
    buckets[bucket.c_str()] = hours;
    nb::list order;
    for (const costing::SourceTotal& source : r.sources_in(bucket)) order.append(nb::make_tuple(source.source, source.hours));
    sources[bucket.c_str()] = nb::tuple(order);
  }
  out["buckets"] = buckets;
  out["sources"] = sources;
  out["total_hours"] = r.total_hours();
  return out;
}

// One state's fights, held for the next: the type itself stays the bridge's own.
struct HeldFights {
  std::shared_ptr<const costing::dps_bridge::Fights> fights;
};

inline void bind_costing(nb::module_& m) {
  nb::class_<costing::gathering::Tables>(m, "GatheringTables").def("__init__", [](costing::gathering::Tables* self, nb::handle raw) {
    Arena arena;
    new (self) costing::gathering::Tables(costing::gathering::load_tables(dict_arg(raw, arena)));
  });
  m.def("gathering", [](const costing::gathering::Tables& tables, const ChunkInfo& info, const Derived& derived) {
    const auto [priced, coverage] =
        costing::gathering::priced_methods(info, derived.challenges.valid, tables, derived.challenges.available_items);
    nb::dict skills;
    for (const auto& [skill, counts] : coverage.skills) skills[name_of(skill)] = nb::make_tuple(counts.first, counts.second);
    return nb::make_tuple(plain(priced), skills, plain(coverage.no_curve), plain(coverage.no_experience),
                          plain(coverage.refused), plain(costing::gathering::banded_methods(priced)));
  });
  nb::class_<costing::Heuristics>(m, "Heuristics")
      .def("as_python", [](const costing::Heuristics& h) { return plain(h); })
      .def("shop_seconds", [](const costing::Heuristics& h, const std::string& shop, const std::string& item) {
        return plain(h.shop_seconds(intern(shop), intern(item)));
      })
      .def("conversion_seconds", [](const costing::Heuristics& h, const std::string& item) {
        return h.conversion_seconds(intern(item));
      })
      .def("kills_per_hour", [](const costing::Heuristics& h, const std::string& monster) {
        return plain(h.kills_per_hour(intern(monster)));
      });
  m.def("load_heuristics", [](nb::handle scraped, nb::handle overrides, const ChunkInfo& info) {
    Arena arena;
    std::unordered_set<Sym> bosses, slayer;
    for (const auto& [name, _] : mapping(info.code_items(), "bossMonsters")) bosses.insert(name);
    for (const auto& [name, _] : info.slayer_monsters()) slayer.insert(name);
    return costing::load(*costing::merge(dict_arg(scraped, arena), dict_arg(overrides, arena), arena), std::move(bosses),
                         std::move(slayer));
  });
  nb::class_<costing::ReferenceBlobs>(m, "ReferenceBlobs")
      .def_prop_ro("scraped", [](const costing::ReferenceBlobs& self) { return from_value(Value::of(self.scraped)); })
      .def_ro("scraped_found", &costing::ReferenceBlobs::scraped_found)
      .def("__init__", [](costing::ReferenceBlobs* self, nb::dict parts) {
        auto arena = std::make_shared<Arena>();
        const auto part = [&](const char* name) { return &dict_arg(parts[name], *arena); };
        new (self) costing::ReferenceBlobs();
        self->scraped = part("scraped");
        self->overrides = part("overrides");
        self->courier = part("courier");
        self->bounty = part("bounty");
        self->recipes = costing::recipes_from(*part("recipes"));
        self->gathering = costing::gathering::load_tables(*part("gathering"));
        for (const auto& [alias, target] : *part("aliases")) self->aliases[alias] = target.s;
        for (const auto& [skill, xp] : *part("linked")) self->linked_experience[skill] = xp.i;
        for (const auto& [skill, xp] : *part("set")) self->set_experience[skill] = xp.i;
        self->arena = std::move(arena);
      });
  m.def("gathered", [](const costing::ReferenceBlobs& blobs, const MapState& state, const Derived& derived) {
    const auto got = costing::gathered(state, derived, costing::load_heuristics(*state.info, blobs), blobs);
    return nb::make_tuple(plain(got.banded), plain(got.heuristics.action_seconds), plain(got.heuristics.training),
                          plain(got.coverage.refused));
  });
  nb::class_<costing::Reference>(m, "Reference")
      .def("__init__", [](costing::Reference* self, std::shared_ptr<ChunkInfo> info, std::shared_ptr<costing::ReferenceBlobs> blobs,
                          bool with_fights) {
        new (self) costing::Reference(std::move(info), std::move(blobs), with_fights && costing::dps_bridge::kAvailable);
      }, nb::arg("info"), nb::arg("blobs"), nb::arg("with_fights") = true);
  m.attr("DPS_AVAILABLE") = costing::dps_bridge::kAvailable;
  nb::class_<HeldFights>(m, "Fights");
  m.def("recipe_priced", [](const costing::Reference& reference, const MapState& state, const Derived& derived) {
    return costing::recipe_priced(reference, state, derived).first;
  });
  m.def("priced_heuristics", [](const costing::Reference& reference, const MapState& state, const Derived& derived,
                                const HeldFights* previous) {
    costing::PricedState priced = costing::priced_heuristics(
        reference, state, derived, previous != nullptr ? previous->fights : nullptr);
    nb::object seen = nb::none();
    if (const auto& c = priced.coverage)
      seen = nb::make_tuple(c->monsters, c->offered, c->slayer_tasks, plain(c->styles), c->pinned);
    return nb::make_tuple(std::move(priced.heuristics), seen, HeldFights{std::move(priced.fights)});
  }, nb::arg("reference"), nb::arg("state"), nb::arg("derived"), nb::arg("previous").none() = nb::none());
  m.def("estimate", [](const costing::Reference& reference, const MapState& state, const Derived& derived,
                       const costing::Heuristics& heuristics) {
    return plain(costing::estimate(reference, state, derived, heuristics, costing::effective_levels(state, *reference.blobs)));
  });
  m.def("estimate_dict", [](const costing::Reference& reference, const MapState& state, const Derived& derived,
                            const costing::Heuristics& heuristics) {
    Arena arena;
    return from_value(costing::as_dict(
        costing::estimate(reference, state, derived, heuristics, costing::effective_levels(state, *reference.blobs)), arena));
  });
  m.def("training_dict", [](const costing::Reference& reference, const MapState& state, const Derived& derived,
                            const costing::Heuristics& heuristics, bool only_reachable) {
    namespace coverage = costing::coverage;
    Arena arena;
    const costing::SkillLevels at = costing::effective_levels(state, *reference.blobs);
    const coverage::Reachability reach(derived, state);
    nb::dict best, methods, statuses;
    for (const Sym skill : coverage::skills()) {
      const auto option = coverage::best_method(derived, *reference.info, heuristics, at, skill);
      best[name_of(skill)] = option ? from_value(costing::as_dict(*option, arena)) : nb::none();
      nb::list options, rows;
      for (const auto& o : costing::training_options(derived, *reference.info, heuristics, skill))
        options.append(from_value(costing::as_dict(o, arena)));
      for (const auto& row : coverage::statuses_for(
               *reference.info, heuristics, skill, sub(derived.challenges.valid, skill), only_reachable,
               only_reachable ? coverage::Status::Unreachable : coverage::Status::Uncompletable, reach))
        rows.append(from_value(costing::as_dict(row, arena)));
      methods[name_of(skill)] = options;
      statuses[name_of(skill)] = rows;
    }
    return nb::make_tuple(best, methods, statuses);
  });
  m.def("activity_name", &costing::activity_name);
  m.def("streak_factor", [] { return costing::streak_factor(); });
}

}  // namespace chunksim::binding
