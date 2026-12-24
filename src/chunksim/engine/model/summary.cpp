#include "model/summary.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

#include "model/firebase.hpp"
#include "model/pycompat.hpp"

namespace chunksim {

std::size_t Summary::active_task_total() const {
  std::size_t total = 0;
  for (const auto& [_, count] : active_tasks) total += count;
  return total;
}

Summary summarise(const Dict& payload) {
  Summary out;
  out.unlocked_chunks = mapping(mapping(payload, "chunks"), "unlocked").size();
  out.chunk_order_entries = mapping(payload, "chunkOrder").size();
  const Dict& info = mapping(payload, "chunkinfo");
  for (const auto& [category, tasks] : mapping(info, "activeTasks"))
    if (tasks.as_dict() != nullptr) out.active_tasks.emplace_back(str(category), tasks.dict->size());
  std::ranges::sort(out.active_tasks);
  const Dict& rules = mapping(payload, "rules");
  out.rules_total = rules.size();
  for (const auto& [_, value] : rules) out.rules_enabled += value.type == Value::Type::Bool && value.b;

  const Value* lock = get(info, "slayerLocked");
  if (lock == nullptr || lock->as_dict() == nullptr) return out;
  Arena arena;
  const Value* monster = get(firebase::decode_payload(*lock->dict, arena), "monster");
  const Value* level = get(*lock->dict, "level");
  if (monster == nullptr || !monster->is_str() || str(monster->s).empty() || level == nullptr) return out;
  std::optional<std::int64_t> stop;
  if (level->is_str()) stop = py::parse_int(str(level->s));
  else if (level->is_num()) stop = static_cast<std::int64_t>(level->num());
  if (stop) out.slayer_locked = {str(monster->s), *stop};
  return out;
}

std::optional<double> parse_stamp(std::string_view text) {
  std::size_t at = 0;
  const auto digits = [&](std::size_t count) -> std::optional<int> {
    if (at + count > text.size()) return std::nullopt;
    int found = 0;
    for (std::size_t i = 0; i < count; ++i) {
      const char c = text[at + i];
      if (c < '0' || c > '9') return std::nullopt;
      found = found * 10 + (c - '0');
    }
    at += count;
    return found;
  };
  const auto eat = [&](char c) { return at < text.size() && text[at] == c ? (++at, true) : false; };
  const auto year = digits(4);
  if (!year) return std::nullopt;
  const bool dashed = eat('-');
  const auto month = digits(2);
  if (!month || (dashed && !eat('-'))) return std::nullopt;
  const auto day = digits(2);
  if (!day) return std::nullopt;
  const std::chrono::year_month_day date{std::chrono::year(*year), std::chrono::month(static_cast<unsigned>(*month)),
                                         std::chrono::day(static_cast<unsigned>(*day))};
  if (!date.ok()) return std::nullopt;
  double seconds = static_cast<double>(std::chrono::sys_days(date).time_since_epoch().count()) * 86400.0;
  if (at == text.size()) return seconds;
  ++at;  // any one character may stand between the date and the time

  // `HH[:MM[:SS[.ffffff]]]`, colons or none, for the time and for its offset.
  const auto clock = [&](bool offset) -> std::optional<double> {
    const auto hour = digits(2);
    if (!hour || *hour > 23) return std::nullopt;
    double total = *hour * 3600.0;
    const auto more = [&] { return at < text.size() && (offset || (text[at] != 'Z' && text[at] != '+' && text[at] != '-')); };
    if (!more()) return total;
    const bool colons = eat(':');
    const auto minute = digits(2);
    if (!minute || *minute > 59) return std::nullopt;
    total += *minute * 60.0;
    if (!more()) return total;
    if (eat(':') != colons) return std::nullopt;
    const auto second = digits(2);
    if (!second || *second > 59) return std::nullopt;
    total += *second;
    if (at < text.size() && (text[at] == '.' || text[at] == ',')) {
      ++at;
      double unit = 0.1;
      const std::size_t start = at;
      for (; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at, unit /= 10) total += (text[at] - '0') * unit;
      if (at == start) return std::nullopt;
    }
    return total;
  };
  const auto time = clock(false);
  if (!time) return std::nullopt;
  seconds += *time;
  if (at == text.size()) return seconds;
  if (eat('Z')) return at == text.size() ? std::optional(seconds) : std::nullopt;
  const double sign = text[at] == '-' ? -1.0 : 1.0;
  ++at;
  const auto offset = clock(true);
  if (!offset || at != text.size()) return std::nullopt;
  return seconds - sign * *offset;
}

std::string stamp_of(std::int64_t microseconds) {
  using namespace std::chrono;
  const sys_time<std::chrono::microseconds> when{std::chrono::microseconds(microseconds)};
  const auto day = floor<days>(when);
  const year_month_day date{day};
  const hh_mm_ss time{when - day};
  char text[48];
  int size = std::snprintf(text, sizeof text, "%04d-%02u-%02uT%02d:%02d:%02d", static_cast<int>(date.year()),
                           static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                           static_cast<int>(time.hours().count()), static_cast<int>(time.minutes().count()),
                           static_cast<int>(time.seconds().count()));
  std::string out(text, static_cast<std::size_t>(size));
  if (const auto part = time.subseconds().count(); part != 0) {
    size = std::snprintf(text, sizeof text, ".%06d", static_cast<int>(part));
    out.append(text, static_cast<std::size_t>(size));
  }
  return out + "+00:00";
}

std::string now_stamp() {
  return stamp_of(std::chrono::floor<std::chrono::microseconds>(std::chrono::system_clock::now()).time_since_epoch().count());
}
double now_seconds() {
  return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string format_age(std::string_view stamp) {
  const auto at = parse_stamp(stamp);
  if (!at) return "unknown";
  const auto seconds = std::max<std::int64_t>(0, static_cast<std::int64_t>(now_seconds() - *at));
  if (seconds < 60) return std::to_string(seconds) + "s ago";
  if (seconds < 3600) return std::to_string(seconds / 60) + "m ago";
  if (seconds < 86400) return std::to_string(seconds / 3600) + "h ago";
  return std::to_string(seconds / 86400) + "d ago";
}

}  // namespace chunksim
