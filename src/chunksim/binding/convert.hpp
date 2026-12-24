// Python objects to `Value`s and back. Copies both ways: nothing in the engine
// ever holds a reference into the interpreter, which is what lets a call
// release the GIL.
#pragma once
#include <nanobind/nanobind.h>

#include "derive/challenges.hpp"
#include "derive/sources.hpp"
#include "model/value.hpp"

namespace chunksim::binding {
namespace nb = nanobind;

inline Sym sym_of(nb::handle text) {
  Py_ssize_t size = 0;
  const char* data = PyUnicode_AsUTF8AndSize(text.ptr(), &size);
  if (data == nullptr) {  // half a surrogate pair, which a `str` may hold and UTF-8 may not
    PyErr_Clear();
    const nb::object bytes = nb::steal(PyUnicode_AsEncodedString(text.ptr(), "utf-8", "surrogatepass"));
    if (!bytes.is_valid()) throw nb::python_error();
    return intern({PyBytes_AS_STRING(bytes.ptr()), static_cast<std::size_t>(PyBytes_GET_SIZE(bytes.ptr()))});
  }
  return intern({data, static_cast<std::size_t>(size)});
}

inline nb::object text_of(Sym sym) {
  const std::string& text = str(sym);
  nb::object found = nb::steal(PyUnicode_DecodeUTF8(text.data(), static_cast<Py_ssize_t>(text.size()), "surrogatepass"));
  if (!found.is_valid()) throw nb::python_error();
  return found;
}

inline Value to_value(nb::handle object, Arena& arena);

inline void fill(Dict& out, nb::handle mapping, Arena& arena) {
  // `.items()` rather than `PyDict_Next`, so a `MappingProxyType` works too.
  if (PyDict_Check(mapping.ptr())) {
    PyObject *key = nullptr, *value = nullptr;
    Py_ssize_t at = 0;
    out.reserve(static_cast<std::size_t>(PyDict_GET_SIZE(mapping.ptr())));
    while (PyDict_Next(mapping.ptr(), &at, &key, &value))
      if (PyUnicode_Check(key)) out[sym_of(key)] = to_value(value, arena);
    return;
  }
  for (nb::handle pair : mapping.attr("items")())
    if (PyUnicode_Check(nb::object(pair[0]).ptr()))
      out[sym_of(nb::object(pair[0]))] = to_value(nb::object(pair[1]), arena);
}

inline Value to_value(nb::handle object, Arena& arena) {
  PyObject* o = object.ptr();
  if (o == Py_None) return {};
  if (PyBool_Check(o)) return Value::boolean(o == Py_True);
  if (PyLong_Check(o)) {
    const long long value = PyLong_AsLongLong(o);
    if (value == -1 && PyErr_Occurred()) throw nb::python_error();
    return Value::integer(value);
  }
  if (PyFloat_Check(o)) return Value::real(PyFloat_AS_DOUBLE(o));
  if (PyUnicode_Check(o)) return Value::string(sym_of(object));
  if (PyList_Check(o) || PyTuple_Check(o)) {
    List* list = arena.list();
    for (nb::handle item : object) {
      const Value value = to_value(item, arena);
      list->push_back(value);
    }
    return Value::of(list);
  }
  if (PyMapping_Check(o)) {
    Dict* dict = arena.dict();
    fill(*dict, object, arena);
    return Value::of(dict);
  }
  throw nb::type_error("chunksim._engine: a value is neither JSON nor a mapping");
}

inline const Dict& dict_arg(nb::handle object, Arena& arena) {
  if (object.is_none()) return kEmptyDict;
  Dict* dict = arena.dict();
  fill(*dict, object, arena);
  return *dict;
}

inline nb::object from_value(const Value& value) {
  switch (value.type) {
    case Value::Type::Null: return nb::none();
    case Value::Type::Bool: return nb::bool_(value.b);
    case Value::Type::Int: return nb::int_(value.i);
    case Value::Type::Float: return nb::float_(value.f);
    case Value::Type::Str: return text_of(value.s);
    case Value::Type::List: {
      nb::list out;
      for (const Value& item : *value.list) out.append(from_value(item));
      return out;
    }
    case Value::Type::Dict: {
      nb::dict out;
      for (const auto& [key, item] : *value.dict) out[text_of(key)] = from_value(item);
      return out;
    }
  }
  return nb::none();
}

inline nb::object from_tag(Sym tag) {
  return tag == kNoSym ? nb::object(nb::bool_(true)) : text_of(tag);
}
inline nb::dict from_sources(const Sources& sources) {
  nb::dict out;
  for (const auto& [name, tag] : sources) out[text_of(name)] = from_tag(tag);
  return out;
}
inline nb::dict from_table(const SourceTable& table) {
  nb::dict out;
  for (const auto& [name, sources] : table) out[text_of(name)] = from_sources(sources);
  return out;
}

inline SourceTable to_table(nb::handle mapping) {
  SourceTable out;
  for (nb::handle pair : mapping.attr("items")()) {
    Sources& sources = out[sym_of(nb::object(pair[0]))];
    for (nb::handle entry : nb::object(pair[1]).attr("items")()) {
      const nb::object tag = entry[1];
      sources[sym_of(nb::object(entry[0]))] = PyUnicode_Check(tag.ptr()) ? sym_of(tag) : kNoSym;
    }
  }
  return out;
}

}  // namespace chunksim::binding
