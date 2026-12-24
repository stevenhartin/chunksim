// The engine's insides as Python, for the tests and nothing else.
//
// **Nothing here is written per function.** C++26 reflection walks a module's
// namespaces, the anonymous ones included, and binds what it finds: `kRollTicks`
// as `ROLL_TICKS`, a function under its own name and its own parameters' names,
// and a struct as a dataclass, so `Rate(value=3.0)`, `dataclasses.replace` and
// `==` all mean what they say. A test therefore reads a module the way its own
// source does, and adding a function to the engine adds it here.
//
// **Everything crosses by value and nothing is ever freed.** The process is a test
// run, and "who owns this" is a question worth not having. A parameter taken by
// non-const reference is written back to the object it came from.
//
// Needs GCC 16. The program that ships does not.
#pragma once
#include <nanobind/nanobind.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <meta>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "costing/dps_bridge.hpp"
#include "costing/item_walk.hpp"
#include "derive/challenges.hpp"
#include "derive/sources.hpp"
#include "model/build.hpp"
#include "model/chunkinfo.hpp"
#include "model/value.hpp"
#include "store/cache.hpp"
#include "../../src/chunksim/binding/convert.hpp"

namespace chunksim::cli::argparse {
class Parser;
struct Argument;
}  // namespace chunksim::cli::argparse

namespace reflected {

namespace nb = nanobind;
// A type of somebody else's that Python knows as something plainer. A
// specialisation gives `to_py` and `from_py`.
template <class T> struct Foreign : std::false_type {};
using std::meta::info;
using namespace chunksim;

struct Mismatch : std::runtime_error {
  using std::runtime_error::runtime_error;
};

inline Arena& arena() {
  static Arena* held = new Arena;
  return *held;
}
// A `Sym` is a plain `uint32_t`, so a table of numbers looks like one of names;
// an id nobody was ever given is a number.
bool named(Sym sym);
// The Python half: `Seq`, a tuple equal to a list, and the dataclass maker.
nb::object helper(const char* name);
nb::object seq(nb::list items);
// A `std::string` holds text or a file's bytes: what is not UTF-8 is `bytes`.
nb::object text(std::string_view value);
const std::string& blob(nb::handle bytes);

template <class T, template <class...> class C> constexpr bool is_a = false;
template <template <class...> class C, class... A> constexpr bool is_a<C<A...>, C> = true;
template <class T> constexpr bool is_array = false;
template <class T, std::size_t N> constexpr bool is_array<std::array<T, N>> = true;

template <class T> constexpr bool is_span = false;
template <class T, std::size_t N> constexpr bool is_span<std::span<T, N>> = true;

template <class T> constexpr bool is_omap = [] {
  if constexpr (requires { typename T::Entry; }) return std::derived_from<T, OMap<typename T::Entry::second_type>>;
  else return false;
}();
template <class T> constexpr bool is_map = is_a<T, std::map> || is_a<T, std::unordered_map>;
template <class T> constexpr bool is_set = is_a<T, std::set> || is_a<T, std::unordered_set>;

template <class T> consteval auto fields() {
  return std::define_static_array(nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()));
}
template <class T> consteval bool all_public() {
  for (info m : nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()))
    if (!is_public(m) || !has_identifier(m)) return false;
  return true;
}
template <class T> constexpr bool is_record = [] {
  if constexpr (std::is_class_v<T> && !std::is_polymorphic_v<T> && std::is_copy_constructible_v<T>)
    return all_public<T>() && std::is_aggregate_v<T> && !std::is_empty_v<T>;
  else return false;
}();

// Declared everywhere and laid out in one file: handed back and forth, never looked into.
template <class T> constexpr bool is_opaque = std::is_same_v<std::remove_cv_t<T>, costing::dps_bridge::Fights>;

template <class T> nb::object to_py(const T& value);
template <class T> std::shared_ptr<T> from_py(nb::handle object);
template <class T> consteval bool crosses();

std::string snake(std::string_view name, bool constant);

// --- objects that stay C++ ------------------------------------------------

struct Held {
  std::shared_ptr<const void> pointer;
  const std::type_info* type = nullptr;
};
nb::object held_class(const std::type_info& type, const char* name, nb::object construct);
template <class T> nb::object wrap(std::shared_ptr<const T> pointer);
const Held* held_in(nb::handle object);

// --- records ---------------------------------------------------------------

template <class T> nb::object record_class();
template <class T> std::string class_name() {
  if constexpr (has_identifier(^^T)) return std::string(identifier_of(^^T));
  else return "Record";
}

