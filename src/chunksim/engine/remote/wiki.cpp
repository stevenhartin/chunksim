// Parse the handful of OSRS wiki structures the estimator needs.
//
// Pure: no network (that is `api.py`) and no disk (that is `cache.py`), so every
// case here is testable on a fixture string. What it reads, and why each one:
//
// - `{{Quest details |length = Medium}}` - the only place quest length exists.
//   Note **`Quest details`, not `Infobox Quest`**: the infobox holds the name,
//   number, release and developer, and carries no length at all. Checked
//   against the live pages, because assuming the infobox is where it lives
//   parses cleanly and returns `None` for every quest in the game.
//   `Quests/List` renders a Length column but holds no data either: it is a DPL
//   query, and the values come from each quest's own `Quest details`.
// - `{{Mmgtable |kph = 27 |Experience1 = Thieving |Experience1num = 422.8}}` -
//   the money-making guides. One template serves two unrelated needs: `kph` is
//   kills per hour for a boss drop, and `Experience{N}num * kph` is XP per hour
//   for a training method.
// - `<Master>/Slayer assignments` table rows - assignment quantities
//   (`130-200`). The export already has the *weights* (`slayerMasterTasks`), so
//   this is only wanted for the amount; the master's own page does not carry the
//   table, its `/Slayer assignments` subpage does.
// - `{{Infobox Monster |slayxp = 150}}` - slayer XP per kill, as a cross-check
//   on the third-party sheet `slayer.py` reads.
// - **`MediaWiki:Kartographer-map-version`** - the current map-tile render, as
//   one bare string. Barely a parse, and it is here anyway because the check it
//   does is the point: see `map_tile_version`.
//
// **Comments are stripped first, and that is not defensive.** Gargoyle's infobox
// reads `slayxp = 105<!-- before changing this, remember that the morytania
// diary gives bonus experience -->`; a parse that takes the value verbatim gets
// nonsense, and one that takes the leading digits gets it right by luck rather
// than by rule.
//
// **Parameter splitting is brace- and bracket-aware.** A `|` inside a nested
// `{{SCP|Quest}}` or `[[Slayer task/X|Y]]` is part of the value, not a
// separator, and infobox values contain both constantly. Values are returned
// raw and uninterpreted: mapping `Medium` onto a number of hours is
// `heuristics.py`'s job, because that mapping is a guess a user may correct and
// this is a transcription that they may not.
//
// Assignment rows are matched **by pattern, not by column position** - the task
// link, the first range, and the `{{+=|weight|N}}` call are each found wherever
// they sit in the row. A wikitable's column order is not a contract, and these
// tables carry optional columns (extended amounts, alternatives) that come and
// go per master.
#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

#include <algorithm>

namespace chunksim::wiki {
namespace {
using text::Fields, text::Match, text::Regex;

// `[[General Graardor]]` / `[[Foo|bar]]` -> the visible text. Guide titles
// are written `Killing [[General Graardor]]`, and the join wants the words.
const Regex& link() {
  static const Regex pattern("\\[\\[(?:[^|\\]]*\\|)?([^\\]]*)\\]\\]");
  return pattern;
}

// Arithmetic as a guide writes it: `+ - * /`, signs and brackets over plain numbers. Anything else
// that Python would read - `**`, `//`, a call, an empty bracket - is not a figure and has no value.
//
// The AST nodes `parse_amount` will evaluate. Anything else - a name, a call,
// an attribute - is prose that happens to contain digits, and is refused.
class Sum {
 public:
  explicit Sum(std::string_view text) : text_(text) {}
  std::optional<double> value() {
    const auto out = added();
    space();
    return broken_ || at_ != text_.size() ? std::nullopt : out;
  }

