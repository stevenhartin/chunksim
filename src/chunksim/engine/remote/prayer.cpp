// Bones, altars, and the two numbers that turn one into Prayer experience.
//
// **Prayer is trained by an action the export does not model.** Its 94 challenges
// are prayers to activate and shields to bless; the six carrying `Primary: true`
// offer fish at a shrine or blessed bone shards at a libation bowl. *Burying a
// bone* - the thing every player actually does from level 1 - is not a challenge
// anywhere in the export, so there was no method to join a rate to and the whole
// climb sat on the 1,000/hr floor.
//
// What the export does have is the bones themselves, on 29 monsters' drop tables,
// and the altars: `Chaos altar (Prayer)` as an object in five chunks, and ten
// `Build a ~|<x> altar|~` Construction challenges. So the only missing halves are
// how much experience a bone pays and how much an altar multiplies it - both of
// which the wiki states outright.
//
// | source | rows | gives |
// |---|---|---|
// | `Template:Prayer info`, 193 transclusions | 41 bones | name, level, xp per bone |
// | seven altar pages | 7 | the base and two-burner multipliers |
//
// **The bone table is a template, not a table.** `{{Prayer info}}` is invoked once
// per remains page with `name`/`level`/`xp`/`type`, and `type` is what separates
// the 41 bones from the 68 spectral, 31 bonemeal, 23 reanimated and 5 ashes rows -
// none of which is buried. Ashes are *scattered* and no altar multiplies them,
// which is why `bone` is the only type read here.
//
// **Two name shapes need care.** Three jogre and four monkey pages carry a `name`
// holding `<br>[[File:…` markup for their cooked variants, and one page invokes
// the template twice under two different names. Names are cut at the first `<br>`
// and deduplicated keeping the *highest* experience, which is the real burial
// value: `Alan's bones` also declares a `Bones` at 3 xp where the `Bones` page
// itself says 4.5.
//
// **An altar's multiplier is prose, and the sentence forms are consistent.** Each
// page states the base ("It gives 250% Prayer experience when a bone is used with
// it") and the lit one ("When both are lit, it gives 350%"), and the oak altar
// states its base as the word *normal* rather than a figure - which is why an
// unstated base is 100% rather than a parse failure. Measured across all seven,
// each burner is worth exactly +50 percentage points (oak 100/150/200 through
// gilded 250/300/350); `tests/test_prayer.py` asserts that regularity rather than
// computing from it, so a page that stops saying so is a test failure and not a
// silent number.
//
// Pure parsing only - `remote/api.py` does the fetching, as it does for every
// other host, and `costing/prayer.py` decides what rate a bone implies.
#include <algorithm>

#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim::prayer_pages {
using text::Regex;

// The seven altars that multiply a bone's experience. `Marble altar` has no
// Construction challenge in the export and so joins nothing - it is asked for
// anyway, because "the wiki lists seven" is a fact about the game and "the
// export models six" is a fact about the export, and conflating them is how a
// later export change becomes a silent gap.
const std::vector<std::string>& altar_pages() {
  static const std::vector<std::string> pages = {"Oak altar", "Teak altar", "Cloth altar", "Mahogany altar", "Limestone altar", "Marble altar", "Gilded altar"};
  return pages;
}

// Every `type = bone` invocation across `pages`, by name.
//
// Deduplicated keeping the highest experience per name - see the module
// docstring - and sorted by experience descending, so the caller reading the
// first entry it can reach is reading the best one.
//
// The Prayer level needed to offer it at all - 1 for every bone but
// superior dragon bones, which need 70.
std::vector<costing::Bone> parse_bones(const Pages& pages) {
  static const Regex info("\\{\\{Prayer info(.*?)\\}\\}", text::kDotAll);
  OMap<costing::Bone> best;
  for (const auto& [_, page] : pages)
    for (const text::Match& found : info.all(page)) {
      text::Fields fields;
      for (const std::string_view part : text::split(found[1], "|"))
        if (const auto pair = text::partition(part, '=')) fields[std::string(py::strip(pair->first))] = py::strip(pair->second);
      if (py::lower(text::field(fields, "type")) != "bone") continue;
      // A template's `name`, as the item is actually called.
      //
      // Seven pages append `<br>[[File:…]]` to distinguish a cooked variant; the
      // name is what precedes it, with the wiki's HTML entities decoded so
      // `Marinated j&#39; bones` matches an apostrophe the export writes plainly.
      const std::string written = text::field(fields, "name");
      const std::string plain = text::unescape_html(std::string_view(written).substr(0, written.find("<br>")));
      const Sym name = intern(py::strip(plain));
      const auto experience = text::grouped(text::field(fields, "xp"));
      if (str(name).empty() || !experience || *experience <= 0) continue;
      const double level = text::grouped(text::field(fields, "level")).value_or(0);
      if (const costing::Bone* held = best.find(name); held == nullptr || *experience > held->experience)
        best[name] = {name, *experience, level == 0 ? 1 : static_cast<int>(level)};
    }
  std::vector<costing::Bone> out;
  for (const auto& [_, bone] : best) out.push_back(bone);
  std::ranges::sort(out, [](const costing::Bone& a, const costing::Bone& b) {
    return a.experience != b.experience ? a.experience > b.experience : str(a.name) < str(b.name);
  });
  return out;
}

// The base and two-burner multipliers stated on each altar's page.
//
// Read sentence by sentence, because one page states three figures and only
// two of them are wanted: a sentence naming *one* burner is skipped, a
// sentence saying *both* or *two … burners* gives `lit`, and a sentence with
// a percentage and no burner at all gives `base`. An altar whose base is the
// word "normal" - the oak altar - states no figure and is 100%.
//
// A player-owned-house altar, and what it multiplies a bone by.
//
// `base` is the altar alone and `lit` is the altar with both incense burners
// going. They are carried separately because the burners are their own
// Construction challenges, at levels 61-69, and a map that reaches the altar
// need not reach them.
std::vector<costing::Altar> parse_altars(const Pages& pages) {
  static const Regex sentences("(?<=[.])\\s+"), percent("(\\d+(?:\\.\\d+)?)\\s*%");
  std::vector<std::pair<std::string, std::string_view>> ordered;
  for (const auto& [title, page] : pages) ordered.emplace_back(str(title), page);
  std::ranges::sort(ordered);
  std::vector<costing::Altar> out;
  for (const auto& [title, page] : ordered) {
    double base = 1.0, lit = 0.0;
    for (const std::string_view sentence : sentences.split(page)) {
      if (!sentence.contains('%') || !sentence.contains("experience")) continue;
      std::vector<double> percents;
      for (const text::Match& found : percent.all(sentence)) percents.push_back(text::must(found[1]));
      if (percents.empty()) continue;
      const bool burner = sentence.contains("burner");
      if (sentence.contains("both") || (sentence.contains("two") && burner))
        lit = std::max(lit, std::ranges::max(percents) / 100.0);
      else if (!burner)
        base = std::max(base, std::ranges::min(percents) / 100.0);
    }
    if (lit != 0 || base > 1.0) out.push_back({intern(py::lower(title)), base, std::max(lit, base)});
  }
  return out;
}

}  // namespace chunksim::prayer_pages
