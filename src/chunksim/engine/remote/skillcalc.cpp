// Reading a `Module:Skill calc/<Skill>` table, for the eighteen skills with one.
//
// **One reader, because there is one format.** Every skill calculator on the wiki
// is backed by a plain Lua module that `return`s a list of rows, and the rows are
// the same shape in all of them:
//
//     { name = 'Raw sardine', level = 5, xp = 20,
//       materials = { { name = 'Fishing bait', quantity = 1 } },
//       members = 'No', type = 'Bait' }
//
// `remote/farming.py` read that format first and this module is its parser lifted
// out unchanged, because five more skills now want the same three lines. What
// `farming.py` keeps is the part that is about *crops* - `plantXp`, the yield
// mechanic, which patch a thing goes in.
//
// **Brace matching rather than splitting on `name =`.** That is the measured part
// and the reason this is not a two-line regex: a row containing a `materials`
// table contains a second `name`, so splitting gives 152 fragments for 76 crops -
// and worse, each fragment then *ends* at its own materials, before the `type`
// field that says what the row is. Every crop parsed as unusable and the table
// came back empty.
//
// **`type` is the row's method family and is load-bearing here**, where
// `farming.py` reads it as the patch. It is the wiki's own grouping - `Small net`,
// `Bait`, `Bird snare`, `Tracking`, `Pickpocket`, `Stalls`, `Regular` - and it is
// what `costing/gathering.py` joins a roll interval to, so a fishing spot worked
// with a net and one worked with a rod are not assumed to take the same time.
//
// Pure parsing; `remote/api.py` fetches, as it does for every other wiki page. The
// module is fetched raw rather than rendered because it is a literal table with no
// logic in it, and if that ever stops being true this returns nothing rather than
// something plausible.
#include <array>

#include "model/pycompat.hpp"
#include "remote/pages.hpp"
#include "remote/text.hpp"