template <class T> consteval bool crosses_all() {
  if constexpr (is_record<T>) {
    bool ok = true;
    template for (constexpr info m : fields<T>()) ok = ok && crosses<typename [:type_of(m):]>();
    return ok;
  }
  return false;
}
// Inputs are passed as structs of references, which cannot be made empty and
// then filled: they are built whole, over blanks that live for ever.
template <class T> consteval std::size_t last_reference() {
  std::size_t at = 0, found = 0;
  for (info m : nonstatic_data_members_of(^^T, std::meta::access_context::unchecked())) {
    ++at;
    if (is_reference_type(type_of(m))) found = at;
  }
  return found;
}
template <class T, std::size_t I> using Field = typename [:type_of(fields<T>()[I]):];
template <class F> std::remove_cvref_t<F>& blank() {
  static auto* held = new std::remove_cvref_t<F>();
  return *held;
}
template <class T, class S> constexpr bool blanks_exist = false;
template <class T, std::size_t... I> constexpr bool blanks_exist<T, std::index_sequence<I...>> =
    (std::is_default_constructible_v<std::remove_cvref_t<Field<T, I>>> && ...);
template <class T> constexpr bool can_construct_empty =
    std::is_default_constructible_v<T> || (last_reference<T>() > 0 && blanks_exist<T, std::make_index_sequence<last_reference<T>()>>);
template <class T> T* new_blank() {
  if constexpr (last_reference<T>() == 0) return new T{};
  else return []<std::size_t... I>(std::index_sequence<I...>) {
    return new T{blank<Field<T, I>>()...};
  }(std::make_index_sequence<last_reference<T>()>());
}

template <class T> consteval bool crosses() {
  using U = std::remove_cv_t<T>;
  if constexpr (std::is_reference_v<T>) return crosses<std::remove_cvref_t<T>>();
  // The parser is only ever built where it is: it owns what it hands out.
  else if constexpr (std::is_same_v<U, cli::argparse::Parser> || std::is_same_v<U, cli::argparse::Argument>) return false;
  else if constexpr (Foreign<U>::value) return true;
  else if constexpr (std::is_same_v<U, Value> || std::is_same_v<U, Dict> || std::is_same_v<U, List>) return true;
  else if constexpr (std::is_arithmetic_v<U> || std::is_enum_v<U>) return true;
  else if constexpr (std::is_same_v<U, std::string> || std::is_same_v<U, std::string_view>) return true;
  else if constexpr (std::is_pointer_v<U>) return std::is_same_v<U, const char*> || (std::is_object_v<std::remove_pointer_t<U>> && !std::is_same_v<U, char*> && crosses<std::remove_cv_t<std::remove_pointer_t<U>>>());
  else if constexpr (std::is_array_v<U>) return crosses<std::remove_extent_t<U>>();
  else if constexpr (is_a<U, std::function>) return true;
  else if constexpr (is_a<U, std::pair>) return crosses<typename U::first_type>() && crosses<typename U::second_type>();
  else if constexpr (is_a<U, std::tuple>) return true;
  else if constexpr (is_omap<U>) return crosses<typename U::Entry::second_type>();
  else if constexpr (is_map<U>) return crosses<typename U::key_type>() && crosses<typename U::mapped_type>();
  else if constexpr (is_a<U, std::optional> || is_a<U, std::vector> || is_a<U, std::deque> || is_set<U> || is_array<U>) return crosses<typename U::value_type>();
  else if constexpr (is_span<U>) return crosses<typename U::element_type>();
  else if constexpr (is_a<U, std::shared_ptr>) {
    if constexpr (is_opaque<typename U::element_type>) return true;
    else return requires { sizeof(typename U::element_type); };
  }
  else if constexpr (is_a<U, std::variant>) return false;
  else if constexpr (std::is_class_v<U>) return requires { sizeof(U); } && !std::is_same_v<U, std::filesystem::path>;
  else return false;
}
template <> consteval bool crosses<std::filesystem::path>() { return true; }

// A class that is one private container and nothing else is that container.
template <class T> consteval bool is_wrapper() {
  if constexpr (!std::is_class_v<T>) return false;
  else {
    const auto members = nonstatic_data_members_of(^^T, std::meta::access_context::unchecked());
    return members.size() == 1 && !is_public(members[0]) && has_identifier(members[0]) && identifier_of(members[0]) == "held_";
  }
}

