// `chunksim._engine`: the C++ engine as the GUI imports it. The tests read most of
// the engine through `tests/engine/`, and this where the binding is the subject.
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <nanobind/nanobind.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/string_view.h>
#include <nanobind/stl/vector.h>

#include <chrono>
#include <filesystem>

#include "binding/convert.hpp"
#include "model/json.hpp"
#include "model/sha256.hpp"
#include "model/summary.hpp"
#include "binding/costing.hpp"
#include "binding/runs.hpp"
#include "binding/remote.hpp"
#include "binding/derive.hpp"
#include "binding/panels.hpp"
#include "binding/store.hpp"
#include "binding/walk.hpp"
#include "model/pycompat.hpp"

namespace nb = nanobind;
using namespace nb::literals;
using namespace chunksim;
using namespace chunksim::binding;

namespace {

double seconds_since(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::shared_ptr<ChunkInfo> make_info(nb::handle data) {
  auto arena = std::make_shared<Arena>();
  const Dict* root = &dict_arg(data, *arena);
  return std::make_shared<ChunkInfo>(arena, root);
}

nb::tuple gather(const ChunkInfo& info, nb::handle chunk_ids, nb::handle reachable, nb::handle rules,
                 nb::handle backlogged, nb::handle manual_monsters, nb::handle manual_equipment,
                 nb::handle max_skill, nb::handle valid_tasks, nb::handle passive_skill,
                 bool slayer_trainable) {
  Arena arena;
  TaskTable valid;
  for (const auto& [skill, names] : dict_arg(valid_tasks, arena))
    if (names.as_dict() != nullptr) valid[skill] = *names.dict;
  const Nested open = to_nested(dict_arg(reachable, arena));
  const GatherInputs in{dict_arg(chunk_ids, arena),       open,
                        dict_arg(rules, arena),           dict_arg(backlogged, arena),
                        dict_arg(manual_monsters, arena), dict_arg(manual_equipment, arena),
                        dict_arg(max_skill, arena),       dict_arg(passive_skill, arena),
                        valid,                            slayer_trainable};
  SourceIndex index;
  double seconds = 0;
  {
    nb::gil_scoped_release release;
    const auto start = std::chrono::steady_clock::now();
    index = gather_chunks_info(info, in);
    seconds = seconds_since(start);
  }
  nb::dict quantities;
  for (const auto& [monster, items] : index.drop_quantities) quantities[text_of(monster)] = from_table(items);
  return nb::make_tuple(from_table(index.items), from_table(index.objects), from_table(index.monsters),
                        from_table(index.npcs), from_table(index.shops), from_table(index.drop_rates),
                        quantities, seconds);
}

nb::tuple calc(const ChunkInfo& info, nb::handle chunk_ids, nb::handle reachable, nb::handle index,
               nb::handle rules, nb::handle max_skill, nb::handle backlogged, nb::handle passive_skill,
               nb::handle backlog, nb::handle manual_tasks, nb::handle completed, nb::handle forced,
               const std::vector<std::string>& locked, bool construction_locked,
               std::optional<double> slayer_locked_level, int max_iterations) {
  Arena arena;
  SourceIndex sources;
  sources.items = to_table(index.attr("items"));
  sources.objects = to_table(index.attr("objects"));
  sources.monsters = to_table(index.attr("monsters"));
  sources.npcs = to_table(index.attr("npcs"));
  sources.shops = to_table(index.attr("shops"));
  std::vector<Sym> locked_equipment;
  for (const std::string& item : locked) locked_equipment.push_back(intern(item));
  const Nested open = to_nested(dict_arg(reachable, arena));
  const ChallengeInputs in{dict_arg(chunk_ids, arena),    open, sources,
                           dict_arg(rules, arena),        dict_arg(max_skill, arena),
                           dict_arg(backlogged, arena),   dict_arg(passive_skill, arena),
                           dict_arg(backlog, arena),      dict_arg(manual_tasks, arena),
                           dict_arg(completed, arena),    dict_arg(forced, arena),
                           locked_equipment,              construction_locked,
                           slayer_locked_level,           max_iterations};
  ChallengeResult result;
  double seconds = 0;
  {
    nb::gil_scoped_release release;
    const auto start = std::chrono::steady_clock::now();
    result = calc_challenges(info, in);
    seconds = seconds_since(start);
  }
  nb::dict valid;
  for (const auto& [skill, names] : result.valid) valid[text_of(skill)] = from_value(Value::of(&names));
  return nb::make_tuple(valid, from_table(result.available_items), from_table(result.available_objects), seconds);
}

}  // namespace

namespace {

// Where this extension was loaded from, which is the package directory. The
// process is Python, so nothing about the running program says it.
std::filesystem::path package_directory() {
#ifdef _WIN32
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&package_directory), &self);
  std::wstring name(32768, L'\0');
  name.resize(GetModuleFileNameW(self, name.data(), static_cast<DWORD>(name.size())));
  return std::filesystem::path(name).parent_path();
#else
  Dl_info found{};
  if (dladdr(reinterpret_cast<const void*>(&package_directory), &found) == 0 || found.dli_fname == nullptr) return {};
  return std::filesystem::path(found.dli_fname).parent_path();
#endif
}

}  // namespace

