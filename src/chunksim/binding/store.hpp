// `chunksim._engine.store`: the cache's files, read and written by the one
// implementation both programs use. `gui/cache.py` is the Python face of it.
#pragma once
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include "binding/convert.hpp"
#include "store/cache.hpp"

namespace chunksim::binding {

namespace fs = std::filesystem;

inline nb::object document_of(const cache::Document& held) { return from_value(Value::of(held.data)); }

inline OMap<std::int64_t> whole_numbers(nb::handle given, Arena& arena) {
  OMap<std::int64_t> out;
  for (const auto& [name, value] : dict_arg(given, arena))
    if (value.is_num()) out[name] = static_cast<std::int64_t>(value.num());
  return out;
}

inline void bind_store(nb::module_& m) {
  using namespace nb::literals;
  auto s = m.def_submodule("store");
  const auto root = "root"_a.none() = nb::none();
  using Root = cache::Root;
  using Text = std::string;

  s.def("set_packaged_heuristics", &cache::set_packaged_heuristics, "directory"_a);
  s.def("data_root", &cache::data_root);
  s.def("cache_root", &cache::cache_root, root);
  s.def("kind_root", [](const Text& kind, const Root& at) { return cache::kind_root(kind, at); }, "kind"_a, root);
  s.def("migrate_layout", &cache::migrate_layout, root);
  s.def("gui_root", &cache::gui_root, root);

  s.def("cache_path", [](const Text& id, const Root& at) { return cache::cache_path(id, at); }, "map_id"_a, root);
  s.def("split_map_id", [](const Text& id) {
    auto [name, run] = cache::split_map_id(id);
    return std::pair(std::move(name), run.empty() ? std::nullopt : std::optional(std::move(run)));
  }, "map_id"_a);
  s.def("resolve_map_path", [](const Text& id, const Root& at) { return cache::resolve_map_path(id, at); }, "map_id"_a, root);
  s.def("read_cache", [](const Text& id, const Root& at) { return document_of(cache::read_cache(id, at)); }, "map_id"_a, root);
  s.def("write_cache", [](const Text& id, nb::handle data, const Root& at) {
    Arena arena;
    return cache::write_cache(id, dict_arg(data, arena), at);
  }, "map_id"_a, "data"_a, root);
  s.def("map_size", [](const Text& id, const Root& at) { return cache::map_size(id, at); }, "map_id"_a, root);
  s.def("list_maps", [](const Root& at, bool expand_runs) {
    Arena arena;
    nb::list out;
    for (const cache::MapEntry& entry : cache::list_maps(at, expand_runs)) out.append(from_value(entry.as_dict(arena)));
    return out;
  }, root, "expand_runs"_a = false);
  s.def("remove_map", [](const Text& id, const Root& at, bool fetched) { return cache::remove_map(id, at, fetched); },
        "map_id"_a, root, "include_fetched"_a = false);
  s.def("remove_computed", &cache::remove_computed, root);

  s.def("blob_path", [](const Text& name, const Root& at) { return cache::blob_path(name, at); }, "name"_a, root);
  s.def("blob_source", [](const Text& name, const Root& at) { return cache::blob_source(name, at); }, "name"_a, root);
  s.def("read_blob", [](const Text& name, const Root& at, const Text& hint) { return document_of(cache::read_blob(name, at, hint)); },
        "name"_a, root, "hint"_a = "");
  s.def("write_blob", [](const Text& name, nb::handle data, const Text& source, const Root& at) {
    Arena arena;
    return cache::write_blob(name, dict_arg(data, arena), source, at);
  }, "name"_a, "data"_a, "source"_a, root);
  s.def("chunkinfo_source", &cache::chunkinfo_source, "override"_a.none() = nb::none(), root);
  s.def("read_chunkinfo", [](const std::optional<fs::path>& override, const Root& at) {
    return document_of(cache::read_chunkinfo(override, at));
  }, "override"_a.none() = nb::none(), root);
  s.def("file_digest", &cache::file_digest, "path"_a);

  s.def("overrides_path", &cache::overrides_path, root);
  s.def("overrides_source", &cache::overrides_source, root);
  s.def("read_overrides", [](const Root& at) { return document_of(cache::read_overrides(at)); }, root);
  s.def("write_overrides", [](nb::handle data, const Root& at) {
    Arena arena;
    return cache::write_overrides(dict_arg(data, arena), at);
  }, "overrides"_a, root);
  s.def("map_overrides_path", [](const Text& id, const Root& at) { return cache::map_overrides_path(id, at); }, "map_id"_a, root);
  s.def("read_map_overrides", [](const Text& id, const Root& at) { return document_of(cache::read_map_overrides(id, at)); },
        "map_id"_a, root);
  s.def("write_map_overrides", [](const Text& id, nb::handle data, const Root& at) {
    Arena arena;
    return cache::write_map_overrides(id, dict_arg(data, arena), at);
  }, "map_id"_a, "overrides"_a, root);

  s.def("player_path", [](const Text& id, const Root& at) { return cache::player_path(id, at); }, "map_id"_a, root);
  s.def("read_player", [](const Text& id, const Root& at) {
    nb::dict out;
    const auto player = cache::read_player(id, at);
    if (!player) return out;
    const auto plain = [](const OMap<std::int64_t>& by_skill) {
      nb::dict table;
      for (const auto& [skill, xp] : by_skill) table[text_of(skill)] = xp;
      return table;
    };
    out["rsn"] = player->rsn;
    out["linked_xp"] = plain(player->linked);
    out["xp"] = plain(player->set);
    out["fetched_at"] = player->fetched_at;
    return out;
  }, "map_id"_a, root);
  s.def("write_player", [](const Text& id, const Text& rsn, nb::handle linked, nb::handle set, const Text& fetched_at, const Root& at) {
    Arena arena;
    return cache::write_player(id, {rsn, fetched_at, whole_numbers(linked, arena), whole_numbers(set, arena)}, at);
  }, "map_id"_a, "rsn"_a = "", "linked_experience"_a.none() = nb::none(), "experience"_a.none() = nb::none(),
        "fetched_at"_a = "", root);

  s.def("read_base_payload", [](const Text& id, const Root& at) {
    const auto held = cache::read_base_payload(id, at);
    return held ? document_of(*held) : nb::object(nb::none());
  }, "map_id"_a, root);
  s.def("read_batch", [](const Text& name, const Root& at, const Text& kind) { return document_of(cache::read_batch(name, at, kind)); },
        "name"_a, root, "kind"_a = cache::kSimulated);
  s.def("read_rolls", [](const Text& id, const Root& at) { return nb::object(document_of(cache::read_rolls(id, at))["rolls"]); }, "map_id"_a, root);
  s.def("read_timeline", [](const Text& id, const Root& at) { return document_of(cache::read_timeline(id, at)); }, "map_id"_a, root);
  s.def("write_timeline", [](const Text& id, nb::handle data, const Root& at) {
    Arena arena;
    return cache::write_timeline(id, dict_arg(data, arena), at);
  }, "map_id"_a, "payload"_a, root);

  // Writing a run by hand, as a test does; a batch writes its own.
  s.def("claim_batch", [](const Text& name, const Root& at, const Text& kind) { return cache::claim_batch(name, at, kind); },
        "name"_a, root, "kind"_a = cache::kSimulated);
  s.def("run_dir", &cache::run_dir, "batch"_a, "index"_a);
  s.def("write_sim_run", [](const fs::path& directory, const Text& map_id, nb::handle data, nb::handle simulation, nb::handle ledger) {
    Arena arena;
    return cache::write_sim_run(directory, {map_id, dict_arg(data, arena), dict_arg(simulation, arena), *to_value(ledger, arena).list, {}});
  }, "directory"_a, "map_id"_a, "data"_a, "simulation"_a, "ledger"_a);
  s.def("write_sim_batch", [](const fs::path& directory, nb::handle meta) {
    Arena arena;
    return cache::write_sim_batch(directory, dict_arg(meta, arena));
  }, "directory"_a, "meta"_a);

  const auto entries = [](const std::vector<cache::DerivedEntry>& found) {
    nb::list out;
    for (const cache::DerivedEntry& entry : found) out.append(nb::make_tuple(entry.key, entry.size, entry.accessed_at));
    return out;
  };
  s.def("list_derived", [entries](const Root& at) { return entries(cache::list_derived(at)); }, root);
  s.def("prune_derived", [entries](const Root& at, std::optional<double> days) { return entries(cache::prune_derived(at, days)); },
        root, "max_age_days"_a.none() = nb::none());
  s.def("read_json_object", [](const fs::path& path) { return document_of(cache::read_json_object(path)); }, "path"_a);
  s.def("write_json", [](const fs::path& path, nb::handle data) {
    Arena arena;
    return cache::write_json(path, dict_arg(data, arena));
  }, "path"_a, "payload"_a);
}

}  // namespace chunksim::binding
