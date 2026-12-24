// Reading a wikitable, which is harder than it looks.
//
// **Shared because two modules parse tables from the same wiki and one splitter
// is the whole difficulty.** Wikitext separates cells with a newline `|` or an
// inline `||`, and both appear inside templates - `{{Coins|{{GEP|Amylase
// crystal|10*13.8}}}}` has four `|` and none of them is a cell break. A naive
// `split("|")` reads a level out of half a template and looks like it worked, so
// the depth counter here is the difference between a rate and a plausible number.
//
// Nothing about any particular skill lives here; `remote/skill_tables.py` and
// `remote/combat.py` own what their tables *mean*.
#include <algorithm>

#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::wikitable {
using text::Regex;

// A table row's cells, respecting `{{...}}` and `[[...]]` nesting.
//
// Wikitext separates cells with a newline `|` or an inline `||`, and both
// appear inside templates (`{{Coins|{{GEP|Amylase crystal|10*13.8}}}}`) where
// they mean nothing of the sort. A depth counter is the difference between
// reading a level and reading half a template.
std::vector<std::string> split_cells(std::string_view row) {
  std::vector<std::string> cells;
  std::size_t depth = 0, start = 0, at = 0;
  const auto close = [&] { cells.emplace_back(py::strip(row.substr(start, at - start))); };
  while (at < row.size()) {
    const std::string_view pair = row.substr(at, 2);
    if (pair == "{{" || pair == "[[") {
      ++depth;
      at += 2;
    } else if (pair == "}}" || pair == "]]") {
      depth -= depth > 0;
      at += 2;
    } else if (depth == 0 && (pair == "||" || pair == "\n|")) {
      close();
      start = at += 2;
    } else {
      ++at;
    }
  }
  close();
  return cells;
}

// Every `{| ... |}` block in `text`, outermost only.
std::vector<std::string_view> tables(std::string_view text) {
  static const Regex bracket("\\{\\||\\|\\}");
  std::vector<std::string_view> out;
  std::size_t depth = 0, start = 0;
  for (const text::Match& found : bracket.all(text)) {
    if (found[0] == "{|") {
      if (depth++ == 0) start = found.start();
    } else if (depth > 0 && --depth == 0) {
      out.push_back(text.substr(start, found.end() - start));
    }
  }
  return out;
}

// Every table whose header cells mention all of `needles`, in page order.
//
// **Header lines, not "everything before the first row separator".** A table
// may open with `|-` and put its `!` lines after it - the sawmill's fee table
// does - and looking only at the text before that separator finds nothing but
// the `{| class="wikitable"` line.
//
// **All of them, because "the first" has been wrong twice.** `remote/
// gathering.chart_for` was written after taking `charts[0]` priced two NPCs
// off a chart about a different method, and `skill_tables.shortcut_pages`
// after taking the first table left the `Shortcuts` page's whole second
// table - twenty obstacles, headed `Obstacle` rather than `Shortcut` -
// unread. A caller that really does want one takes `table_with`.
//
// **Case-insensitively, because a header is prose somebody typed.**
// `skill_tables.parse_mark_rate` asked for `Marks of grace` where the
// rooftop table writes `{{plink|Mark of Grace|txt=Marks of Grace}}`, so it
// matched nothing and returned `None` - and a `None` currency rate is not an
// error anywhere: it leaves `heuristics.DEFAULT_CURRENCY_PER_HOUR`'s figure
// standing while the docstring beside it claims the scrape overwrote it.
// Folding can only widen a match, and the whole blob was regenerated across
// the change to check that it widens nothing else.
std::vector<std::string_view> tables_with(std::string_view text, std::initializer_list<std::string_view> needles) {
  std::vector<std::string_view> out;
  for (const std::string_view table : tables(text)) {
    std::string head;
    for (const std::string_view line : text::splitlines(table))
      if (text::lstrip(line).starts_with('!')) (head += head.empty() ? "" : "\n") += line;
    head = py::lower(head);
    if (std::ranges::all_of(needles, [&](std::string_view needle) { return head.contains(py::lower(needle)); })) out.push_back(table);
  }
  return out;
}
// The first table whose header cells mention all of `needles`.
//
// See `tables_with` for when the first is not the one you want.
std::string_view table_with(std::string_view text, std::initializer_list<std::string_view> needles) {
  const auto found = tables_with(text, needles);
  return found.empty() ? std::string_view{} : found.front();
}

// Data rows of `table`, header skipped, as cell lists.
std::vector<Cells> rows(std::string_view table) {
  std::vector<Cells> out;
  const auto chunks = text::split(table, "\n|-");
  for (std::size_t at = 1; at < chunks.size(); ++at) {
    Cells cells = split_cells(chunks[at].substr(0, chunks[at].find("\n|}")));
    std::erase_if(cells, [](const std::string& cell) { return cell.empty(); });
    if (!cells.empty()) out.push_back(std::move(cells));
  }
  return out;
}
bool is_header(const Cells& cells) { return !cells.empty() && text::lstrip(cells[0]).starts_with('!'); }

