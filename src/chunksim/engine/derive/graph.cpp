#include "derive/graph.hpp"

namespace chunksim {
namespace {

// How a ref names a section: `4139` for section `0`, `4651-1` for any other.
std::string section_suffix(Sym section) { return str(section) == "0" ? "" : "-" + str(section); }
// `sectionsLimits` keys an edge by both its ends, as text.
std::string limit_key(Sym chunk, Sym section, std::string_view ref) {
  return str(chunk) + section_suffix(section) + " to " + std::string(ref);
}

}  // namespace

SectionGraph::SectionGraph(const ChunkInfo& info) {
  const Dict& limits = mapping(info.data(), "sectionsLimits");
  const Sym zero = intern("0");
  for (const ChunkSections& chunk : info.sections()) {
    std::vector<Node>& nodes = chunks_[chunk.chunk];
    for (const SectionDef& section : chunk.sections) {
      Node& node = nodes.emplace_back();
      node.section = section.id;
      for (const SectionDef::Ref& ref : section.refs) {
        if (str(ref.whole) == "???") {
          node.unresolved = true;
          continue;
        }
        const bool dashed = ref.section != kNoSym;
        Edge edge{chunk.chunk, section.id, dashed ? ref.chunk : ref.whole, dashed ? ref.section : zero, ref.whole};
        if (const Value* limit = get(limits, limit_key(chunk.chunk, section.id, str(ref.whole)))) edge.limit = limit->as_dict();
        dependents_[edge.target_chunk][edge.target_section].push_back(
            {chunk.chunk, section.id, static_cast<std::uint16_t>(node.requirements.size())});
        node.requirements.push_back(edge);
      }
    }
  }
}

const std::vector<SectionGraph::Node>& SectionGraph::sections_of(Sym chunk) const {
  static const std::vector<Node> none;
  const auto* found = chunks_.find(chunk);
  return found == nullptr ? none : *found;
}
const std::vector<SectionGraph::Dependent>& SectionGraph::dependents(Sym chunk, Sym section) const {
  static const std::vector<Dependent> none;
  const auto* by_section = dependents_.find(chunk);
  const auto* found = by_section == nullptr ? nullptr : by_section->find(section);
  return found == nullptr ? none : *found;
}

}  // namespace chunksim
