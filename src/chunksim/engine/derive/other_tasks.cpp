#include "derive/other_tasks.hpp"

#include <algorithm>
#include <map>
#include <unordered_set>

#include "derive/task_names.hpp"
#include "model/pycompat.hpp"

namespace chunksim {
namespace {

constexpr const char* kUngrouped = "Ungrouped";

// `re.compile(r"~\|([^|]*)\|~").search`
std::optional<std::string_view> marked_span(std::string_view text) {
  for (std::size_t at = text.find("~|"); at != std::string_view::npos; at = text.find("~|", at + 1)) {
    const std::size_t end = text.find('|', at + 2);
    if (end == std::string_view::npos) return std::nullopt;
    if (end + 1 < text.size() && text[end + 1] == '~') return text.substr(at + 2, end - at - 2);
  }
  return std::nullopt;
}

const std::string* text_field(const Challenge* c, std::string_view key) {
  const Value* found = c == nullptr ? nullptr : get(*c->raw, key);
  return found != nullptr && found->is_str() ? &str(found->s) : nullptr;
}

// Prerequisites of a finished task were finished on the way.
std::unordered_set<Sym> implied(const ChunkInfo& info, Sym category, const Dict& completed) {
  std::unordered_set<Sym> out;
  const bool diary = str(category) == "Diary";
  if (!diary && str(category) != "Quest") return out;
  std::vector<Sym> pending;
  for (const auto& [name, _] : completed) pending.push_back(name);
  while (!pending.empty()) {
    const Sym name = pending.back();
    pending.pop_back();
    const Challenge* c = info.challenge(category, name);
    if (c == nullptr || (diary && !c->has_reward_key)) continue;
    for (const auto& [task, skill] : mapping(*c->raw, "Tasks"))
      if (skill.is_str() && skill.s == category && !completed.contains(task) && out.insert(task).second)
        pending.push_back(task);
  }
  return out;
}

// Quest steps a later valid step of the same quest already passed.
std::unordered_set<Sym> superseded(const ChunkInfo& info, Sym category, const Dict& valid) {
  std::unordered_set<Sym> out;
  if (str(category) != "Quest") return out;
  std::vector<Sym> pending;
  for (const auto& [name, _] : valid) pending.push_back(name);
  while (!pending.empty()) {
    const Sym name = pending.back();
    pending.pop_back();
    const Challenge* c = info.challenge(category, name);
    const Value* quest = c == nullptr ? nullptr : get(*c->raw, "BaseQuest");
    if (quest == nullptr || quest->type == Value::Type::Null) continue;
    const auto step = [&](Sym candidate) {
      const std::string& text = str(candidate);
      const Sym found = intern(std::string_view(text).substr(0, text.find("--")));
      const Challenge* other = info.challenge(category, found);
      const Value* theirs = other == nullptr ? nullptr : get(*other->raw, "BaseQuest");
      if (theirs != nullptr && deep_equal(*theirs, *quest) && out.insert(found).second)
        pending.push_back(found);
    };
    for (const auto& [raw, skill] : mapping(*c->raw, "Tasks")) {
      if (!skill.is_str() || skill.s != category) continue;
      const std::string& text = str(raw);
      const List* members = nullptr;
      if (text.find("[+]") != std::string::npos) {
        const std::string family = py::replace_all(text.substr(0, text.find("[+]x")), "[+]", "") + "[+]";
        const Value* found = get(mapping(info.code_items(), "tasksPlus"), family);
        members = found == nullptr ? nullptr : found->as_list();
      }
      if (members == nullptr) {
        step(raw);
      } else {
        for (const Value& member : *members)
          if (member.is_str()) step(member.s);
      }
    }
  }
  return out;
}

CategoryTasks classify(const ChunkInfo& info, Sym category, const Dict& valid, const Dict& completed,
                       const Dict& checked, const Dict& backlog) {
  const std::unordered_set<Sym> by_chain = implied(info, category, completed);
  const std::unordered_set<Sym> passed = superseded(info, category, valid);
  std::vector<Sym> done;
  for (const auto& [name, _] : completed) done.push_back(name);
  std::vector<Sym> extra(by_chain.begin(), by_chain.end());
  std::ranges::sort(extra, {}, [](Sym s) { return str(s); });
  done.insert(done.end(), extra.begin(), extra.end());
  Dict ledger;
  for (const Sym name : done) ledger[name] = Value::boolean(true);

  CategoryTasks out;
  out.category = category;
  std::unordered_set<Sym> current;
  for (const auto& [name, _] : checked)
    if (ledger.contains(name) && current.insert(name).second) out.current_chunk.push_back(name);

  std::map<std::string, TaskGroup> grouped;
  const auto bucket = [&](Sym name) -> TaskGroup& {
    const std::string group = group_of(str(category), name, info.challenge(category, name));
    TaskGroup& held = grouped[group];
    held.name = group;
    return held;
  };
  for (const auto& [name, _] : valid) {
    if (passed.contains(name) || recorded(name, ledger) || recorded(name, backlog)) continue;
    bucket(name).active.push_back(name);
    ++out.active_total;
  }
  for (const Sym name : done) bucket(name).completed.push_back(name);
  out.completed_total = done.size();

  const auto sorted = [&](std::vector<Sym>& names, bool current_first) {
    struct Keyed {
      bool later;
      std::string text;
      Sym name;
    };
    std::vector<Keyed> keyed;
    for (const Sym name : names)
      keyed.push_back({current_first && !current.contains(name), task_text(name, info.challenge(category, name)), name});
    std::ranges::stable_sort(keyed, [](const Keyed& a, const Keyed& b) {
      return a.later != b.later ? b.later : a.text < b.text;
    });
    for (std::size_t i = 0; i < names.size(); ++i) names[i] = keyed[i].name;
  };
  for (auto& [_, group] : grouped) {
    sorted(group.active, false);
    sorted(group.completed, true);
    out.groups.push_back(std::move(group));
  }
  std::ranges::stable_partition(out.groups, [&](const TaskGroup& group) {
    return std::ranges::any_of(group.completed, [&](Sym name) { return current.contains(name); });
  });
  return out;
}

}  // namespace

std::string_view display_name(std::string_view category) { return category == "Extra" ? "Other" : category; }

std::string group_of(std::string_view category, Sym name, const Challenge* challenge) {
  if (category == "Diary") {
    if (const auto span = marked_span(str(name))) {
      const std::size_t hash = span->find('#');
      const std::string base(span->substr(0, hash));
      if (hash != std::string_view::npos && hash + 1 < span->size())
        return base + " - " + std::string(span->substr(hash + 1));
      if (!base.empty()) return base;
    }
    const std::string* quest = text_field(challenge, "BaseQuest");
    return quest != nullptr ? *quest : kUngrouped;
  }
  const std::string* value = text_field(challenge, category == "Extra" ? "Label" : "BaseQuest");
  return value != nullptr && !value->empty() ? *value : kUngrouped;
}

std::string task_text(Sym name, const Challenge* challenge) {
  const std::string* description = text_field(challenge, "Description");
  return description != nullptr && !description->empty() ? *description : strip_task_markup(str(name));
}

OtherTasks classify_other_tasks(const ChunkInfo& info, const Nested& valid, const Dict& completed_challenges,
                                const Dict& checked_challenges, const Dict& backlog) {
  OtherTasks out;
  for (const char* name : {"Diary", "Quest", "Extra"}) {
    const Sym category = intern(name);
    out.push_back(classify(info, category, sub(valid, category), mapping(completed_challenges, category),
                           mapping(checked_challenges, category), mapping(backlog, category)));
  }
  return out;
}

}  // namespace chunksim