namespace chunksim {
namespace {
using text::Regex;

// Undo Lua's backslash escapes in a quoted string.
//
// **An apostrophe is the whole of it, and it cost thirty-five rows.** The
// quoted-string pattern used to stop at the first `'`, so
// `'Chest (Rogues\' Castle)'` came back as `Chest (Rogues\` - a name that
// joins nothing, silently, for every possessive in the game: `Seers' Village`,
// `Chef's delight`, `Green d'hide body`, `Blood'n'tar snelm`. The pattern now
// spans the escape and this puts the character back.
std::string unescape(std::string_view value) {
  return py::replace_all(py::replace_all(py::replace_all(value, "\\'", "'"), "\\\"", "\""), "\\\\", "\\");
}

}  // namespace

namespace skillcalc {

// The page each skill's table lives on. **Eighteen, not twenty-three** - there is
// no `Module:Skill calc/Slayer` and none for the combat skills, because a
// calculator needs a list of actions and those skills have none.
const std::vector<std::string>& skills() {
  static const std::vector<std::string> names = {"Agility", "Construction", "Cooking", "Crafting", "Farming", "Firemaking", "Fishing", "Fletching", "Herblore", "Hunter", "Magic", "Mining", "Prayer", "Runecraft", "Sailing", "Smithing", "Thieving", "Woodcutting"};
  return names;
}
std::string page_of(std::string_view skill) { return "Module:Skill calc/" + std::string(skill); }

// Each top-level `{...}` inside the returned table.
//
// See the module docstring on why this matches braces rather than splitting.
std::vector<std::string_view> entries(std::string_view text) {
  std::vector<std::string_view> out;
  int depth = 0;
  std::size_t opened = 0;
  for (std::size_t at = text.find('{'); at < text.size(); ++at) {
    if (text[at] == '{') {
      if (++depth == 2) opened = at;
    } else if (text[at] == '}') {
      if (depth == 2) out.push_back(text.substr(opened, at + 1 - opened));
      if (--depth == 0) break;
    }
  }
  return out;
}

// The `name = value` pairs of one row, **first wins**.
//
// First-wins is what keeps a row's own `name` rather than its first
// material's, which is the same trap the brace matching exists for.
text::Fields fields(std::string_view entry) {
  // One `name = value` pair, string or number. Quoted forms first so a value
  // containing digits is not read as a number.
  static const Regex pattern(R"re((\w+)\s*=\s*(?:'((?:[^'\\]|\\.)*)'|"((?:[^"\\]|\\.)*)"|([\d.]+)))re");
  text::Fields out;
  for (const text::Match& found : pattern.all(entry))
    out.try_emplace(std::string(found[1]), unescape(found[found.has(2) ? 2 : found.has(3) ? 3 : 4]));
  return out;
}

// Every row of a skill calculator module, in the order written.
//
// A row missing a name, a level or an experience figure is dropped rather
// than defaulted: those three are what makes it an action, and a row without
// them is a parse that has gone wrong rather than an action worth nothing.
std::vector<CalcRow> parse_rows(std::string_view text) {
  // The `materials = { ... }` block, so a row's own `name` is not read out of it.
  //
  // A `{ name = '...', quantity = N }` pair inside a `materials` table.
  //
  // What one row consumes, or empty where it consumes nothing.
  //
  // Read out of the `materials = { ... }` block alone, so a row with no
  // materials cannot pick up a stray pair from elsewhere in the entry.
  static const Regex block(R"re(materials\s*=\s*\{(.*?)\n\s*\})re", text::kDotAll);
  static const Regex material(R"re(\{\s*name\s*=\s*'((?:[^'\\]|\\.)*)'\s*,\s*quantity\s*=\s*([\d.]+)\s*\})re");
  std::vector<CalcRow> out;
  for (const std::string_view entry : entries(text)) {
    const text::Fields parsed = fields(entry);
    CalcRow row;
    row.name = text::field(parsed, "name");
    const auto level = py::parse_float(text::field(parsed, "level")), experience = py::parse_float(text::field(parsed, "xp"));
    if (row.name.empty() || !level || !experience) continue;
    row.level = static_cast<int>(*level);
    row.experience = *experience;
    row.kind = text::field(parsed, "type");
    row.members = py::lower(py::strip(text::field(parsed, "members"))) != "no";
    bool whole = true;
    if (const auto held = block.search(entry))
      for (const text::Match& found : material.all((*held)[1])) {
        const auto quantity = py::parse_float(found[2]);
        whole &= quantity.has_value();
        row.materials.emplace_back(unescape(found[1]), quantity.value_or(0));
      }
    if (whole) out.push_back(std::move(row));
  }
  return out;
}

Value CalcRow::as_dict(Arena& arena) const {
  List* used = arena.list();
  for (const auto& [item, quantity] : materials) used->push_back(Obj(arena)("name", text_value(item))("quantity", Value::real(quantity)));
  return Obj(arena)("name", text_value(name))("level", Value::integer(level))("experience", Value::real(experience))("kind", text_value(kind))(
      "members", Value::boolean(members))("materials", Value::of(used));
}

}  // namespace skillcalc

// What a crop pays, from the wiki's own calculator data.
//
// **Farming is the one skill where an hourly rate is the wrong answer**, and the
// estimator said 75,353 hours for 1 to 99 before anything here existed. A crop
// spends hours or days growing while you do something else, so what limits the
// skill is how many harvests a day you get round to - not how fast you click.
//
// `Module:Skill calc/Farming` is the table behind `Calculator:Farming`, and it is
// plain Lua rather than a template, so it comes back whole from `action=raw`.
// **`remote/skillcalc.py` reads that format** - it is one format across eleven
// skills, and the brace matching it needs was measured here first:
//
//     { name = 'Ranarr weed', level = 32, xp = 30.5, plantXp = 27,
//       materials = { { name = 'Ranarr seed', quantity = 1 } },
//       type = 'Herb' }
//
// 76 crops across eight patch types - 20 Special, 16 Herb, 8 Fruit tree, 8
// Allotment, 7 Hops, 6 Flower, 6 Bush, 5 Tree.
//
// **`xp` is per item harvested and `plantXp` is once**, which is why a banana
// tree reads 1,841.5 and a potato 9: a tree is checked once for all of it, an
// allotment pays per potato. So a harvest is worth `plantXp + xp * yield`, and
// `yield` is where the two kinds of crop part company:
//
// - **Trees, fruit trees and most Specials have a fixed yield of one** - you
//   check the tree's health once and take the experience.
// - **Herbs, allotments, hops and bushes vary**, on a "harvest lives" mechanic:
//   three lives, four with compost, five with supercompost, six with ultra, and
//   each pick has a chance to spare one. The wiki's `ChanceToSave` needs a
//   per-crop `Chance1`/`Chance99` pair that **is not in this module and is not
//   anywhere in the Module namespace** - it lives in the calculator's JavaScript.
//   So `costing/farming.py` uses the calculator's own published assumed yields
//   for those, and says so.
//
// Pure parsing; `remote/api.py` fetches. The Lua is read with a regex rather than
// an interpreter because the file is a literal table with no logic in it - and if
// that ever stops being true the parse returns nothing rather than something
// plausible, which `parse_crops` is written to make obvious.
namespace farming_page {

// Every crop in the module, in the order written.
//
// Fields are read first-wins within an entry, so a crop keeps its own `name`
// rather than its seed's; the seed is taken as the *second* name, which is
// the one inside `materials`.
//
// The calculator's data table, as raw Lua.
//
// One thing you can plant, and what harvesting it pays.
//
// The patch it goes in: `Herb`, `Tree`, `Fruit tree`, `Allotment`, ...
//
// Experience per *item* harvested.
//
// Experience for putting the seed in the ground, paid once.
std::vector<costing::Crop> parse_crops(std::string_view text) {
  // A quoted `name = '...'` value, used to pick the seed out of `materials`.
  static const Regex named("name\\s*=\\s*'([^']*)'"), counted("quantity\\s*=\\s*([\\d.]+)");
  std::vector<costing::Crop> out;
  for (const std::string_view entry : skillcalc::entries(text)) {
    const text::Fields fields = skillcalc::fields(entry);
    const std::string name = text::field(fields, "name"), patch = text::field(fields, "type");
    if (name.empty() || patch.empty() || !fields.contains("level") || !fields.contains("xp")) continue;
    const auto names = named.all(entry);
    const auto quantity = counted.search(entry);
    const std::string planted = text::field(fields, "plantXp");
    out.push_back({.name = intern(name),
                   .patch = intern(patch),
                   .level = static_cast<int>(text::must(text::field(fields, "level"))),
                   .experience = text::must(text::field(fields, "xp")),
                   .plant_experience = planted.empty() ? 0.0 : text::must(planted),
                   .seed = intern(names.size() > 1 ? names[1][1] : std::string_view{}),
                   .seeds_per_patch = quantity ? text::must((*quantity)[1]) : 1.0});
  }
  return out;
}

}  // namespace farming_page
}  // namespace chunksim