template <class T> nb::object to_py(const T& value) {
  using U = std::remove_cv_t<T>;
  if constexpr (Foreign<U>::value) return Foreign<U>::to_py(value);
  else if constexpr (std::is_same_v<U, Value>) return binding::from_value(value);
  else if constexpr (std::is_same_v<U, Dict>) return binding::from_value(Value::of(&value));
  else if constexpr (std::is_same_v<U, List>) return binding::from_value(Value::of(&value));
  else if constexpr (std::is_same_v<U, cache::Document>) return binding::from_value(Value::of(value.data));
  else if constexpr (std::is_same_v<U, bool>) return nb::bool_(value);
  else if constexpr (std::is_same_v<U, Sym>) {
    if (value == kNoSym) return nb::none();
    return named(value) ? binding::text_of(value) : nb::object(nb::int_(value));
  }
  else if constexpr (std::is_same_v<U, char>) return nb::str(&value, 1);
  else if constexpr (std::is_enum_v<U>) {
    template for (constexpr info e : std::define_static_array(enumerators_of(^^U)))
      if (value == [:e:]) return nb::str(std::define_static_string(identifier_of(e)));
    return nb::none();
  }
  else if constexpr (std::is_floating_point_v<U>) return nb::float_(value);
  else if constexpr (std::is_integral_v<U>) return nb::int_(value);
  else if constexpr (std::is_same_v<U, std::string> || std::is_same_v<U, std::string_view>) return text(value);
  else if constexpr (std::is_same_v<U, std::filesystem::path>) return nb::module_::import_("pathlib").attr("Path")(value.string().c_str());
  else if constexpr (std::is_same_v<U, const char*>) return value == nullptr ? nb::object(nb::none()) : nb::object(nb::str(value));
  else if constexpr (std::is_pointer_v<U>) {
    using P = std::remove_cv_t<std::remove_pointer_t<U>>;
    if (value == nullptr) return nb::none();
    if constexpr (is_record<P> || !std::is_class_v<P> || is_omap<P> || is_a<P, std::vector> || is_map<P> || is_set<P>) return to_py<P>(*value);
    else return wrap<P>(std::shared_ptr<const P>(std::shared_ptr<void>(), value));
  }
  // The work a `Spread` is handed to share out.
  else if constexpr (std::is_same_v<U, std::function<void(std::size_t)>>)
    return value ? nb::object(nb::cpp_function([value](std::size_t piece) { value(piece); })) : nb::object(nb::none());
  else if constexpr (is_a<U, std::function>) return nb::none();
  else if constexpr (is_a<U, std::optional>) return value ? to_py(*value) : nb::object(nb::none());
  else if constexpr (is_a<U, std::pair>) return nb::make_tuple(to_py(value.first), to_py(value.second));
  else if constexpr (is_a<U, std::tuple>) return std::apply([](const auto&... each) { return nb::object(nb::make_tuple(to_py(each)...)); }, value);
  else if constexpr (is_omap<U>) {
    nb::dict out;
    for (const auto& [key, held] : value) {
      if constexpr (std::is_same_v<typename U::Entry::second_type, Sym>) out[binding::text_of(key)] = binding::from_tag(held);
      else out[binding::text_of(key)] = to_py(held);
    }
    return out;
  }
  else if constexpr (is_map<U>) {
    nb::dict out;
    for (const auto& [key, held] : value) out[to_py(key)] = to_py(held);
    return out;
  }
  else if constexpr (is_set<U>) {
    nb::set out;
    for (const auto& each : value) out.add(to_py(each));
    return nb::steal(PyFrozenSet_New(out.ptr()));
  }
  else if constexpr (std::is_array_v<U> || is_array<U> || is_a<U, std::vector> || is_a<U, std::deque> || is_span<U>) {
    nb::list out;
    for (const auto& each : value) out.append(to_py<std::remove_cvref_t<decltype(each)>>(each));
    return seq(out);
  }
  else if constexpr (is_a<U, std::shared_ptr>) {
    if (!value) return nb::none();
    using E = std::remove_cv_t<typename U::element_type>;
    if constexpr (is_opaque<E>) {
      static const auto* cls = new nb::object(held_class(typeid(U), "Opaque", nb::none()));
      return (*cls)(nb::cast(new Held{value, &typeid(std::shared_ptr<const E>)}, nb::rv_policy::take_ownership));
    } else if constexpr (is_omap<E> || is_map<E> || is_a<E, std::vector>) return to_py<E>(*value);  // shared to save a copy, not to be one thing
    else return wrap<E>(value);
  }
  else if constexpr (is_wrapper<U>()) return to_py<std::remove_cvref_t<decltype(value.[:fields<U>()[0]:])>>(value.[:fields<U>()[0]:]);
  else if constexpr (is_record<U> && crosses_all<U>()) {
    nb::dict given;
    template for (constexpr info m : fields<U>()) {
      using F = std::remove_cv_t<typename [:type_of(m):]>;
      given[std::define_static_string(identifier_of(m))] = to_py<std::remove_cvref_t<F>>(value.[:m:]);
    }
    nb::object made = record_class<U>()(**given);
    return made;
  }
  else if constexpr (std::is_copy_constructible_v<U>) return wrap<U>(std::make_shared<U>(value));
  else return wrap<U>(std::shared_ptr<const U>(std::shared_ptr<void>(), &value));
}

template <class F> struct Callback;
template <class R, class... A> struct Callback<std::function<R(A...)>> {
  static std::function<R(A...)> of(nb::object call) {
    auto* kept = new nb::object(call);
    return [kept](A... given) -> R {
      const nb::gil_scoped_acquire hold;
      nb::object found = (*kept)(to_py<std::remove_cvref_t<A>>(given)...);
      if constexpr (!std::is_void_v<R>) return *from_py<std::remove_cvref_t<R>>(found);
    };
  }
};

