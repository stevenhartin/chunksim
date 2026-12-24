// The item walk's tables, read off a plain dict of them.
#pragma once
#include "binding/convert.hpp"
#include "costing/item_walk.hpp"

namespace chunksim::binding {
using namespace chunksim::costing;

template <class V, class Read>
OMap<V> to_map(nb::handle mapping, Read read) {
  OMap<V> out;
  for (nb::handle pair : mapping.attr("items")()) out[sym_of(nb::object(pair[0]))] = read(nb::object(pair[1]));
  return out;
}
inline OMap<double> to_numbers(nb::handle mapping) {
  return to_map<double>(mapping, [](nb::handle v) { return nb::cast<double>(v); });
}
inline OMap<bool> to_set(nb::handle names) {
  OMap<bool> out;
  for (nb::handle name : names) out[sym_of(name)] = true;
  return out;
}
inline Sym optional_sym(nb::handle text) { return text.is_none() ? kNoSym : sym_of(text); }
inline std::optional<double> optional_number(nb::handle v) {
  return v.is_none() ? std::nullopt : std::optional(nb::cast<double>(v));
}

inline std::shared_ptr<World> make_world(std::shared_ptr<ChunkInfo> info, nb::handle item_sources,
                                         nb::handle shop_locations) {
  auto out = std::make_shared<World>();
  out->info = std::move(info);
  const Sym shop = intern("shop"), spawn = intern("spawn");
  out->item_sources = to_map<std::vector<Route>>(item_sources, [&](nb::handle sources) {
    std::vector<Route> routes;
    for (nb::handle source : sources) {
      const std::string& route = str(sym_of(source.attr("route")));
      Route made{Route::Kind::Drop, kNoSym, sym_of(source.attr("name"))};
      if (route == str(shop)) made.kind = Route::Kind::Shop;
      else if (route == str(spawn)) made.kind = Route::Kind::Spawn;
      else if (route.starts_with("task:")) {
        made.kind = Route::Kind::Task;
        made.category = intern(route.substr(5));
      }
      routes.push_back(made);
    }
    return routes;
  });
  out->shop_locations = to_map<std::vector<Sym>>(shop_locations, [](nb::handle places) {
    std::vector<Sym> out_places;
    for (nb::handle place : places) out_places.push_back(sym_of(place));
    return out_places;
  });
  return out;
}

inline std::shared_ptr<WalkInputs> make_walk_inputs(std::shared_ptr<World> world, nb::dict in) {
  auto out = std::make_shared<WalkInputs>();
  WalkInputs& w = *out;
  w.world = std::move(world);
  const auto price = [](nb::handle v) {
    return ShopPrice{nb::cast<double>(v.attr("price")), sym_of(v.attr("currency")),
                     optional_number(v.attr("stock")), optional_number(v.attr("restock_seconds"))};
  };
  w.currency_per_hour = to_numbers(in["currency_per_hour"]);
  w.action_seconds = to_numbers(in["action_seconds"]);
  w.harvest_yield = to_numbers(in["harvest_yield"]);
  w.rarities = to_numbers(in["rarities"]);
  w.shop_prices = to_map<OMap<ShopPrice>>(in["shop_prices"],
                                          [&](nb::handle v) { return to_map<ShopPrice>(v, price); });
  w.conversion_fees = to_map<ShopPrice>(in["conversion_fees"], price);
  w.monsters = to_map<KillRate>(in["monsters"], [](nb::handle v) {
    return KillRate{nb::cast<double>(v.attr("value")),
                    str(sym_of(v.attr("source"))).starts_with("default")};
  });
  w.run_seconds = to_numbers(in["run_seconds"]);
  w.superiors = to_map<Superior>(in["superiors"], [](nb::handle v) {
    return Superior{sym_of(v.attr("name")), sym_of(v.attr("base")), nb::cast<double>(v.attr("spawn_rate"))};
  });
  w.boss_monsters = to_set(in["boss_monsters"]);
  w.slayer_monsters = to_set(in["slayer_monsters"]);
  w.available = to_set(in["available"]);
  w.reachable_lower = to_set(in["reachable_lower"]);
  w.unlocked_chunks = to_set(in["unlocked_chunks"]);
  w.reachable_sections = to_map<OMap<bool>>(in["reachable_sections"], [](nb::handle v) {
    return to_map<bool>(v, [](nb::handle flag) { return nb::cast<bool>(nb::bool_(flag)); });
  });
  w.task_gates = to_map<std::vector<Assignment>>(in["task_gates"], [](nb::handle rows) {
    std::vector<Assignment> masters;
    for (nb::handle row : rows)
      masters.push_back({nb::cast<double>(row[0]), nb::cast<double>(row[1]), sym_of(nb::object(row[2])),
                         sym_of(nb::object(row[3]))});
    return masters;
  });
  w.superior_table = to_numbers(in["superior_table"]);
  w.superior_rolls = to_numbers(in["superior_rolls"]);
  w.herb_seconds = to_numbers(in["herb_seconds"]);
  w.yield_seconds = to_numbers(in["yield_seconds"]);
  w.raids = to_map<RaidItem>(in["raids"], [](nb::handle row) {
    return RaidItem{nb::cast<double>(row[0]), optional_sym(nb::object(row[1])), optional_sym(nb::object(row[2]))};
  });
  w.recipes = std::make_shared<OMap<std::vector<RecipeRow>>>(to_map<std::vector<RecipeRow>>(in["recipes"], [](nb::handle rows) {
    std::vector<RecipeRow> recipes;
    for (nb::handle row : rows) {
      RecipeRow& made = recipes.emplace_back();
      made.page = sym_of(row.attr("page"));
      made.output = sym_of(row.attr("output"));
      made.skill = sym_of(row.attr("skill"));
      made.output_quantity = nb::cast<double>(row.attr("output_quantity"));
      made.experience = nb::cast<double>(row.attr("experience"));
      made.ticks = optional_number(row.attr("ticks"));
      for (nb::handle material : row.attr("materials"))
        made.materials.push_back({sym_of(material.attr("name")), nb::cast<double>(material.attr("quantity"))});
    }
    return recipes;
  }));
  w.made_experience = to_map<std::pair<Sym, double>>(in["made_experience"], [](nb::handle row) {
    return std::pair{sym_of(nb::object(row[0])), nb::cast<double>(row[1])};
  });
  w.by_lower = std::make_shared<OMap<Sym>>(to_map<Sym>(in["by_lower"], [](nb::handle v) { return sym_of(v); }));
  return out;
}

// `(hours, detail, source, knobs, experience, children, label)`: `_Priced`'s
// own fields, in its own order.
inline nb::object from_priced(const Priced* priced, Sym label = kNoSym) {
  if (priced == nullptr) return nb::none();
  nb::list knobs, experience, children;
  for (const Sym knob : priced->knobs()) knobs.append(text_of(knob));
  for (const auto& [skill, paid] : priced->experience()) experience.append(nb::make_tuple(text_of(skill), paid));
  if (priced->traced)
    for (const auto& [input, name] : priced->inputs) children.append(from_priced(input, name));
  return nb::make_tuple(priced->hours, priced->text(), text_of(priced->source), nb::tuple(knobs),
                        nb::tuple(experience), nb::tuple(children),
                        label == kNoSym ? nb::object(nb::str("")) : text_of(label));
}

}  // namespace chunksim::binding
