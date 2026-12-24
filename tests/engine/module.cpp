// The test-only extension: every engine module as `engine.<package>.<module>`.
#include "reflect.hpp"
#include "cli2/common.hpp"

#include <nanobind/stl/string.h>

#include "costing/dps_bridge.hpp"
#include "remote/api.hpp"
#include "remote/pages.hpp"
#include "runs/simulate.hpp"
#include "store/cache.hpp"

namespace reflected {

namespace {

// Python's half of the crossing.
constexpr const char* kHelpers = R"py(
import dataclasses

class Seq(tuple):
    """What a C++ vector arrives as: a tuple that a list may equal."""
    __slots__ = ()
    def __eq__(self, other):
        if isinstance(other, (set, frozenset)):
            return len(self) == len(other) and set(self) == other
        return tuple.__eq__(self, tuple(other)) if isinstance(other, (list, tuple)) else NotImplemented
    def __ne__(self, other):
        found = self.__eq__(other)
        return found if found is NotImplemented else not found
    __hash__ = tuple.__hash__

REQUIRED = object()

class prop:
    def __init__(self, call):
        self.call = call
    def __get__(self, owner, cls=None):
        return self if owner is None else self.call(owner)

def _default(value):
    if value is REQUIRED:
        return dataclasses.field()
    if isinstance(value, (dict, list, set)):
        return dataclasses.field(default_factory=lambda: type(value)(value))
    return dataclasses.field(default=value)

# `{class: {a test's name: the engine's, or (name, read, write)}}`, from `views.py`.
ALIASES = {}

def _aliased(cls, aliases):
    plain = cls.__init__
    def begin(self, *args, **kwargs):
        for spelt, entry in aliases.items():
            if spelt in kwargs:
                name, _, write = entry if isinstance(entry, tuple) else (entry, None, None)
                value = kwargs.pop(spelt)
                if name is None:
                    continue
                kwargs[name] = write(value) if write else value
        plain(self, *args, **kwargs)
        for spelt, read in readings.items():
            object.__setattr__(self, spelt, read(getattr(self, spelt)))
    own = {f.name for f in dataclasses.fields(cls)}
    # A field read otherwise under its own name is read once, as it arrives.
    readings = {spelt: entry[1] for spelt, entry in aliases.items() if spelt in own and isinstance(entry, tuple)}
    cls.__init__ = begin
    for spelt, entry in aliases.items():
        name, read, _ = entry if isinstance(entry, tuple) else (entry, None, None)
        if name is None or spelt in own:
            continue
        setattr(cls, spelt, property(lambda self, n=name, r=read: r(getattr(self, n)) if r else getattr(self, n)))

def record(name, names, defaults):
    from typing import Any
    rows = [(n, Any, _default(defaults[i]) if defaults else dataclasses.field()) for i, n in enumerate(names)]
    seen = False
    fixed = []
    for n, t, f in rows:
        missing = f.default is dataclasses.MISSING and f.default_factory is dataclasses.MISSING
        fixed.append((n, t, dataclasses.field(kw_only=True)) if missing and seen else (n, t, f))
        seen = seen or not missing
    # Where values are held, never part of what they are.
    fixed = [(n, t, dataclasses.field(default=None, compare=False)) if n == "arena" else (n, t, f) for n, t, f in fixed]
    cls = dataclasses.make_dataclass(name, fixed, frozen=True)
    cls.__getitem__ = lambda self, at: tuple(getattr(self, n) for n in names)[at]
    cls.__iter__ = lambda self: iter(tuple(getattr(self, n) for n in names))
    cls.__len__ = lambda self: len(names)
    same = cls.__eq__
    def equal(self, other):
        return tuple(self) == other if isinstance(other, tuple) else same(self, other)
    cls.__eq__ = equal
    if name in ALIASES:
        _aliased(cls, ALIASES[name])
    return cls

def held(name, construct):
    def begin(self, *args):
        self._native_held = args[0] if len(args) == 1 and type(args[0]).__name__ == "Held" else construct(*args)
    return type(name, (), {"__init__": begin})

def write_back(old, new):
    if isinstance(old, dict):
        old.clear(); old.update(new)
    elif isinstance(old, list):
        old[:] = new
    elif isinstance(old, set):
        old.clear(); old.update(new)
    elif dataclasses.is_dataclass(old):
        for f in dataclasses.fields(old):
            object.__setattr__(old, f.name, getattr(new, f.name))

def bind(name, signatures, call, names):
    def run(*args, **kwargs):
        return call(args, kwargs)
    run.__name__ = name
    run.__doc__ = "\n".join(signatures)
    run.names = names
    return run
)py";

nb::dict& helpers() {
  static nb::dict* held = [] {
    auto* scope = new nb::dict;
    nb::module_::import_("builtins").attr("exec")(kHelpers, *scope);
    return scope;
  }();
  return *held;
}

}  // namespace

nb::object chunk_info_of(nb::handle data) {
  auto held = std::make_shared<Arena>();
  const Dict& root = binding::dict_arg(data, *held);
  return wrap<ChunkInfo>(std::make_shared<ChunkInfo>(held, &root));
}