template <class T> std::shared_ptr<T> from_py(nb::handle object) {
  using U = T;
  PyObject* o = object.ptr();
  const auto refuse = [&] { throw Mismatch(std::string("cannot read ") + std::define_static_string(display_string_of(^^U)) + " from " + nb::cast<std::string>(nb::str(object.type()))); };
  if constexpr (Foreign<U>::value) return std::make_shared<U>(Foreign<U>::from_py(object));
  // What an answer is built in: one for the whole process, and no test's business.
  else if constexpr (std::is_same_v<U, Arena>) return std::shared_ptr<U>(std::shared_ptr<void>(), &arena());
  else if constexpr (std::is_same_v<U, Value>) return std::make_shared<U>(binding::to_value(object, arena()));
  else if constexpr (std::is_same_v<U, Dict>) {
    if (object.is_none()) return std::make_shared<U>();
    if (!PyObject_HasAttrString(o, "keys") || PyTuple_Check(o) || PyList_Check(o) || PyUnicode_Check(o)) refuse();
    return std::shared_ptr<U>(std::shared_ptr<void>(), const_cast<Dict*>(&binding::dict_arg(object, arena())));
  }
  else if constexpr (std::is_same_v<U, List>) return std::shared_ptr<U>(std::shared_ptr<void>(), const_cast<List*>(binding::to_value(object, arena()).list));
  else if constexpr (std::is_same_v<U, bool>) {
    if (!PyBool_Check(o)) refuse();
    return std::make_shared<U>(o == Py_True);
  }
  else if constexpr (std::is_same_v<U, Sym>) {
    if (object.is_none() || o == Py_True) return std::make_shared<Sym>(kNoSym);
    if (PyLong_Check(o)) return std::make_shared<Sym>(static_cast<Sym>(PyLong_AsUnsignedLong(o)));
    if (!PyUnicode_Check(o)) refuse();
    return std::make_shared<Sym>(binding::sym_of(object));
  }
  else if constexpr (std::is_enum_v<U>) {
    template for (constexpr info e : std::define_static_array(enumerators_of(^^U)))
      if (PyUnicode_Check(o) && nb::cast<std::string>(object) == identifier_of(e)) return std::make_shared<U>([:e:]);
    refuse();
    return nullptr;
  }
  else if constexpr (std::is_floating_point_v<U>) {
    if (!PyFloat_Check(o) && !PyLong_Check(o)) refuse();
    return std::make_shared<U>(PyFloat_AsDouble(o));
  }
  else if constexpr (std::is_integral_v<U>) {
    if (!PyLong_Check(o)) refuse();
    return std::make_shared<U>(static_cast<U>(PyLong_AsLongLong(o)));
  }
  else if constexpr (std::is_same_v<U, std::string>) {
    if (PyBytes_Check(o)) return std::make_shared<U>(blob(object));
    if (!PyUnicode_Check(o)) refuse();
    return std::make_shared<U>(str(binding::sym_of(object)));
  }
  else if constexpr (std::is_same_v<U, std::string_view>) {
    if (PyBytes_Check(o)) return std::make_shared<U>(blob(object));
    if (!PyUnicode_Check(o)) refuse();
    return std::make_shared<U>(str(binding::sym_of(object)));
  }
  else if constexpr (std::is_same_v<U, std::filesystem::path>) return std::make_shared<U>(nb::cast<std::string>(nb::str(object)));
  else if constexpr (std::is_same_v<U, const char*>) {
    if (object.is_none()) return std::make_shared<U>(nullptr);
    if (!PyUnicode_Check(o)) refuse();
    return std::make_shared<U>(str(binding::sym_of(object)).c_str());
  }
  else if constexpr (std::is_pointer_v<U>) {
    if (object.is_none()) return std::make_shared<U>(nullptr);
    if constexpr (std::is_same_v<U, const costing::RecipeRow*>) {
      // One row is one address: the engine asks which recipe this is, not what it says.
      static std::unordered_map<PyObject*, std::shared_ptr<costing::RecipeRow>> rows;
      auto& row = rows[o];
      if (!row) row = from_py<costing::RecipeRow>(nb::borrow(object).release());
      return std::make_shared<U>(row.get());
    }
    auto* kept = new auto(from_py<std::remove_cv_t<std::remove_pointer_t<U>>>(object));
    return std::make_shared<U>(kept->get());
  }
  else if constexpr (is_a<U, std::function>) {
    if (object.is_none()) return std::make_shared<U>();
    if (!PyCallable_Check(o)) refuse();
    return std::make_shared<U>(Callback<U>::of(nb::borrow(object)));
  }
  else if constexpr (is_a<U, std::optional>) {
    if (object.is_none()) return std::make_shared<U>();
    return std::make_shared<U>(*from_py<typename U::value_type>(object));
  }
  else if constexpr (is_a<U, std::pair>) {
    if (PyUnicode_Check(o) || !PySequence_Check(o) || nb::len(object) != 2) refuse();
    return std::make_shared<U>(*from_py<std::remove_cv_t<typename U::first_type>>(nb::object(object[0])),
                               *from_py<std::remove_cv_t<typename U::second_type>>(nb::object(object[1])));
  }
  else if constexpr (is_a<U, std::tuple>) {
    if (!PySequence_Check(o) || nb::len(object) != std::tuple_size_v<U>) refuse();
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
      return std::make_shared<U>(*from_py<std::tuple_element_t<I, U>>(nb::object(object[I]))...);
    }(std::make_index_sequence<std::tuple_size_v<U>>());
  }
  else if constexpr (is_omap<U> || is_map<U>) {
    if (object.is_none()) return std::make_shared<U>();  // Python's `| None = None`
    if (!nb::hasattr(object, "keys")) refuse();  // an engine record may have a field called `items`
    auto out = std::make_shared<U>();
    for (nb::handle entry : object.attr("items")()) {
      const nb::object key = nb::object(entry[0]), held = nb::object(entry[1]);
      if constexpr (is_omap<U>) (*out)[binding::sym_of(key)] = *from_py<typename U::Entry::second_type>(held);
      else out->insert_or_assign(*from_py<typename U::key_type>(key), *from_py<typename U::mapped_type>(held));
    }
    return out;
  }
  else if constexpr (is_set<U> || is_a<U, std::vector> || is_a<U, std::deque>) {
    if (object.is_none()) return std::make_shared<U>();
    if (PyUnicode_Check(o) || !nb::hasattr(object, "__iter__")) refuse();
    auto out = std::make_shared<U>();
    // Rows of `(name, value)` are a dict to whoever reads them by name.
    const nb::object rows = is_a<typename U::value_type, std::pair> && PyDict_Check(o) ? nb::object(object.attr("items")()) : nb::borrow(object);
    for (nb::handle each : rows) out->insert(out->end(), *from_py<typename U::value_type>(each));
    return out;
  }
  else if constexpr (is_array<U>) {
    auto out = std::make_shared<U>();
    std::size_t at = 0;
    for (nb::handle each : object) (*out)[at++] = *from_py<typename U::value_type>(each);
    return out;
  }
  else if constexpr (is_span<U>) {
    auto* kept = new auto(from_py<std::vector<std::remove_cv_t<typename U::element_type>>>(object));
    return std::make_shared<U>(**kept);
  }
  else if constexpr (is_a<U, std::shared_ptr>) {
    using E = std::remove_cv_t<typename U::element_type>;
    if (object.is_none()) return std::make_shared<U>();
    if constexpr (is_opaque<E>) {
      const Held* held = held_in(object);
      if (held == nullptr || *held->type != typeid(std::shared_ptr<const E>)) refuse();
      return std::make_shared<U>(std::static_pointer_cast<const E>(held->pointer));
    } else return std::make_shared<U>(from_py<E>(object));
  }
  else if constexpr (is_wrapper<U>()) {
    auto out = std::make_shared<U>();
    out->[:fields<U>()[0]:] = *from_py<std::remove_cvref_t<decltype(out->[:fields<U>()[0]:])>>(object);
    return out;
  }
  else {
    if (const Held* held = held_in(object); held != nullptr) {
      if (*held->type != typeid(U)) refuse();
      return std::const_pointer_cast<U>(std::static_pointer_cast<const U>(held->pointer));
    }
    if constexpr (is_record<U> && crosses_all<U>() && last_reference<U>() > 0) {
      if (!nb::hasattr(object, "__dataclass_fields__")) refuse();
      return [&]<std::size_t... I>(std::index_sequence<I...>) {
        auto* kept = new auto(std::make_tuple(from_py<std::remove_cvref_t<Field<U, I>>>(
            object.attr(std::define_static_string(identifier_of(fields<U>()[I]))))...));
        return std::shared_ptr<U>(new U{*std::get<I>(*kept)...});
      }(std::make_index_sequence<fields<U>().size()>());
    } else if constexpr (is_record<U> && crosses_all<U>() && can_construct_empty<U>) {
      auto out = std::make_shared<U>();
      if (PyTuple_Check(o)) {
        std::size_t at = 0;
        const std::size_t size = nb::len(object);
        template for (constexpr info m : fields<U>()) {
          using F = std::remove_cv_t<typename [:type_of(m):]>;
          if constexpr (std::is_assignable_v<typename [:type_of(m):]&, const F&>) if (at < size) out->[:m:] = *from_py<F>(nb::object(object[at]));
          ++at;
        }
        if (size > at) refuse();
        return out;
      }
      if (!nb::hasattr(object, "__dataclass_fields__")) refuse();
      template for (constexpr info m : fields<U>()) {
        using F = std::remove_cv_t<typename [:type_of(m):]>;
        constexpr const char* name = std::define_static_string(identifier_of(m));
        if constexpr (std::is_assignable_v<typename [:type_of(m):]&, const F&>) {
          if (!nb::hasattr(object, name)) refuse();
          out->[:m:] = *from_py<F>(object.attr(name));
        }
      }
      return out;
    }
    refuse();
    return nullptr;
  }
}

