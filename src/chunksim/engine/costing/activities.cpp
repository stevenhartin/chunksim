#include "costing/activities.hpp"

#include <algorithm>

namespace chunksim::costing {

int level_in(const SkillLevels& levels, std::string_view skill, int otherwise) {
  const int* found = levels.find(intern(skill));
  return found == nullptr ? otherwise : *found;
}
bool offered(const Nested& valid, std::string_view skill, std::string_view task) {
  return sub(valid, intern(skill)).contains(intern(task));
}
std::vector<const Challenge*> known_tasks(const ChunkInfo& info, const Nested& valid, std::string_view skill) {
  std::vector<const Challenge*> out;
  const Sym at = intern(skill);
  for (const auto& [task, _] : sub(valid, at))
    if (const Challenge* challenge = info.challenge(at, task)) out.push_back(challenge);
  return out;
}
std::vector<const Challenge*> primary_tasks(const ChunkInfo& info, const Nested& valid, std::string_view skill) {
  std::vector<const Challenge*> out = known_tasks(info, valid, skill);
  std::erase_if(out, [](const Challenge* c) { return !c->primary; });
  std::ranges::sort(out, {}, [](const Challenge* c) -> const std::string& { return str(c->name); });
  return out;
}
std::vector<Sym> names_in(const Challenge& challenge, std::string_view field) {
  std::vector<Sym> out;
  if (const Value* found = get(*challenge.raw, field); found != nullptr && found->as_list() != nullptr)
    for (const Value& name : *found->list)
      if (name.is_str()) out.push_back(name.s);
  return out;
}
std::string marked(std::string_view task) {
  const std::size_t open = task.find("~|"), close = task.rfind("|~");
  if (open == std::string_view::npos || close == std::string_view::npos || close < open + 2) return std::string(task);
  const std::string_view inner = task.substr(open + 2, close - open - 2);
  return std::string(inner.empty() ? task : inner);
}
double success_at(int level, Ends curve) { return success_chance(level, curve.low, curve.high); }

void Offers::add(std::string_view skill, std::string_view method, double rate, std::optional<int> level, Sym match,
                 std::string_view task) {
  std::string knob;
  if (!task.empty()) knob = "training/" + std::string(task) + "/" + std::string(skill);
  found[intern(skill)].push_back({intern(method), rate, level, match, std::move(knob)});
}
void append(Methods& into, Methods more) {
  for (auto& [skill, methods] : more) {
    std::vector<ComputedMethod>& held = into[skill];
    held.insert(held.end(), std::make_move_iterator(methods.begin()), std::make_move_iterator(methods.end()));
  }
}

}  // namespace chunksim::costing
