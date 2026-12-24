#include "model/edits.hpp"

#include "model/firebase.hpp"

namespace chunksim {

const Dict& apply_ticks(const Dict& payload, const Ticks& ticked, Arena& arena) {
  Dict* result = arena.dict();
  *result = payload;
  if (ticked.empty()) return *result;
  Dict *chunkinfo = arena.dict(), *completed = arena.dict();
  *chunkinfo = mapping(payload, "chunkinfo");
  for (const auto& [category, names] : mapping(*chunkinfo, "completedChallenges"))
    if (names.as_dict() != nullptr) (*completed)[category] = names;
  for (const auto& [category, names] : ticked) {
    Dict* entries = arena.dict();
    *entries = mapping(*completed, category);
    for (const Sym name : names) (*entries)[intern(firebase::encode_key(str(name)))] = Value::boolean(true);
    (*completed)[category] = Value::of(entries);
  }
  (*chunkinfo)[intern("completedChallenges")] = Value::of(completed);
  (*result)[intern("chunkinfo")] = Value::of(chunkinfo);
  return *result;
}

}  // namespace chunksim
