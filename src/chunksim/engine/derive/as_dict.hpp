// Every derivation result as plain data: what Python's `as_dict` gave, and so
// what `--export-json` writes and the GUI is sent. Sets come out sorted.
#pragma once
#include "derive/neighbours.hpp"
#include "derive/search.hpp"
#include "derive/sections.hpp"
#include "derive/unlock.hpp"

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
Value name_list(const std::vector<Sym>& names, Arena& arena);
Value sorted_names(std::vector<Sym> names, Arena& arena);

Value as_dict(const Nested& table, Arena& arena);
Value as_dict(const OMap<Sym>& table, Arena& arena);
Value as_dict(const SourceTable& table, Arena& arena);
Value as_dict(const SourceIndex& index, Arena& arena);
Value as_dict(const SectionReport& report, Arena& arena);
Value as_dict(const BisResult& bis, Arena& arena);
Value as_dict(const TaskClassification& tasks, Arena& arena);
Value as_dict(const OtherTasks& other, Arena& arena);
Value as_dict(const Neighbour& neighbour, Arena& arena);
Value as_dict(const BranchDelta& delta, Arena& arena);
Value as_dict(const StateDelta& delta, Arena& arena);
Value as_dict(const UnlockDelta& delta, Arena& arena);
Value as_dict(const SearchHit& hit, Arena& arena);

}  // namespace chunksim
