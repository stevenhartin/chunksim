// `costing/` as Python sees it: plain data out, for the shadow comparison.
#pragma once
#include "binding/convert.hpp"
#include "costing/gathering.hpp"
#include "costing/heuristics.hpp"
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
  m.def("activity_name", &costing::activity_name);
  m.def("streak_factor", &costing::streak_factor);
}

}  // namespace chunksim::binding