// --- calling ----------------------------------------------------------------

using Caller = std::function<nb::object(nb::handle self, const nb::args&, const nb::kwargs&)>;

template <info F> consteval auto parameters() { return std::define_static_array(parameters_of(F)); }
template <info F, std::size_t I> using Parameter = typename [:type_of(parameters<F>()[I]):];
template <info F> consteval std::size_t required() {
  std::size_t count = 0;
  for (info p : parameters_of(F)) count += !has_default_argument(p);
  return count;
}
template <info F> consteval bool callable() {
  bool ok = true;
  template for (constexpr info p : parameters<F>()) ok = ok && crosses<typename [:type_of(p):]>();
  using R = typename [:return_type_of(F):];
  if constexpr (!std::is_void_v<R>) ok = ok && crosses<R>();
  return ok;
}

template <info F> consteval bool constructible_by() {
  bool ok = true;
  template for (constexpr info p : parameters<F>()) ok = ok && crosses<typename [:type_of(p):]>();
  return ok;
}

template <class P> decltype(auto) pass(const std::shared_ptr<std::remove_cvref_t<P>>& held) {
  if constexpr (std::is_lvalue_reference_v<P>) return static_cast<P>(*held);
  else if constexpr (std::is_rvalue_reference_v<P>) return std::move(*held);
  else if constexpr (std::is_copy_constructible_v<P>) return std::remove_cvref_t<P>(*held);
  else return std::move(*held);
}
void write_back(nb::handle original, nb::object now);

