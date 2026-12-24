#include "derive/object_links.hpp"

namespace chunksim {

OMap<Edge> object_link_candidates(const Dict& unlocked, const ChunkInfo& info) {
  // Every `Object` that physically links the walkable chunks carrying it.
  constexpr const char* kKnown[] = {"Bounty Hunter portal"};
  OMap<Edge> out;
  const Sym zero = intern("0");
  for (const char* object : kKnown) {
    std::vector<Sym> members;
    for (const auto& [chunk, _] : mapping(info.data(), "sections"))
      if (get(mapping(info.chunk(chunk), "Object"), object) != nullptr) members.push_back(chunk);
    Sym source = kNoSym;
    for (const Sym member : members)
      if (source == kNoSym && unlocked.contains(member)) source = member;
    if (source == kNoSym) continue;
    for (const Sym member : members)
      if (!unlocked.contains(member) && !out.contains(member))
        out[member] = {member, zero, source, zero, intern(std::string("object link: ") + object)};
  }
  return out;
}

}  // namespace chunksim
