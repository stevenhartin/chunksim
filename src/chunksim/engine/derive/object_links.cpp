#include "derive/object_links.hpp"

namespace chunksim {

const std::vector<const char*>& known_object_links() {
  static const std::vector<const char*> links = {"Bounty Hunter portal"};
  return links;
}

OMap<Edge> object_link_candidates(const Dict& unlocked, const ChunkInfo& info,
                                  const std::vector<const char*>& links) {
  OMap<Edge> out;
  const Sym zero = intern("0");
  for (const char* object : links) {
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