NB_MODULE(_engine, m) {
  if (const auto shipped = package_directory() / "heuristics"; std::filesystem::is_regular_file(shipped / "wiki_rates.json"))
    cache::set_packaged_heuristics(shipped);
  nb::exception<json::Error>(m, "JsonError", PyExc_ValueError);
  m.def("format_age", [](const std::optional<std::string>& stamp) { return format_age(stamp.value_or("")); }, "stamp"_a.none());
  m.def("json_loads", [](const std::string& text) {
    Arena arena;
    return binding::from_value(json::parse(text, arena));
  });
  m.def("json_dumps", [](nb::handle data, int indent, bool sort_keys) {
    Arena arena;
    return json::dump(binding::to_value(data, arena), {indent, sort_keys});
  }, "data"_a.none(), "indent"_a, "sort_keys"_a);
  m.doc() = "chunksim's C++ engine";
  nb::exception<NotPorted>(m, "NotPorted", PyExc_NotImplementedError);

  nb::class_<ChunkInfo>(m, "ChunkInfo")
      .def("with_challenges", [](const ChunkInfo& self, nb::handle extra) {
        auto arena = std::make_shared<Arena>();
        const Dict& entries = dict_arg(extra, *arena);
        return self.with_challenges(arena, entries);
      });
  m.def("chunk_info", &make_info, "data"_a);
  m.def("gather_chunks_info", &gather, "info"_a, "chunk_ids"_a, "reachable_sections"_a, "rules"_a,
        "backlogged_sources"_a, "manual_monsters"_a, "manual_equipment"_a, "max_skill"_a,
        "valid_tasks"_a, "passive_skill"_a, "slayer_trainable"_a);
  m.def("calc_challenges", &calc, "info"_a, "chunk_ids"_a, "reachable_sections"_a, "index"_a, "rules"_a,
        "max_skill"_a, "backlogged_sources"_a, "passive_skill"_a, "backlog"_a, "manual_tasks"_a,
        "completed_challenges"_a, "forced_valid"_a, "locked_equipment"_a, "construction_locked"_a,
        "slayer_locked_level"_a.none(), "max_iterations"_a);

  bind_derive(m);
  binding::bind_costing(m);
  bind_runs(m);
  binding::bind_remote(m);
  binding::bind_panels(m);
  binding::bind_store(m);
  nb::exception<cache::Miss>(m, "CacheMissError");
  nb::exception<runs::CarryDiverged>(m, "CarryDivergedError");

  nb::class_<World>(m, "World");
  nb::class_<WalkInputs>(m, "WalkInputs");
  nb::class_<Memo>(m, "Memo");
  nb::class_<ItemWalk>(m, "ItemWalk")
      .def("__init__", [](ItemWalk* self, std::shared_ptr<WalkInputs> inputs, std::shared_ptr<Memo> memo) {
        new (self) ItemWalk(std::move(inputs), std::move(memo));
      })
      .def("price", [](ItemWalk& self, nb::handle item, double quantity, bool amortise, bool trace) {
        return from_priced(self.hours(sym_of(item), quantity, amortise, trace));
      })
      // Every call at once, answers dropped: the walk's own time and nothing else.
      .def("replay", [](ItemWalk& self, nb::list calls) {
        struct Call { Sym item; double quantity; bool amortise, trace; };
        std::vector<Call> made;
        for (nb::handle call : calls)
          made.push_back({sym_of(nb::object(call[0])), nb::cast<double>(call[1]), nb::cast<bool>(call[2]),
                          nb::cast<bool>(call[3])});
        nb::gil_scoped_release release;
        const auto start = std::chrono::steady_clock::now();
        for (const Call& call : made) self.hours(call.item, call.quantity, call.amortise, call.trace);
        return seconds_since(start);
      });
  m.def("world", &make_world, "info"_a, "item_sources"_a, "shop_locations"_a);
  m.def("walk_inputs", &make_walk_inputs, "world"_a, "tables"_a);
  m.def("memo", &make_memo);
  m.def("parse_quantity", &parse_quantity);

  nb::module_ py_ = m.def_submodule("pycompat", "Python's own numeric answers, for the fuzz tests");
  py_.def("parse_float", &py::parse_float);
  py_.def("parse_int", &py::parse_int);
  py_.def("repr", [](double v) { return py::repr(v); });
  py_.def("repr_text", [](const std::string& t) { return py::repr(std::string_view(t)); });
  py_.def("sha256", [](nb::bytes b) { return sha256({b.c_str(), b.size()}); });
  py_.def("stamp_of", &stamp_of);
  py_.def("parse_stamp", [](const std::string& t) { return parse_stamp(t); });
  py_.def("repr_grouped", &py::repr_grouped);
  py_.def("int_grouped", &py::int_grouped);
  py_.def("fixed", &py::fixed, "value"_a, "digits"_a, "grouped"_a = false);
  py_.def("round", [](double v, int d) { return py::round(v, d); });
  py_.def("sum", [](const std::vector<double>& v) { return py::sum(v); });
  py_.def("lower", &py::lower);
  nb::class_<py::Random>(py_, "Random")
      .def(nb::init<std::uint64_t>())
      .def("getrandbits", &py::Random::getrandbits)
      .def("randbelow", &py::Random::randbelow)
      .def("random", &py::Random::random)
      .def("state", &py::Random::state);
}