template <info F, std::size_t... I>
nb::object call_with(nb::handle self, const std::vector<nb::object>& given, std::index_sequence<I...>) {
  auto held = std::make_tuple(from_py<std::remove_cvref_t<Parameter<F, I>>>(given[I])...);
  const auto owner = [&] {
    if constexpr (is_class_member(F) && !is_static_member(F)) return from_py<typename [:parent_of(F):]>(self);
    else return nullptr;
  }();
  const auto run = [&]() -> decltype(auto) {
    if constexpr (is_class_member(F) && !is_static_member(F)) {
      return owner->[:F:](pass<Parameter<F, I>>(std::get<I>(held))...);
    } else return [:F:](pass<Parameter<F, I>>(std::get<I>(held))...);
  };
  const auto after = [&] {
    ((std::is_lvalue_reference_v<Parameter<F, I>> && !std::is_const_v<std::remove_reference_t<Parameter<F, I>>> && held_in(given[I]) == nullptr
          ? write_back(given[I], to_py(*std::get<I>(held))) : void()), ...);
  };
  // Without the interpreter's lock: a batch's own threads call back into Python.
  const auto unlocked = [&]() -> decltype(auto) {
    const nb::gil_scoped_release release;
    return run();
  };
  using R = std::invoke_result_t<decltype(run)>;
  if constexpr (std::is_void_v<R>) { unlocked(); after(); return nb::none(); }
  else {
    decltype(auto) found = unlocked();
    after();
    return to_py<std::remove_cvref_t<R>>(found);
  }
}

template <info F> nb::object call(nb::handle self, const nb::args& args, const nb::kwargs& kwargs) {
  static constexpr auto ps = parameters<F>();
  std::vector<nb::object> given(ps.size());
  if (args.size() > ps.size()) throw Mismatch("too many arguments");
  for (std::size_t i = 0; i < args.size(); ++i) given[i] = args[i];
  std::size_t named = 0, at = 0;
  template for (constexpr info p : ps) {
    if constexpr (has_identifier(p)) {
      constexpr const char* name = std::define_static_string(identifier_of(p));
      if (at >= args.size() && kwargs.contains(name)) given[at] = nb::object(kwargs[name]), ++named;
    }
    if constexpr (std::is_same_v<std::remove_cvref_t<typename [:type_of(p):]>, Arena>)
      if (!given[at].is_valid()) given[at] = nb::none();
    ++at;
  }
  if (named != kwargs.size()) throw Mismatch("a keyword names no parameter");
  std::size_t count = ps.size();
  while (count > 0 && !given[count - 1].is_valid()) --count;
  // Python's `| None = None` for a table is an empty one here, and has to be said.
  count = std::max(count, required<F>());
  for (std::size_t i = 0; i < count; ++i)
    if (!given[i].is_valid()) given[i] = nb::none();
  nb::object out;
  template for (constexpr std::size_t n : std::define_static_array(std::views::iota(required<F>(), ps.size() + 1)))
    if (!out.is_valid() && n == count) out = call_with<F>(self, given, std::make_index_sequence<n>());
  if (!out.is_valid()) throw Mismatch("arguments are missing");
  return out;
}

