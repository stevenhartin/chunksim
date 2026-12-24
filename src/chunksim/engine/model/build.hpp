// Making plain data by hand, inside an arena.
#pragma once
#include "model/value.hpp"

namespace chunksim {

// Builds one dict inside an arena: `Obj(arena)("key", value)("other", ...)`.
class Obj {
 public:
  explicit Obj(Arena& arena) : dict_(arena.dict()) {}
  Obj& operator()(std::string_view key, const Value& value) {
    (*dict_)[intern(key)] = value;
    return *this;
  }
  Obj& operator()(Sym key, const Value& value) {
    (*dict_)[key] = value;
    return *this;
  }
  operator Value() const { return Value::of(dict_); }

 private:
  Dict* dict_;
};

inline Value text_value(std::string_view text) { return Value::string(intern(text)); }
inline Value name_value(Sym sym) { return sym == kNoSym ? Value{} : Value::string(sym); }

}  // namespace chunksim