 private:
  using Maybe = std::optional<double>;
  void space() {
    while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t')) ++at_;
  }
  bool take(char what) {
    space();
    if (at_ >= text_.size() || text_[at_] != what) return false;
    ++at_;
    return true;
  }
  Maybe added() {
    Maybe left = multiplied();
    while (!broken_) {
      const bool plus = take('+');
      if (!plus && !take('-')) break;
      const Maybe right = multiplied();
      left = left && right ? Maybe(plus ? *left + *right : *left - *right) : std::nullopt;
    }
    return left;
  }
  Maybe multiplied() {
    Maybe left = signed_value();
    while (!broken_) {
      const bool times = take('*');
      if (!times && !take('/')) break;
      const Maybe right = signed_value();
      left = !left || !right || (!times && *right == 0) ? std::nullopt : Maybe(times ? *left * *right : *left / *right);
    }
    return left;
  }
  Maybe signed_value() {
    if (take('+')) return signed_value();
    if (take('-')) {
      const Maybe value = signed_value();
      return value ? Maybe(-*value) : value;
    }
    if (take('(')) {
      const Maybe value = added();
      broken_ |= !take(')');
      return value;
    }
    const std::size_t start = at_;
    while (at_ < text_.size() && ((text_[at_] >= '0' && text_[at_] <= '9') || text_[at_] == '.')) ++at_;
    const std::string_view word = text_.substr(start, at_ - start);
    const Maybe value = py::parse_float(word);
    // `007` is not a number to Python, though `007.5` and `00` are.
    const bool padded = word.size() > 1 && word[0] == '0' && !word.contains('.') && word.find_first_not_of('0') != std::string_view::npos;
    broken_ |= !value || padded;
    return value;
  }
  std::string_view text_;
  std::size_t at_ = 0;
  bool broken_ = false;
};

// `{{formatnum:{{#expr:67*10 round 0}}}}` -> `67*10`. Wrappers only.
//
// **A guide writes its arithmetic either way** - the law rune guide says
// `54*9.5` and the death rune one says `{{#expr:67*10}}` - and reading the
// second as prose took its first number, 67, where the sum is 670. That is a
// factor of ten on a whole climb, arriving as a plausible rate.
//
// Unwrapping is all this does: a body that is itself a template
// (`{{#expr:{{GEP|Blood essence}}}}`) still holds `{{` afterwards and is
// refused by the caller, because a live price is not something to guess at.
//
// `{{#expr: ... }}`, MediaWiki's arithmetic parser function, and
// `{{formatnum: ... }}`, which only puts separators in what it wraps. Both
// anchored whole, so a value that merely *contains* one is left for the
// template check, and both stripped repeatedly because the wiki nests them
// (`{{formatnum:{{#expr:(3050 + 1050) round 0}}}}`).
//
// MediaWiki's `round` *operator*, which Python's grammar has no equivalent
// of: `a round 0` rounds `a` to that many places. Always trailing in the
// values here, and dropping it costs less than a unit on figures in the tens
// of thousands - where keeping it would mean refusing the value outright.
std::string unwrapped(std::string value) {
  static const Regex call("^\\{\\{\\s*(?:#expr|formatnum):\\s*(.*?)\\s*\\}\\}$", text::kDotAll), round("\\s+round\\s+\\d+\\s*$");
  while (const auto found = call.match(value)) value = std::string((*found)[1]);
  return round.sub(value, "");
}

// The text between `{{Template` and its matching `}}`.
//
// Matched case-insensitively on the first character and with `_`/space
// treated alike, since MediaWiki normalises both and pages use either.
std::optional<std::string_view> template_body(std::string_view text, std::string_view name) {
  std::string words;
  for (const std::string_view word : text::split(name, " ")) (words += words.empty() ? "" : "[ _]") += text::escape(word);
  const auto found = Regex("\\{\\{\\s*" + words + "\\s*(?=[|}\\n])", text::kIgnoreCase).search(text);
  if (!found) return std::nullopt;
  std::size_t depth = 1, at = found->end();
  while (at < text.size()) {
    const std::string_view pair = text.substr(at, 2);
    if (pair == "{{") {
      ++depth;
      at += 2;
    } else if (pair == "}}") {
      if (--depth == 0) return text.substr(found->end(), at - found->end());
      at += 2;
    } else {
      ++at;
    }
  }
  return text.substr(found->end());
}

// Split a template body on its *top-level* `|` separators only.
std::vector<std::string_view> split_params(std::string_view body) {
  std::vector<std::string_view> parts;
  std::size_t start = 0, at = 0;
  int depth = 0;
  while (at < body.size()) {
    const std::string_view pair = body.substr(at, 2);
    if (pair == "{{" || pair == "[[") {
      ++depth;
      at += 2;
    } else if (pair == "}}" || pair == "]]") {
      --depth;
      at += 2;
    } else if (body[at] == '|' && depth <= 0) {
      parts.push_back(body.substr(start, at - start));
      start = ++at;
    } else {
      ++at;
    }
  }
  parts.push_back(body.substr(start));
  return parts;
}

// The task an assignment row is for, however the row spells it.
//
// Four masters route through `[[Slayer task/Abyssal demons|...]]`; the other
// six link the monster directly and put the plural outside the link, as
// `[[Abyssal demon]]s`. Only the first shape was handled, so Krystilia,
// Vannaka, Chaeldar, Konar, Spria and Mortimer parsed to nothing at all -
// which read downstream as "you cannot reach these tasks" rather than "no
// data was collected for them".
//
// The export keys on the plural, so the trailing text is part of the name.
//
// `[[Slayer task/Aberrant spectres|Aberrant Spectres]]` -> the target, which
// is the canonical task name; the display half is inconsistently capitalised.
//
// Any link plus whatever word characters trail it, because half the masters'
// tables write the task as `[[Abyssal demon]]s` - the plural lives *outside*
// the link, and the export keys on the plural.
std::optional<std::string> row_task(std::string_view block) {
  static const Regex canonical("\\[\\[Slayer task/([^|\\]]+)"), any("\\[\\[([^\\]|]+)(?:\\|([^\\]]+))?\\]\\](\\w*)");
  if (const auto found = canonical.search(block)) return std::string(py::strip((*found)[1]));
  const auto found = any.search(block);
  if (!found || text::is_file((*found)[1])) return std::nullopt;
  return std::string(py::strip((*found)[found->has(2) ? 2 : 1])) + std::string((*found)[3]);
}

}  // namespace

bool MmgRates::counts_kills() const { return kph_name.empty() || py::lower(py::strip(kph_name)) == "kills per hour"; }

// Drop `<!-- ... -->` spans. Run before reading any value.
//
// `<!-- ... -->`, including the multi-line ones real infoboxes carry.
std::string strip_comments(std::string_view text) {
  static const Regex comment("<!--.*?-->", text::kDotAll);
  return comment.sub(text, "");
}
// Replace `[[target|display]]` and `[[target]]` with their visible text.
std::string strip_links(std::string_view text) {
  return link().sub_with(text, [](const Match& found) { return found[1]; });
}
// The first number in `raw`, or `None` if it holds none.
//
// Tolerant on purpose: wiki values arrive with thousands separators, units,
// references and stray markup around the figure that matters.
//
// The first number in a value, commas allowed (`1,200`), decimals kept
// (`422.8`). Anchored nowhere, so it survives trailing markup.
// A number as the wiki writes one. **The leading dot is not optional to
// support**: `Experience1num = .5273*20 + .4727*30` is real, and a pattern
// demanding a leading digit matched `5273` there - ten thousand times the
// intended 0.5273, which reached the estimate as a Fishing rate of
// 2,604,862 xp/hr.
std::optional<double> parse_number(std::string_view raw) {
  static const Regex pattern("-?(?:\\d[\\d,]*(?:\\.\\d+)?|\\.\\d+)");
  const auto found = pattern.search(raw);
  return found ? text::grouped((*found)[0]) : std::nullopt;
}
// Evaluate a checked arithmetic node, or `None` if it is not one.
std::optional<double> evaluate(std::string_view expression) { return Sum(expression).value(); }

// A wiki numeric field, which is sometimes a sum rather than a number.
//
// **`Experience1num` is written as arithmetic when a method yields a mix.**
// `Catching sardines & herring` gives `.5273*20 + .4727*30` - 53% of catches
// at 20 xp and 47% at 30, so 24.7 xp a catch. Reading the first number out
// of that gets 0.5273 at best and, before `_NUMBER_RE` learned about leading
// dots, 5273.
//
// Evaluated through `ast` with the node types checked rather than with
// `eval`, and only when the whole value is arithmetic: anything carrying a
// letter is prose and falls back to `parse_number`, which takes the first
// figure as before.
std::optional<double> parse_amount(std::string_view raw) {
  const std::string stripped = unwrapped(std::string(py::strip(strip_links(raw))));
  if (stripped.contains("{{")) return std::nullopt;
  if (!stripped.empty() && stripped.find_first_not_of("0123456789.+-*/() \t") == std::string::npos) return evaluate(stripped);
  return parse_number(stripped);
}

// Named parameters of the first `{{template}}` in `text`.
//
// Positional parameters are skipped - nothing here wants them. A repeated
// name keeps the *first*, matching MediaWiki, where a later duplicate is
// ignored rather than overriding.
Fields template_params(std::string_view text, std::string_view name) {
  const std::string clean = strip_comments(text);
  Fields params;
  const auto body = template_body(clean, name);
  if (!body) return params;
  for (const std::string_view part : split_params(*body))
    if (const auto pair = text::partition(part, '='))
      if (std::string key = py::lower(py::strip(pair->first)); !key.empty()) params.try_emplace(std::move(key), py::strip(pair->second));
  return params;
}
// A quest's `length` as written (`Medium`, `Short – Medium`), or `None`.
//
// From `{{Quest details}}`. `{{Infobox Quest}}` is the obvious guess and the
// wrong one - it has no `length` parameter, so reading it returns `None` for
// every quest without ever looking like a failure.
std::string quest_length(std::string_view text) { return text::field(template_params(text, "Quest details"), "length"); }
// A quest's `difficulty` (`Novice`, `Experienced`, ...), or `None`.
//
// Alongside `length` in `{{Quest details}}`. Not used for the estimate -
// length is what maps to hours - but recorded in the config, since it is the
// obvious second signal to reach for when a length looks wrong by hand.
std::string quest_difficulty(std::string_view text) { return text::field(template_params(text, "Quest details"), "difficulty"); }
// A monster's slayer XP per kill (`slayxp`), or `None`.
//
// Note the parameter is `slayxp`, not `slayerxp` - the longer spelling
// appears nowhere and looking for it finds nothing on every page.
std::optional<double> monster_slayer_xp(std::string_view text) { return parse_number(text::field(template_params(text, "Infobox Monster"), "slayxp")); }

// One money-making guide's `kph` and per-unit XP, or `None` if absent.
//
// `Experience{N}`/`Experience{N}num` are paired by index; a skill named
// with no number (or the reverse) is dropped rather than half-recorded.
std::optional<MmgRates> mmg_rates(std::string_view text) {
  // `{{SCP|Ranged|75+}}` -> `("Ranged", "75+")`. `SCP` is the wiki's
  // skill-clickpic template, and a guide's `|Skill =` bullets are built from
  // nothing else - see `skill_levels_from`.
  static const Regex level("\\{\\{\\s*SCP\\s*\\|\\s*([A-Za-z]+)\\s*\\|\\s*(\\d+)\\+?");
  const Fields params = template_params(text, "Mmgtable");
  if (params.empty()) return std::nullopt;
  const auto param = [&](std::string_view key) { return text::field(params, key); };
  MmgRates out;
  out.activity = py::strip(strip_links(param("activity")));
  out.kph = parse_amount(param("kph"));
  out.kph_name = param("kph name");
  for (int at = 1; at < 9; ++at) {
    const std::string key = "experience" + std::to_string(at), skill = param(key);
    const auto amount = parse_amount(param(key + "num"));
    if (skill.empty() || !amount) continue;
    out.experience[intern(skill)] = *amount;
    const std::string hourly = py::lower(param(key + "isph"));
    if (hourly == "y" || hourly == "yes" || hourly == "true" || hourly == "1") out.per_hour.insert(intern(skill));
  }
  // `{skill: level}` from a guide's `|Skill =` field.
  //
  // **The highest level named per skill wins**, on the rare guide that states
  // a skill twice at different tiers - a `required` row and a higher
  // `recommended` one both name Slayer, say, and the recommended figure is
  // what the guide's own `kph` actually assumes.
  const std::string levels = param("skill"), items = param("item");
  for (const Match& found : level.all(levels)) {
    const int value = static_cast<int>(text::must(found[2]));
    const Sym skill = intern(found[1]);
    if (const int* held = out.skill_levels.find(skill); value > (held == nullptr ? 0 : *held)) out.skill_levels[skill] = value;
  }
  for (const Match& found : link().all(items))
    if (std::string name(py::strip(found[1])); !name.empty() && !py::lower(name).starts_with("file:") && !std::ranges::contains(out.gear_links, name))
      out.gear_links.push_back(std::move(name));
  for (int at = 1; at < 21; ++at)
    if (std::string name(py::strip(strip_links(param("input" + std::to_string(at))))); !name.empty()) out.inputs.push_back(std::move(name));
  return out;
}

// `(superior, the normal monster it replaces)` from the wiki's table.
//
// Each row is `|[[Crawling Hand|Crawling hand]]` followed by
// `|[[Crushing hand]]`, so the *first two* links in a row are the pair, in
// that order. Read positionally within the row because the table's other
// columns (combat level, hitpoints, unique-drop odds, slayer XP) are plain
// numbers and templates that carry no links to confuse them.
std::vector<std::pair<std::string, std::string>> superior_pairs(std::string_view text) {
  static const Regex target("\\[\\[([^\\]|]+)");
  std::vector<std::pair<std::string, std::string>> pairs;
  const std::string clean = strip_comments(text);
  for (const std::string_view block : text::split(clean, "|-")) {
    std::vector<std::string> targets;
    for (const Match& found : target.all(block))
      if (!py::lower(found[1]).starts_with("file:")) targets.emplace_back(py::strip(found[1]));
    if (link().all(block).size() < 2 || targets.size() < 2) continue;
    if (!targets[0].empty() && !targets[1].empty() && targets[0] != targets[1]) pairs.emplace_back(targets[1], targets[0]);
  }
  return pairs;
}

// Every assignment row on a `<Master>/Slayer assignments` page.
//
// One row is one `|-`-separated block; within it the task link, the first
// quantity range and the weight template are found by pattern. A block
// missing any of the three is skipped - the tables carry header and note
// rows that match none of them.
std::vector<Assignment> slayer_assignments(std::string_view text) {
  // `{{+=|weight|7|echo=2}}` - the wiki's running-total template, whose second
  // positional argument is the assignment weight.
  //
  // `130-200`, `35-45`. Hyphen or en-dash, either spaced or not.
  static const Regex weighed("\\{\\{\\s*\\+=\\s*\\|\\s*weight\\s*\\|\\s*(\\d+)"), range("(\\d[\\d,]*)\\s*[-–]\\s*(\\d[\\d,]*)");
  std::vector<Assignment> out;
  const std::string clean = strip_comments(text);
  for (const std::string_view block : text::split(clean, "|-")) {
    const auto weight = weighed.search(block), amount = range.search(block);
    const auto task = row_task(block);
    if (!task || !weight || !amount) continue;
    const int low = static_cast<int>(text::must((*amount)[1])), high = static_cast<int>(text::must((*amount)[2]));
    out.push_back({*task, static_cast<int>(text::must((*weight)[1])), std::min(low, high), std::max(low, high)});
  }
  return out;
}

// The map-tile render named by `MAP_VERSION_PAGE`, if it names one.
//
// **The value is one bare string, so this is a check rather than a parse -
// and the check is the reason it exists.** `?action=raw` on a page that has
// been deleted, renamed or protected does not fail; it answers with an error
// document, and interpolating *that* into a tile URL produces a request for
// something enormous and nonsensical rather than a visible failure.
//
// Deliberately **not** guessed at from today's date, either: the suffix is a
// letter that increments within a day, so a constructed version is wrong more
// often than not and a wrong one 404s silently into a blank map.
//
// Returns `None` rather than raising, because what to do about it is the
// caller's call - fall back to the version it cached last time, or say the
// map is unavailable - and not this function's.
std::optional<std::string> map_tile_version(std::string_view raw) {
  // `2026-07-29_a`. A date and a letter that increments within the day - which
  // is exactly why a version is never *constructed* from today's date.
  //
  // The MediaWiki message naming the current map-tile render. Kartographer
  // reads this one itself (`mw.message('kartographer-map-version')`), so it is
  // the published answer rather than something inferred.
  static const Regex version("\\A\\d{4}-\\d{2}-\\d{2}_[0-9a-z]+\\z");
  const std::string candidate(py::strip(raw));
  return version.match(candidate) ? std::optional(candidate) : std::nullopt;
}

}  // namespace chunksim::wiki