struct Overloads {
  std::vector<Caller> callers;
  std::vector<std::string> signatures;
  std::vector<std::vector<std::string>> names;  // each one's parameters
};
template <info F> std::vector<std::string> parameter_names() {
  std::vector<std::string> out;
  template for (constexpr info p : parameters<F>()) {
    if constexpr (has_identifier(p)) out.emplace_back(std::define_static_string(identifier_of(p)));
    else out.emplace_back("");
  }
  return out;
}
nb::object bind(std::string name, std::shared_ptr<Overloads> overloads, bool method);

template <class T> void bind_own_methods(nb::object cls) {
  std::map<std::string, std::shared_ptr<Overloads>> found;
  std::set<std::string> plain;
  template for (constexpr info m : std::define_static_array(members_of(^^T, std::meta::access_context::unchecked()))) {
    if constexpr (is_function(m) && has_identifier(m) && is_public(m) && !is_static_member(m)) {
      if constexpr (callable<m>()) {
        const std::string name(identifier_of(m));
        auto& entry = found[name];
        if (!entry) entry = std::make_shared<Overloads>();
        entry->callers.push_back(&call<m>);
          entry->names.push_back(parameter_names<m>());
        entry->signatures.push_back(std::define_static_string(display_string_of(type_of(m))));
        if (parameters<m>().size() == 0) plain.insert(name);
      }
    }
  }
  for (const auto& [name, overloads] : found) {
    nb::object bound = bind(name, overloads, true);
    // What takes nothing reads as an attribute, as Python's properties do; it
    // may still be called.
    if (plain.contains(name) && overloads->callers.size() == 1) bound = helper("prop")(bound);
    nb::setattr(cls, name.c_str(), bound);
  }
}

// Only the engine's own: a `std::basic_regex` has no method a test wants.
template <class T> consteval bool is_ours() {
  info at = ^^T;
  if (has_template_arguments(at)) return false;
  while (at != ^^:: && has_parent(at)) {
    if (at == ^^chunksim) return true;
    at = parent_of(at);
  }
  return false;
}
template <class T> void bind_methods(nb::object cls) {
  if constexpr (is_ours<T>()) bind_own_methods<T>(cls);
}

template <class T> nb::object record_class() {
  static nb::object* cls = nullptr;
  if (cls == nullptr) {
    cls = new nb::object(nb::none());
    nb::list names, defaults;
    template for (constexpr info m : fields<T>()) names.append(std::define_static_string(identifier_of(m)));
    if constexpr (can_construct_empty<T>) {
      static const T* empty = new_blank<T>();
      template for (constexpr info m : fields<T>()) {
        using F = std::remove_cv_t<typename [:type_of(m):]>;
        if constexpr (has_default_member_initializer(m) || std::is_class_v<std::remove_cvref_t<F>>) defaults.append(to_py<std::remove_cvref_t<F>>(empty->[:m:]));
        else defaults.append(helper("REQUIRED"));
      }
    }
    *cls = helper("record")(class_name<T>().c_str(), names, defaults);
    bind_methods<T>(*cls);
  }
  return *cls;
}

// What a class was built from is kept for ever, since it may hold on to it.
template <class T, info C, std::size_t... I>
nb::object construct_with(const nb::args& args, std::index_sequence<I...>) {
  const auto given = [&args](std::size_t at) { return at < args.size() ? nb::object(args[at]) : nb::none(); };
  auto* kept = new auto(std::make_tuple(from_py<std::remove_cvref_t<Parameter<C, I>>>(given(I))...));
  return nb::cast(new Held{std::shared_ptr<const T>(new T(pass<Parameter<C, I>>(std::get<I>(*kept))...)), &typeid(T)},
                  nb::rv_policy::take_ownership);
}
template <class T> nb::object constructor() {
  nb::object out = nb::none();
  template for (constexpr info m : std::define_static_array(members_of(^^T, std::meta::access_context::unchecked()))) {
    if constexpr (is_constructor(m) && is_public(m) && !is_deleted(m)) {
      if constexpr (parameters_of(m).size() > 0 && !is_copy_constructor(m) && !is_move_constructor(m) && !is_defaulted(m)) {
        if constexpr (constructible_by<m>())
          out = nb::cpp_function([](nb::args args) {
            if (args.size() > parameters<m>().size()) throw nb::type_error("a constructor takes no so many arguments");
            return construct_with<T, m>(args, std::make_index_sequence<parameters<m>().size()>());
          });
      }
    }
  }
  return out;
}

