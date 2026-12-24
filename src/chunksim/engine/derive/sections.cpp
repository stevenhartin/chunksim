#include "derive/sections.hpp"

#include <algorithm>
#include <unordered_set>

#include "model/pycompat.hpp"

namespace chunksim {
namespace {

const Value kTrue = Value::boolean(true);

bool is_false(const Dict& table, Sym key) {
  const Value* found = table.find(key);
  return found != nullptr && found->is_bool() && !found->b;
}

bool skills_met(const Dict& needed, const Nested& valid, const Dict& max_skill, const Dict& passive_skill) {
  for (const auto& [skill, level] : needed) {
    if (!level.is_num()) continue;
    const Value* cap = max_skill.find(skill);
    const Dict* tasks = valid.find(skill);
    const bool blocked = tasks == nullptr || tasks->empty() ||
                         (cap != nullptr && cap->is_num() && level.num() > cap->num());
    if (!blocked) continue;
    const Value* passive = passive_skill.find(skill);
    if (passive == nullptr || !passive->is_num() || passive->num() <= 1 || level.num() > passive->num())
      return false;
  }
  return true;
}

Sym name_of(const Dict& chunk) {
  const Value* name = get(chunk, "Name");
  return name != nullptr && name->is_str() && !str(name->s).empty() ? name->s : kNoSym;
}

bool area_connected(Sym area, const std::vector<Sym>& connectors, const Dict& chunk_ids,
                    const Nested& reachable, const ChunkInfo& info) {
  for (const Sym source : connectors) {
    if (!chunk_ids.contains(source)) continue;
    const Dict& sections = mapping(info.chunk(source), "Sections");
    if (sections.empty()) return true;
    for (const auto& [section, body] : sections) {
      if (body.as_dict() == nullptr || !section_open(reachable, source, section)) continue;
      for (const auto& [target, _] : mapping(*body.dict, "Connect"))
        if (name_of(info.chunk(target)) == area) return true;
    }
  }
  return false;
}

}  // namespace

Dict expand_chunk_areas(const Dict& chunk_ids, const Dict& manual_areas) {
  Dict out = chunk_ids;
  for (const auto& [area, enabled] : manual_areas)
    if (enabled.truthy()) out[area] = kTrue; else out.erase(area);
  return out;
}

Nested unlocked_sections(const Dict& expanded, const ChunkInfo& info, const Nested& manual_sections,
                         const SectionOptions& options) {
  Nested reachable;
  for (const auto& [chunk, manual] : manual_sections) {
    if (!expanded.contains(chunk)) continue;
    for (const auto& [section, open] : manual)
      if (open.is_true()) reachable[chunk][section] = kTrue;
  }
  // Only what is still shut is asked about again; the order within a sweep is
  // the export's either way.
  struct Pending {
    Sym chunk;
    const SectionDef* section;
  };
  std::vector<Pending> pending;
  for (const ChunkSections& chunk : info.sections()) {
    if (!expanded.contains(chunk.chunk)) continue;
    const Dict& manual = sub(manual_sections, chunk.chunk);
    for (const SectionDef& section : chunk.sections)
      if (!section.base && !section_open(reachable, chunk.chunk, section.id) && !is_false(manual, section.id))
        pending.push_back({chunk.chunk, &section});
  }
  const auto opens = [&](const SectionDef& section) {
    if (options.opt_out_water || (options.opt_out && !section.water)) return true;
    for (const SectionDef::Ref& ref : section.refs)
      if (ref.section != kNoSym ? section_open(reachable, ref.chunk, ref.section) : expanded.contains(ref.whole))
        return true;
    for (const Sym area : section.connects)
      if (expanded.contains(area) && !is_false(expanded, area)) return true;
    return options.unresolved_open && section.unresolved_only;
  };
  for (bool added = true; added;) {
    added = false;
    std::erase_if(pending, [&](const Pending& at) {
      if (!opens(*at.section)) return false;
      reachable[at.chunk][at.section->id] = kTrue;
      return added = true;
    });
  }
  return reachable;
}

OMap<std::vector<Sym>> area_connections(const Dict& chunk_ids, const ChunkInfo& info) {
  OMap<std::vector<Sym>> out;
  const auto record = [&](Sym source, const Dict& targets) {
    for (const auto& [target, _] : targets) {
      const Sym name = name_of(info.chunk(target));
      if (name == kNoSym) continue;
      std::vector<Sym>& sources = out[name];
      if (sources.empty() || sources.back() != source) sources.push_back(source);
    }
  };
  for (const auto& [chunk, _] : chunk_ids) {
    const Dict& entry = info.chunk(chunk);
    record(chunk, mapping(entry, "Connect"));
    for (const auto& [_id, section] : mapping(entry, "Sections"))
      if (section.as_dict() != nullptr) record(chunk, mapping(*section.dict, "Connect"));
  }
  return out;
}

Dict unlockable_areas(const Nested& valid, const Dict& chunk_ids, const Nested& reachable,
                      const ChunkInfo& info, const Dict& manual_areas, const Dict& max_skill,
                      const Dict& passive_skill) {
  Dict out;
  std::optional<OMap<std::vector<Sym>>> structure;
  const Sym nonskill = intern("Nonskill");
  for (const auto& [area, _] : sub(valid, nonskill)) {
    if (chunk_ids.contains(area)) continue;
    const Challenge* challenge = info.challenge(nonskill, area);
    if (challenge == nullptr || !flag(*challenge->raw, "UnlocksArea")) continue;
    if (const Value* manual = manual_areas.find(area); manual != nullptr && !manual->truthy()) continue;
    if (!structure) structure = area_connections(chunk_ids, info);
    const std::vector<Sym>* connectors = structure->find(area);
    if (connectors == nullptr) continue;
    if (!skills_met(mapping(*challenge->raw, "SkillsNeeded"), valid, max_skill, passive_skill)) continue;
    if (area_connected(area, *connectors, chunk_ids, reachable, info)) out[area] = kTrue;
  }
  return out;
}

Nested connected_sections(const Nested& valid, const Dict& chunk_ids, const Nested& reachable,
                          const ChunkInfo& info, const Dict& manual_sections) {
  Nested opened;
  const Sym nonskill = intern("Nonskill");
  for (const auto& [name, _] : sub(valid, nonskill)) {
    const Challenge* challenge = info.challenge(nonskill, name);
    if (challenge == nullptr || !flag(*challenge->raw, "ConnectsSections")) continue;
    const Value* sections = get(*challenge->raw, "Sections");
    if (sections == nullptr || sections->as_list() == nullptr || sections->list->empty()) continue;
    struct Part {
      Sym chunk, section;
    };
    std::vector<Part> parts;
    bool held = true, open = sections->list->size() == 1;
    for (const Value& entry : *sections->list) {
      if (!entry.is_str()) {
        held = false;
        break;
      }
      const std::string& text = str(entry.s);
      const std::size_t dash = text.find('-');
      const Sym chunk = intern(std::string_view(text).substr(0, dash));
      if (!chunk_ids.contains(chunk)) {
        held = false;
        break;
      }
      const Sym section =
          dash == std::string::npos ? kNoSym : intern(std::string_view(text).substr(dash + 1));
      open = open || section == kNoSym || section_open(reachable, chunk, section);
      parts.push_back({chunk, section});
    }
    if (!held || !open) continue;
    for (const Part& part : parts) {
      if (part.section == kNoSym || section_open(reachable, part.chunk, part.section)) continue;
      if (is_false(mapping(manual_sections, part.chunk), part.section)) continue;
      opened[part.chunk][part.section] = kTrue;
    }
  }
  return opened;
}

bool chunk_id_less(Sym a, Sym b) {
  const auto left = py::parse_int(str(a)), right = py::parse_int(str(b));
  if (left && right) return *left < *right;
  if (left || right) return left.has_value();
  return str(a) < str(b);
}

std::vector<SectionReport> describe_sections(const Dict& chunk_ids, const Nested& reachable,
                                             const ChunkInfo& info) {
  std::vector<Sym> chunks;
  for (const auto& [chunk, _] : chunk_ids) chunks.push_back(chunk);
  std::ranges::stable_sort(chunks, chunk_id_less);
  OMap<const ChunkSections*> declared;
  for (const ChunkSections& chunk : info.sections()) declared[chunk.chunk] = &chunk;
  const auto by_text = [](Sym a, Sym b) { return str(a) < str(b); };
  std::vector<SectionReport> out;
  const Sym zero = intern("0");
  for (const Sym chunk : chunks) {
    SectionReport& report = out.emplace_back();
    report.chunk = chunk;
    const Dict& open = sub(reachable, chunk);
    for (const auto& [section, _] : open) report.reachable.push_back(section);
    std::ranges::sort(report.reachable, by_text);
    report.reachable.insert(report.reachable.begin(), zero);
    if (const auto* found = declared.find(chunk))
      for (const SectionDef& section : (*found)->sections)
        if (!section.base && !open.contains(section.id)) report.locked.push_back(section.id);
    std::ranges::sort(report.locked, by_text);
    for (const char* key : {"Nickname", "Name"}) {
      const Value* name = get(info.chunk(chunk), key);
      if (name == nullptr || !name->is_str()) continue;
      report.name = name->s;
      break;
    }
  }
  return out;
}

}  // namespace chunksim