std::size_t common_width(const std::vector<Cells>& body) {
  std::size_t best = 0, seen = 0;
  for (const Cells& cells : body) {
    const auto count = static_cast<std::size_t>(std::ranges::count(body, cells.size(), &Cells::size));
    if (count > seen) best = cells.size(), seen = count;
  }
  return best;
}

std::optional<double> number(std::string_view cell) {
  static const Regex leading("^\\s*([\\d,]+(?:\\.\\d+)?)");
  const std::string clean = py::replace_all(cell, "&nbsp;", " ");
  const auto found = leading.match(py::strip(clean));
  if (!found) return std::nullopt;
  return text::must((*found)[1]);
}

// Every joinable name a cell offers, in order, deduplicated.
//
// **Targets, not display text**, because `[[Rocks (Corsair Cove)|Rocks]]`
// renders as "Rocks" and joins as nothing - the export names the
// disambiguated object. But `{{plinkt|Warrior (Thieving)|txt=Warrior}}`
// needs the *other* half too: the page is disambiguated where the export's
// NPC is not, so both spellings are offered and the caller keeps whichever
// joins.
//
// All of them rather than the first, because one cell can name two things -
// `{{plinkt|Man}}/[[Woman]]` is two NPCs on one row, and taking either alone
// silently loses a level-1 training method.
std::vector<std::string> names_in(std::string_view cell) {
  static const Regex patterns[] = {Regex("\\{\\{(?:plink|chatl)[a-z]*\\|([^|}]+)"), Regex("\\|txt=([^|}]+)"), Regex("\\[\\[([^\\]|#]+)")};
  std::vector<std::string> out;
  for (const Regex& pattern : patterns)
    for (const text::Match& found : pattern.all(cell))
      if (std::string name(py::strip(found[1])); !name.empty() && !text::is_file(name) && !std::ranges::contains(out, name)) out.push_back(std::move(name));
  return out;
}
// The first joinable name in a cell, or `""`.
std::string name_in(std::string_view cell) {
  auto names = names_in(cell);
  return names.empty() ? std::string() : std::move(names.front());
}

// The table's column labels, one entry per *column*, `colspan` expanded.
//
// **Positional indexing does not survive two pages.** The standard spellbook
// writes Spell, Level, Runes, XP, Max hit; Ancient Magicks writes Icon,
// Mobile, Spell, Level, Runes, Coins, XP, Max hit. Reading "the second
// number" gets a level from one and a coin price from the other, and both
// look like plausible numbers. So a caller asks for the column it wants by
// name and gets its index.
//
// Labels are lowercased and stripped of markup, and a `colspan=N` header
// yields the same label N times so that the indices line up with what
// `rows` returns.
std::vector<std::string> header_columns(std::string_view table, std::optional<std::size_t> width) {
  static const Regex colspan("colspan\\s*=\\s*\\\"?(\\d+)"), markup("\\{\\{[^}]*\\}\\}|\\[\\[|\\]\\]|<[^>]*>|<ref.*"), other("[^a-z0-9 ]+");
  std::vector<std::string> labels;
  for (const std::string_view line : text::splitlines(table)) {
    const std::string_view stripped = py::strip(line);
    if (!stripped.starts_with('!')) continue;
    for (const std::string_view cell : text::split(text::lstrip(stripped, '!'), "!!")) {
      const auto span = colspan.search(cell);
      const std::size_t bar = cell.rfind('|');
      const std::string label = other.sub(py::lower(markup.sub(bar == std::string_view::npos ? cell : cell.substr(bar + 1), " ")), " ");
      labels.insert(labels.end(), span ? static_cast<std::size_t>(text::must((*span)[1])) : 1, std::string(py::strip(label)));
    }
  }
  if (!width || labels.size() == *width) return labels;
  // A header spanning several rows repeats its neighbours; collapsed, it may be the body's width.
  std::vector<std::string> collapsed = labels;
  collapsed.erase(std::ranges::unique(collapsed).begin(), collapsed.end());
  return collapsed.size() == *width ? collapsed : labels;
}
// The index of the first column whose label contains any of `needles`.
//
// Pass `width` - the number of cells the data rows actually have - so a
// `colspan` that does not match the body can be resolved against it.
std::optional<std::size_t> column_index(std::string_view table, std::initializer_list<std::string_view> needles, std::optional<std::size_t> width) {
  const auto labels = header_columns(table, width);
  for (std::size_t at = 0; at < labels.size(); ++at)
    if (std::ranges::any_of(needles, [&](std::string_view needle) { return labels[at].contains(needle); })) return at;
  return std::nullopt;
}

}  // namespace chunksim::wikitable