// What a held one says of itself, read when asked; a record's fields are copied out instead.
template <class T> void bind_members(nb::object cls) {
  template for (constexpr info m : std::define_static_array(nonstatic_data_members_of(^^T, std::meta::access_context::unchecked()))) {
    if constexpr (is_public(m) && has_identifier(m)) {
      using F = std::remove_cvref_t<typename [:type_of(m):]>;
      if constexpr (crosses<F>())
        nb::setattr(cls, std::define_static_string(identifier_of(m)), helper("prop")(nb::cpp_function([](nb::handle self) {
          return to_py<F>((*from_py<T>(self)).[:m:]);
        })));
    }
  }
}

template <class T> nb::object wrapped_class() {
  static nb::object* cls = nullptr;
  if (cls == nullptr) {
    nb::object construct = nb::none();
    if constexpr (is_ours<T>()) construct = constructor<T>();
    cls = new nb::object(held_class(typeid(T), class_name<T>().c_str(), construct));
    if constexpr (is_ours<T>()) bind_members<T>(*cls);
    bind_methods<T>(*cls);
  }
  return *cls;
}
template <class T> nb::object wrap(std::shared_ptr<const T> pointer) {
  return wrapped_class<T>()(nb::cast(new Held{std::move(pointer), &typeid(T)}, nb::rv_policy::take_ownership));
}

// --- modules ----------------------------------------------------------------

struct Module {
  nb::module_ python;
  std::map<std::string, std::shared_ptr<Overloads>> functions;
  nb::dict skipped;
  std::set<std::string> own;  // named in the module's own namespace, which beats a neighbour's in the same file
};

consteval bool from_file(info m, std::string_view stem) {
  std::string_view file = source_location_of(m).file_name();
  const auto dot = file.rfind('.');
  return dot != file.npos && file.substr(0, dot).ends_with(stem);
}

// `Stem` is `costing/wintertodt`: what its files declare, and the whole of a
// namespace called after it, wherever that was declared.
template <info NS, info Stem, bool Whole> void walk(Module& into) {
  constexpr std::string_view stem = [:Stem:];
  constexpr std::string_view leaf = stem.substr(stem.rfind('/') + 1);
  template for (constexpr info m : std::define_static_array(members_of(NS, std::meta::access_context::unchecked()))) {
    if constexpr (is_namespace(m)) {
      if constexpr (!has_identifier(m)) walk<m, Stem, Whole>(into);
      else if constexpr (!is_namespace_alias(m)) walk<m, Stem, identifier_of(m) == leaf>(into);
    } else if constexpr (has_identifier(m) && (Whole || from_file(m, stem))) {
      constexpr const char* name = std::define_static_string(identifier_of(m));
      if constexpr (Whole) {
        if (into.own.insert(name).second) into.functions.erase(name);
      } else if (into.own.contains(name)) continue;
      if constexpr (is_function(m)) {
        if constexpr (callable<m>()) {
          auto& entry = into.functions[name];
          if (!entry) entry = std::make_shared<Overloads>();
          entry->callers.push_back(&call<m>);
          entry->names.push_back(parameter_names<m>());
          entry->signatures.push_back(std::define_static_string(display_string_of(type_of(m))));
        } else into.skipped[name] = std::define_static_string(display_string_of(type_of(m)));
      } else if constexpr (is_variable(m)) {
        using T = std::remove_cvref_t<typename [:type_of(m):]>;
        if constexpr (crosses<T>()) into.python.attr(snake(name, true).c_str()) = to_py<T>([:m:]);
        else into.skipped[name] = std::define_static_string(display_string_of(type_of(m)));
      } else if constexpr (is_type(m) && !is_type_alias(m)) {
        using T = typename [:m:];
        if constexpr (is_record<T>) {
          if constexpr (crosses_all<T>()) into.python.attr(name) = record_class<T>();
        } else if constexpr (std::is_class_v<T> && (std::is_copy_constructible_v<T> || is_ours<T>())) into.python.attr(name) = wrapped_class<T>();
      }
    }
  }
}

using Filler = void (*)(Module&);
struct Registered {
  const char* path;
  Filler fill;
};
std::vector<Registered>& registry();
struct Register {
  Register(const char* path, Filler fill) { registry().push_back({path, fill}); }
};

}  // namespace reflected
#ifdef CHUNKSIM_DPS
#include "calculator.hpp"
#endif

#define ENGINE_MODULE(path, tag)                                                    \
  namespace {                                                                       \
  constexpr const char* stem_##tag = std::define_static_string(path);               \
  void fill_##tag(reflected::Module& into) {                                        \
    reflected::walk<^^chunksim, ^^stem_##tag, false>(into);                         \
  }                                                                                 \
  const reflected::Register registered_##tag{path, &fill_##tag};                    \
  }