bool named(Sym sym) {
  static Sym known = 0;
  static int probes = 0;
  if (sym >= known) known = intern("\x01 probe " + std::to_string(++probes));
  return sym < known;
}
nb::object helper(const char* name) { return nb::object(helpers()[name]); }
nb::object seq(nb::list items) { return helper("Seq")(items); }
nb::object text(std::string_view value) {
  PyObject* made = PyUnicode_DecodeUTF8(value.data(), static_cast<Py_ssize_t>(value.size()), "surrogatepass");
  if (made != nullptr) return nb::steal(made);
  PyErr_Clear();
  return nb::bytes(value.data(), value.size());
}
const std::string& blob(nb::handle bytes) {
  return str(intern(std::string_view(PyBytes_AS_STRING(bytes.ptr()), static_cast<std::size_t>(PyBytes_GET_SIZE(bytes.ptr())))));
}
void write_back(nb::handle original, nb::object now) { helper("write_back")(original, now); }

nb::object held_class(const std::type_info&, const char* name, nb::object construct) { return helper("held")(name, construct); }
const Held* held_in(nb::handle object) {
  nb::object native;
  if (nb::hasattr(object, "_native_held")) native = object.attr("_native_held");
  else return nullptr;
  return nb::cast<const Held*>(native);
}

std::string snake(std::string_view name, bool constant) {
  if (constant && name.size() > 1 && name[0] == 'k' && name[1] >= 'A' && name[1] <= 'Z') name.remove_prefix(1);
  std::string out;
  for (std::size_t i = 0; i < name.size(); ++i) {
    const bool upper = name[i] >= 'A' && name[i] <= 'Z';
    if (upper && i > 0) out += '_';
    out += static_cast<char>(name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i]);
  }
  return out;
}

nb::object bind(std::string name, std::shared_ptr<Overloads> overloads, bool method) {
  nb::object call = nb::cpp_function([overloads, method, name](nb::tuple given, nb::dict keywords) -> nb::object {
    const auto named = nb::borrow<nb::kwargs>(keywords);
    nb::handle self;
    auto args = nb::borrow<nb::args>(given);
    if (method) {
      self = given[0];
      args = nb::steal<nb::args>(PyTuple_GetSlice(given.ptr(), 1, PyTuple_GET_SIZE(given.ptr())));
    }
    std::string refused;
    for (std::size_t i = 0; i < overloads->callers.size(); ++i) {
      try {
        return overloads->callers[i](self, args, named);
      } catch (const Mismatch& problem) {
        refused += "\n  " + overloads->signatures[i] + ": " + problem.what();
      }
    }
    throw nb::type_error((name + refused).c_str());
  });
  nb::list signatures;
  for (const std::string& each : overloads->signatures) signatures.append(each.c_str());
  nb::list names;
  for (const auto& each : overloads->names) {
    nb::list row;
    for (const std::string& parameter : each) row.append(parameter.c_str());
    names.append(row);
  }
  return helper("bind")(name.c_str(), signatures, call, names);
}

std::vector<Registered>& registry() {
  static std::vector<Registered> held;
  return held;
}

}  // namespace reflected

NB_MODULE(_reflected, m) {
  using namespace reflected;
  nb::set_leak_warnings(false);
  nb::class_<Held>(m, "Held");
  nb::exception<NotPorted>(m, "NotPorted", PyExc_NotImplementedError);
  nb::exception<api::FetchError>(m, "FetchError");
  nb::exception<cli::MapAmbiguity>(m, "MapAmbiguityError");
  nb::register_exception_translator([](const std::exception_ptr& thrown, void*) {
    try {
      std::rethrow_exception(thrown);
    } catch (const cli::argparse::Exit& done) {
      PyErr_SetObject(PyExc_SystemExit, nb::int_(done.code).ptr());
    }
  });
  nb::exception<cache::Miss>(m, "CacheMissError");
  nb::exception<ConvergenceError>(m, "ConvergenceError", PyExc_RuntimeError);
  nb::exception<runs::CarryDiverged>(m, "CarryDivergedError", PyExc_RuntimeError);
  nb::exception<scrape::SheetFormatError>(m, "SheetFormatError");
  nb::exception<costing::dps_bridge::Unavailable>(m, "DpsUnavailableError", PyExc_RuntimeError);
  // **No test reaches the network**, and that is enforced here rather than
  // asked for: every request the engine makes in this process goes to Python,
  // which refuses it unless the test put something there to answer.
  api::set_transport([](const std::string& url, double timeout, bool wiki) {
    const nb::gil_scoped_acquire hold;
    const nb::object found = nb::module_::import_("engine.offline").attr("answer")(url.c_str(), timeout, wiki);
    api::Reply out;
    const auto failure = nb::cast<std::string>(nb::str(nb::object(found[0])));
    out.failure = failure == "http" ? api::Reply::Failure::Http : failure == "timeout" ? api::Reply::Failure::TimedOut
                  : failure == "network" ? api::Reply::Failure::Network : api::Reply::Failure::None;
    out.status = nb::cast<long>(nb::int_(nb::object(found[1])));
    const nb::bytes body = nb::cast<nb::bytes>(nb::object(found[2]));
    out.body.assign(body.c_str(), body.size());
    out.reason = nb::cast<std::string>(nb::str(nb::object(found[3])));
    return out;
  });
  m.def("chunk_info", &chunk_info_of);
  m.attr("ALIASES") = helper("ALIASES");
  // Filled on first import, so one test file does not pay for all of them.
  nb::dict fillers;
  for (const Registered& each : registry()) {
    std::string name = each.path;
    std::ranges::replace(name, '/', '.');
    fillers[name.c_str()] = nb::cpp_function([each](nb::module_ into) {
      Module filling{into, {}, {}};
      each.fill(filling);
      for (const auto& [function, overloads] : filling.functions) nb::setattr(into, function.c_str(), bind(function, overloads, false));
      into.attr("__skipped__") = filling.skipped;
    });
  }
  m.attr("FILLERS") = fillers;
}
