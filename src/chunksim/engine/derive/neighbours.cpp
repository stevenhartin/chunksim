#include "derive/neighbours.hpp"

#include <algorithm>
#include <unordered_set>

#include "derive/object_links.hpp"
#include "derive/sections.hpp"
#include "model/pycompat.hpp"

namespace chunksim {
namespace {

bool limit_met(const Dict& limit, const Nested& valid) {
  for (const auto& [task, skill] : mapping(limit, "Tasks"))
    if (!skill.is_str() || !sub(valid, skill.s).contains(task)) return false;
  return true;
}

const Edge* qualifying(const SectionGraph& graph, Sym candidate, const Dict& unlocked,
                       const Nested& reachable, const Nested& valid) {
  for (const SectionGraph::Node& node : graph.sections_of(candidate))
    for (const Edge& edge : node.requirements) {
      if (edge.limit != nullptr && !limit_met(*edge.limit, valid)) break;
      const bool dashed = str(edge.ref).find('-') != std::string::npos;
      if (dashed ? section_open(reachable, edge.target_chunk, edge.target_section)
                 : unlocked.contains(edge.target_chunk))
        return &edge;
    }
  return nullptr;
}

// 1-based numbers by descending chunk id (`sortSelectedChunks`, index.js:3086-3090).
OMap<long long> assign_numbers(std::vector<Sym> chunks) {
  std::ranges::sort(chunks, [](Sym a, Sym b) { return chunk_id_less(b, a); });
  OMap<long long> out;
  for (const Sym chunk : chunks) out[chunk] = static_cast<long long>(out.size()) + 1;
  return out;
}

}  // namespace

std::vector<Neighbour> eligible_neighbours(const MapState& state, const Dict& unlocked,
                                           const Derived& current, const SectionGraph& graph) {
  const ChunkInfo& info = *state.info;
  const bool f2p = flag(*state.rules, "F2P");
  std::unordered_set<Sym> walkable;
  if (f2p)
    if (const Value* chunks = get(info.data(), "walkableChunksF2P"); chunks != nullptr && chunks->as_list())
      for (const Value& chunk : *chunks->list)
        if (chunk.is_str()) walkable.insert(chunk.s);
  OMap<Edge> found;
  const auto wanted = [&](Sym chunk) {
    return !found.contains(chunk) && (!f2p || walkable.contains(chunk));
  };
  for (const auto& [held, _] : unlocked) {
    const auto id = py::parse_int(str(held));
    if (!id) continue;
    for (const std::int64_t next : grid_neighbours(*id)) {
      const Sym candidate = find_sym(std::to_string(next));
      if (candidate == kNoSym || unlocked.contains(candidate) || !wanted(candidate)) continue;
      const Edge* edge = qualifying(graph, candidate, unlocked, current.reachable, current.challenges.valid);
      if (edge != nullptr) found[candidate] = *edge;
    }
  }
  for (const auto& [chunk, edge] : quest_jump_candidates(unlocked, current.reachable, current.challenges.valid))
    if (wanted(chunk)) found[chunk] = edge;
  for (const auto& [chunk, edge] : object_link_candidates(unlocked, info))
    if (wanted(chunk)) found[chunk] = edge;

  std::vector<Sym> order;
  for (const auto& [chunk, _] : found) order.push_back(chunk);
  std::vector<Neighbour> out;
  for (const auto& [chunk, number] : assign_numbers(std::move(order))) {
    const Edge& edge = *found.find(chunk);
    const Value* nickname = get(info.chunk(chunk), "Nickname");
    out.push_back({number, chunk,
                   nickname != nullptr && nickname->is_str() ? nickname->s : kNoSym, edge.section, edge.ref});
  }
  return out;
}

std::vector<Sym> neighbour_pool(const MapState& state, const Dict& unlocked, const Derived& current,
                                const SectionGraph& graph) {
  std::vector<Sym> out;
  for (const Neighbour& neighbour : eligible_neighbours(state, unlocked, current, graph))
    out.push_back(neighbour.chunk);
  std::ranges::sort(out, {}, [](Sym s) { return str(s); });
  return out;
}

}  // namespace chunksim
