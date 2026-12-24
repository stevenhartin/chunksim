#include "costing/recipe_rates.hpp"

#include <algorithm>
#include <set>

#include "costing/activities.hpp"
#include "derive/task_names.hpp"
#include "model/pycompat.hpp"

namespace chunksim::costing {
namespace {

// One game tick, in seconds. The whole engine runs on it.
constexpr double kTickSeconds = 0.6;
// What `Rate.source` and `Rate.match` say of a rate this module computed.
const Sym kRecipeSource = intern("recipe"), kComputedMatch = intern("computed");
// Seconds one bank trip costs: the walk, the withdraw, the walk back.
//
// **Calibrated rather than fitted afresh, and the distinction matters.**
// `ACTION_OVERHEAD_SECONDS` was fitted at 0.4s an action over 24 methods, and
// `recipe_overhead.py` records that the fit has since gone *flat* - now that
// shops, spawns and actions all cost something, only six pairs are comparable
// and 0.0s scores exactly what 0.4s does. So there is no evidence left to
// re-fit against, and this number is chosen to reproduce the one there was:
// `TRIP_SECONDS / CARRY_SLOTS` is 0.4s, which is what a single-input action
// still costs.
constexpr double kTripSeconds = 10.8;
// Slots a trip brings back, an inventory being 28 and one holding the tool.
constexpr double kCarrySlots = 27.0;
// What an action the wiki states as **instant** is charged, in ticks.
//
// **The game's own floor rather than a fitted number.** `ticks = 0` is a
// claim - `Module:Recipe` renders it "0 (0s) per action" - and it means the
// game imposes no delay, not that the action is free: a player still has to
// click, and two distinct actions cannot resolve in one tick. So one tick is
// the shortest cycle the game allows and this is a **ceiling** on the rate,
// `costing/trawler.py`'s sense of the word.
//
// **Checked against the only two published families that price a zero-tick
// action**, by dividing their rate back out: `wiki:darts` implies exactly
// **1.00** tick across all eight dart recipes, and the twelve
// `mmg:Money making guide/Cleaning grimy ...` guides imply exactly **1.20**.
// So the floor is not merely a bound - it is within 20% of what the two
// independent observations say a player sustains, and the difference is
// 0.12 seconds against material costs that are usually seconds.
//
// **A module that states a duration still wins**, because `ticks_for` asks
// `stated_ticks` first: `costing/chisel.py` says a dark essence block really
// is free on a run already being paid for, and `costing/herblore.py` counts
// the bank trip a clean herb sits inside at 18/28 of a tick. Both of those
// are about a *cycle* where this is about an action, and both are better
// answers where they apply.
constexpr double kZeroTickTicks = 1.0;
// Vocabulary drift the wiki's own redirect machinery cannot see, because no
// page exists under upstream's name for a redirect to point *from*. Each of
// these was verified by hand: the target's Construction level and materials
// match upstream's `Level`/`Items` for the source task exactly.
//
// **`wiki_aliases.json` cannot hold these**, unlike the 37 it does - that
// file is `chunksim recipes`' own fetch, written wholesale each time it runs,
// so a hand entry there would survive until the next refresh silently undid
// it. This constant is what `remote/skill_tables.SHORTCUT_ALIASES` is for
// shortcuts: a small table for drift a fetch structurally cannot find.
//
// Four are a plainer word than the wiki's title (`Wooden dining table` names
// the furniture upstream's own task calls it; the page is `Wood dining
// table`) or a shape neither an anchor nor a redirect reaches (`Teak mounted
// fish display` names what the export calls it; the page is `Teak display
// (fishing trophy)`). The other two are upstream reusing one family word,
// `revitalisation`, for tiers the wiki names progressively -
// `Restoration -> Revitalisation -> Rejuvenation -> Fancy -> Ornate` - so only
// the base tier's name is actually the wiki's; `Fancy revitalisation pool`
// and `Ornate revitalisation pool` are not pages and have no redirect to be.
const Lut<const char*> kHandAliases = {
  // **A charge the export drops and the wiki keeps.** Upstream states this
  // enchant's `Output` as the bare `Digsite pendant` where the wiki's recipe
  // makes a `Digsite pendant (5)` - and it is inconsistent about it, since
  // `Enchant a ~|sapphire necklace|~` right beside it says `Games
  // necklace(8)` charge and all. `join_keys`' dose fallback tries `(1)`
  // through `(4)`, which is a potion's range and not a jewellery charge, so
  // a five never comes up. Measured over the whole export, this is the only
  // unjoined key that a charge-suffixed recipe output would answer.
  {"Digsite pendant", "Digsite pendant (5)"},
  {"Wooden dining table", "Wood dining table"},
  {"Teak mounted head display", "Teak display (head trophy)"},
  {"Teak mounted fish display", "Teak display (fishing trophy)"},
  {"Mahogany mounted fish display", "Mahogany display (fishing trophy)"},
  {"Fancy revitalisation pool", "Fancy rejuvenation pool"},
  {"Ornate revitalisation pool", "Ornate rejuvenation pool"},
  // **A plural the wiki writes and upstream does not.** `Fletch a
  // ~|wolfbone arrowtip|~` makes four at a time and the wiki titles the
  // page `Wolfbone arrowtips`. **Measured, this is the only one**: across
  // the whole export exactly one `Output` that joins nothing has a recipe
  // output that is its plural, so a general `s` rule would buy this join and
  // nothing else while risking every singular that means something.
  {"Wolfbone arrowtip", "Wolfbone arrowtips"},
  // **A state the wiki's recipe makes and upstream's `Output` skips.**
  // Chiselling a `Serpentine visage` produces a *charged*-name-less helm;
  // the wiki titles its recipe output `Serpentine helm (uncharged)` because
  // scales are what charge it afterwards. Levels agree exactly (52) and so
  // does the material.
  {"Serpentine helm", "Serpentine helm (uncharged)"},
  // **Same shape one word over.** Glassblowing makes an `Empty fishbowl`;
  // upstream calls the challenge's output `Fishbowl`, which on the wiki is
  // the page holding three recipes and is what the *filled* one is called.
  // Crafting 42 and one molten glass on both sides.
  {"Fishbowl", "Empty fishbowl"},
  // **Two family names, where upstream states no `Output` at all and the
  // wiki has a page per variant.** Both are cases where the variants are
  // identical in everything a rate reads:
  //
  // - four toy horseys, all Crafting 10, 15 experience, 3 ticks, one
  //   `Plank` - so the colour is not a choice a rate can see, and upstream
  //   carries no per-colour challenge either;
  // - nine snelms, all Crafting 15, 32.5 experience, 2 ticks, differing
  //   only in which blamish shell goes in. Upstream *does* carry the nine
  //   individually and they price on their own; this is its extra family
  //   challenge, `Items: ["Snelm shell[+]*"]`, and the alias fixes which
  //   shell it walks to rather than what it pays.
  {"toy horsey", "Grey toy horsey"},
  {"snelm", "Myre snelm"},
  // **And a third of the same shape.** `Dye a ~|cape|~` states no `Output`
  // and `Items: ["Cape[+]*", "Dye[+]*"]`; the wiki has a page per colour and
  // every one is Crafting 1, 2.5 experience, a base cape and a dye.
  // **Measured, exactly one primary challenge in the export offers the key
  // `cape`**, and no recipe output is named that, so the alias cannot reach
  // anything else.
  {"cape", "Blue cape"},
  // **The largest family of the four, and the one where the metal is a
  // cost rather than a variant.** Upstream carries one challenge for the
  // whole of painted heraldic armour; the wiki has a page per metal *and*
  // per crest - **48 helms and 48 kiteshields**, three metals by sixteen
  // crests. Measured over the corpus every helm is Crafting 38, 37
  // experience, 6 ticks and every kiteshield Crafting 43, 40 and 6, which
  // are upstream's own `Level`s exactly. So the crest is invisible to a rate
  // and the metal is only what the base costs - and **steel is what the
  // alias names**, because the experience is identical and `rate_for`
  // maximises, so given all forty-eight it would choose the cheapest base
  // itself.
  //
  // **The lowercase `(construction)` is not the problem** - `by_output` is
  // matched case-insensitively, so upstream's spelling would have found a
  // page called `Heraldic helmet (Construction)` if one carried a recipe. It
  // does not: that page is prose, and the recipes live on the 96 variants.
  {"heraldic helmet (construction)", "Steel heraldic helm (Arrav)"},
  {"heraldic kiteshield (construction)", "Steel kiteshield (Arrav)"},
};
// A recipe's own *material* named in the wiki's vocabulary, where upstream's
// item graph (`derive/search.build_world_index`, keyed on every `Output` the
// export states) knows the same thing under a plainer name. **The opposite
// direction from `HAND_ALIASES`** - that table takes an export name to a wiki
// title so a challenge can find its recipe; this takes a recipe's own
// material to the export name so the item walk can find a *route* to it, and
// the two tables are not interchangeable because the two lookups run against
// different vocabularies (wiki recipe outputs against export `Output`
// strings, respectively).
//
// **Found by asking why `Build an ~|ancient altar|~` refused to price despite
// every input the export names being reachable.** The wiki's `{{Recipe}}` for
// `Ancient altar` lists a material called `Pharaoh's sceptre (uncharged)` -
// correctly, Pyramid Plunder really does hand the sceptre over with no
// charges - but the only challenge that produces one anywhere in the export
// states its `Output` as the bare `Pharaoh's sceptre`, so
// `world.item_sources` never seeds the wiki's exact string.
//
// **One entry, deliberately, though the search that found it turned up
// twenty more.** Of the recipe corpus's 524 distinct material names with no
// literal source, 21 resolve by stripping a trailing parenthetical against
// `world.item_sources` - but "strips clean" is not "means the same thing".
// `Corrupted helm (attuned)`/`(basic)` are Trahaearn degradation tiers,
// `Spider on shaft (raw)` is a cooking state, `Mith grapple (unf)` is the same
// unfinished/finished split the alias fetch already handles for bars, and
// `Super defence(4)` is a dose the recipe corpus's own dose fallback
// (`_dose_variants`) was built for and does not reach here because this path
// runs after the wiki recipe is already chosen. Each needs checking against
// what the state actually costs to reach, the way the sceptre was - a
// strip-and-retry rule applied uniformly would treat a degraded item as free
// to obtain from a fresh one, which is the same mistake pricing a shop item
// at its ground-spawn cousin's rate would be. This entry is the one checked;
// the other twenty are recorded here for whoever checks the next one.
// **Charge and spelling, the two shapes this keeps turning out to be.**
// `Black mask` is the wiki's recipe name for a mask the export models only in
// its dropped form, `Black mask (10)` - and upstream's own `Items` for all
// four challenges that want one say `Black mask (10)` outright, so the
// mapping is upstream's rather than a guess. `Araxyte venom sac` is the
// vocabulary lag `wiki_aliases.json` handles for *outputs*, seen on the
// material axis where that fetch cannot look: the item was renamed `sack` ->
// `sac` on 30 June 2026, the wiki followed and the export has not.
// **A fourth shape was here and has been retired**, which is worth recording
// because it was the wrong fix rather than an obsolete one. `Raw batta`,
// `Raw crunchies` and `Raw gnomebowl` were mapped to `Gianne dough` on the
// strength of upstream's own `Items`, because the wiki appeared to state no
// `{{Recipe}}` for pressing dough into a tin. It states one - the recipe
// simply pays no skill, and `bucket('recipe').where('uses_skill', ...)` can
// only see recipes that award experience. `remote/recipes.parse_unskilled`
// sweeps those now, so all three route properly and charge the tin as well as
// the dough. **The lesson is to check whether the wiki is silent before
// writing down what it should have said**: 53 materials had no route for
// exactly this reason and an alias each would have been 53 hand entries.
const Lut<const char*> kMaterialAliases = {
  {"Pharaoh's sceptre (uncharged)", "Pharaoh's sceptre"},
  {"Black mask", "Black mask (10)"},
  {"Araxyte venom sac", "Araxyte venom sack"},
  // A MediaWiki redirect, which is what makes it the cleanest entry here:
  // `Crab meat` and `Giant crab meat` are one page and one item id. It is
  // the vocabulary lag `wiki_aliases.json` handles for *outputs*, on the
  // material axis where that fetch cannot look.
  {"Giant crab meat", "Crab meat"},
  // **Another redirect, and upstream is inconsistent with itself here.** The
  // wiki has one page, `Grimy buchu leaf`, which `Grimy buchu` redirects to.
  // Upstream writes the grimy form *without* the word - `Grow a ~|grimy
  // buchu|~` outputs `Grimy buchu` - and the clean form *with* it, `Output:
  // "Buchu leaf"`. So all four Chambers of Xeric buchu methods joined their
  // recipe and were dropped for an input the raid plainly grows, while
  // golpar and noxifer beside them priced.
  {"Grimy buchu leaf", "Grimy buchu"},
  // **The third rename, and the same shape as the venom sac.** `Lily of the
  // sands` became `Lily of the Sands` in the Summer Sweep Up of 19 August
  // 2026 - the item's own `{{Subject changes}}` says so - and the wiki
  // followed while the export did not, so `Menaphite remedy(3)`'s recipe
  // asks for a material upstream spells with a small `s`. Capitalisation
  // rather than a word this time, which is why it is an entry and not a
  // fold: `world.item_sources` is keyed by upstream's own `Output` strings
  // and matching them case-insensitively would be a general rule over a
  // vocabulary nobody has checked for collisions.
  {"Lily of the Sands", "Lily of the sands"},
};
// Upstream's marker for a second way into an action it already lists.
constexpr std::string_view kAltSuffix = " (alt)";
// `(output, material)` pairs this project prices at zero because
// *destroying* the thing returns the material, so the loop this rate prices
// never actually consumes it a second time. The wiki states it identically
// for all three: "when the mounted sword object is destroyed, the sword is
// returned." **Not a general property of `(mounted)` items** - checked and
// rejected for the fish and head trophies beside them, whose own pages say
// the opposite ("cannot be removed to retrieve the stuffed fish/head"), so
// this is three hand-verified entries rather than a rule keyed on the name.
//
// **Safe because the rate is only ever asked for a challenge already valid**,
// which for these three means the one-time quest is already done - `Complete
// ~|Shadow of the Storm|~`/`~|Demon Slayer|~`/`~|Merlin's Crystal|~` gates
// the task itself, upstream's own reachability check rather than anything
// this table has to repeat. Zeroing the sword's cost does not claim it was
// free to obtain, only that obtaining it again is not part of this loop.
//
// The wiki's own `{{Recipe}}` marks `mat2cost = 0` for the sword on all
// three pages, which looks like the same fact stated in the template and is
// not: that field is exposed nowhere in the Bucket `production_json` this
// project reads (verified against the live table - only `output.cost`
// survives, no per-material `cost`), and even where present it means "the
// wiki's own cost calculator has no coin price for this," which is true of
// the fish trophies' materials too and does not imply either is returned.
const std::vector<std::pair<const char*, const char*>> kReturnedMaterials = {
  {"Darklight (mounted)", "Darklight"},
  {"Silverlight (mounted)", "Silverlight"},
  {"Excalibur (mounted)", "Excalibur"},
};

using Refs = RecipeRefs;
using WordSet = std::set<std::string>;

WordSet words(std::string_view text) {
  WordSet out;
  std::string word;
  for (const char c : py::lower(text) + " ")
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
      word += c;
    else if (!word.empty())
      out.insert(std::exchange(word, {}));
  return out;
}

// `Super attack(3)` split into its name and dose, or nothing.
std::optional<std::pair<std::string, char>> dosed(std::string_view name) {
  if (name.size() < 4 || !name.ends_with(')') || name[name.size() - 3] != '(') return std::nullopt;
  const char dose = name[name.size() - 2];
  if (dose < '1' || dose > '4') return std::nullopt;
  return std::pair(std::string(name.substr(0, name.size() - 3)), dose);
}
// `attack potion(3)` -> `attack potion`; anything else unchanged.
std::string undosed(const std::string& name) {
  const auto found = dosed(name);
  return found ? found->first : name;
}

std::string without_verb(std::string_view text) {
  constexpr std::string_view verbs[] = {"build", "craft", "cook",  "mix",     "smith", "smelt", "fletch",
                                        "make",  "cut",   "clean", "enchant", "cast",  "bake",  "brew",
                                        "spin",  "weave", "string", "carve",  "repair"};
  const std::string low = py::lower(text);
  const auto spaces = [&](std::size_t at) {
    std::size_t end = at;
    while (end < low.size() && (low[end] == ' ' || (low[end] >= '\t' && low[end] <= '\r'))) ++end;
    return end;
  };
  for (const std::string_view verb : verbs) {
    if (!low.starts_with(verb)) continue;
    const std::size_t end = spaces(verb.size());
    if (end == verb.size()) continue;
    for (const std::string_view article : {"an", "a", "the"})
      if (std::string_view(low).substr(end).starts_with(article))
        if (const std::size_t after = spaces(end + article.size()); after > end + article.size())
          return std::string(text.substr(after));
    return std::string(text.substr(end));
  }
  return std::string(text);
}

// Whether `task` says it is the method `variant` labels.
//
// **Whole words, all of them, and an unlabelled variant names nothing.** The
// wiki writes `Superheat` where upstream writes `~|... |~ with superheat
// item`, so this is a subset test over words rather than a substring one -
// `Blast Furnace` must not match a task that merely says "furnace". A recipe
// whose `variant` is empty is the skill's ordinary way of making the thing
// and is claimed by nobody, which is what leaves Runecraft's altars alone.
bool names_variant(const WordSet& variant, const WordSet& task) {
  return !variant.empty() && std::ranges::includes(task, variant);
}

// What a challenge says it consumes, bare and lowered.
WordSet stocks(const Challenge& challenge) {
  WordSet out;
  for (const Sym item : names_in(challenge, "Items"))
    out.insert(py::lower(py::strip(py::replace_all(py::replace_all(str(item), "*", ""), "[+]", ""))));
  out.erase("");
  return out;
}

// Whether `challenge` lists everything `recipe` is made from.
//
// **Upstream's own `Items`, not the task's words**, and the difference is not
// academic. Every `Fletch ~|X logs|~ into shafts` task contains the word
// `logs`, so a word-subset test over the name says the magic one is *also*
// describing the plain-log recipe - which is the failure `names_variant`
// warns about ("`Blast Furnace` must not match a task that merely says
// furnace") arriving through a different door. The `Items` list says `Magic
// logs` and stops there.
//
// A challenge listing no items names nothing, which is right: `Craft a
// ~|nature rune|~ with guardian essence` has no `Items` because the minigame
// hands the essence over.
//
// **The dose is a vocabulary difference here exactly as it is in
// `join_keys`.** Upstream writes the family a potion belongs to - `Ranging
// potion[+]` - where a `{{Recipe}}` writes the strength it consumes,
// `Ranging potion(3)`. Compared literally the two never meet, so every
// divine potion disowned its own recipe. Doses are only dropped when the
// literal comparison has already failed, so a challenge naming a *particular*
// strength still says so.
bool names_material(const RecipeRow& recipe, const Challenge& challenge) {
  if (recipe.materials.empty()) return false;
  const WordSet held = stocks(challenge);
  WordSet materials, bare, bare_held;
  for (const RecipeMaterial& material : recipe.materials) materials.insert(py::lower(str(material.name)));
  if (std::ranges::includes(held, materials)) return true;
  for (const std::string& name : materials) bare.insert(undosed(name));
  for (const std::string& name : held) bare_held.insert(undosed(name));
  return std::ranges::includes(bare_held, bare);
}

template <class Mine, class Spoken>
Refs narrowed(const Refs& recipes, Mine&& mine, Spoken&& spoken) {
  Refs own, rest;
  for (const RecipeRow* recipe : recipes)
    if (mine(*recipe)) own.push_back(recipe);
  if (!own.empty()) return own;
  for (const RecipeRow* recipe : recipes)
    if (!spoken(*recipe)) rest.push_back(recipe);
  return rest.empty() ? recipes : rest;
}

// The recipes of `recipes` that `task` - rather than a sibling - describes.
//
// **The field that resolves the join was being thrown away.** `Bronze bar`
// has three recipes and upstream has two tasks, `Smelt a ~|bronze bar|~` and
// the same `with superheat item`; joined on `Output` alone both got the
// fastest recipe, which is the 3-tick Superheat one, so the furnace task was
// priced as a spell and the pair looked ambiguous. It never was: the wiki
// labels that recipe `Superheat` and the task says so.
//
// So a task takes the variants it names; a task naming none takes the ones no
// *sibling* names, leaving the qualified methods to the tasks that asked for
// them. **Siblings come from the whole export, not from what this map can
// reach** - otherwise a map holding only the furnace task would find nothing
// had claimed `Superheat` and price the furnace as a spell, which is the
// original defect back again on a smaller map.
//
// Falls back to the whole set when the partition would leave a task nothing,
// so a variant vocabulary this does not understand costs a method its
// precision rather than its rate. Resolves **13 of the 32** recipe-joined
// ambiguous groups on the reference export: all twelve bar pairs, plus
// Cooking's chompy on `Fire` against `Ogre spit-roast`. The other nineteen
// are Runecraft's `with guardian essence` and friends, where every variant is
// empty because the minigame has no `{{Recipe}}` at all - they stay ambiguous
// and `apply`'s guard still holds them.
Refs variant_candidates(const Challenge& challenge, const Refs& recipes, const std::vector<const Challenge*>& siblings) {
  const WordSet mine = words(strip_task_markup(str(challenge.name)));
  std::vector<WordSet> others;
  for (const Challenge* other : siblings) others.push_back(words(strip_task_markup(str(other->name))));
  return narrowed(
      recipes, [&](const RecipeRow& recipe) { return names_variant(words(str(recipe.variant)), mine); },
      [&](const RecipeRow& recipe) {
        const WordSet variant = words(str(recipe.variant));
        return std::ranges::any_of(others, [&](const WordSet& other) { return names_variant(variant, other); });
      });
}

// `variant_candidates`' rule on the *material* axis.
//
// **The nineteen groups the variant field could not resolve.** Its docstring
// records them as staying ambiguous - "Runecraft's `with guardian essence`
// and friends, where every variant is empty because the minigame has no
// `{{Recipe}}` at all" - and that was half right. The minigame has no recipe,
// but the *essence* does: the wiki writes one `Nature rune` recipe per
// essence it accepts, `Pure`, `Rune`, `Daeyalt` and `Guardian`, and upstream
// writes `Items: ["Pure essence*"]` on the altar task and nothing at all on
// the minigame one. The distinguishing field was never missing; it was in the
// materials rather than in the label.
//
// What it cost: all twelve altar runes shared a key with their Guardians of
// the Rift twin, because `rate_for` maximises and pure essence is the fastest
// thing that prices - so the twin took the pure-essence recipe too. `apply`'s
// guard then held the six with a money-making guide (air, chaos, cosmic,
// death, law, nature) on that guide, while the five with only the floor
// (mind, water, earth, fire, body) took the computed rate. Six methods on a
// scrape because of a collision that was never real.
//
// Applied **after** the variant partition and only where that left more than
// one candidate, so a group the wiki's own label already resolved cannot be
// widened again. Falls back to the whole set the same way, for the same
// reason: a vocabulary this does not understand costs a method its precision
// rather than its rate.
Refs material_candidates(const Challenge& challenge, const Refs& recipes, const std::vector<const Challenge*>& siblings) {
  if (recipes.size() < 2) return recipes;
  return narrowed(
      recipes, [&](const RecipeRow& recipe) { return names_material(recipe, challenge); },
      [&](const RecipeRow& recipe) {
        return std::ranges::any_of(siblings, [&](const Challenge* other) { return names_material(recipe, *other); });
      });
}

using ByOutput = std::unordered_map<std::string, Refs>;
using Siblings = std::unordered_map<std::string, std::vector<const Challenge*>>;
// `recipes` grouped by the item they produce, order preserved.
//
// Several recipes can make one item - `Bronze bar` has three - so this is a
// tuple per output rather than a single winner. Which of them a map can
// actually use is not knowable from the export; `rate_for` takes the fastest
// that prices.
OMap<Refs> index_recipes(const std::vector<RecipeRow>& rows) {
  OMap<Refs> grouped;
  for (const RecipeRow& recipe : rows) grouped[recipe.output].push_back(&recipe);
  return grouped;
}
// `by_output` with each alias registered alongside the name it renames.
//
// **Additive, never overriding.** An alias that collides with a name the
// recipes already answer to is dropped: the wiki redirecting `X` to `Y` says
// nothing about a *recipe* whose own output is `X`, and letting the redirect
// win there would trade a real join for a guessed one.
ByOutput with_aliases(const ByOutput& by_output, const OMap<Sym>& aliases) {
  ByOutput merged = by_output;
  for (const auto& [alias, target] : aliases)
    if (const auto found = by_output.find(py::lower(str(target))); found != by_output.end())
      merged.try_emplace(py::lower(str(alias)), found->second);
  return merged;
}

// `(output, recipes)` for the `Output` join alone. Where `Output` and `Items`
// disagree, the pair that agrees with a recipe is the one taken: upstream files
// `Mix a ~|divine magic potion|~` under `Divine ranging potion(3)`, and its own
// `Items` say `Magic potion[+]`. **A preference, not a filter** - where nothing
// the challenge owns joins, the first key still wins.
std::optional<std::pair<Sym, Refs>> joined(const Challenge& challenge, const std::vector<std::string>& keys,
                                           const ByOutput& by_output, const Siblings& siblings,
                                           const OMap<Refs>& cuts) {
  const std::string* output = nullptr;
  for (const std::string& key : keys) {
    const auto found = by_output.find(py::lower(key));
    if (found == by_output.end()) continue;
    const bool owned = std::ranges::any_of(
        found->second, [&](const RecipeRow* recipe) { return names_material(*recipe, challenge); });
    if (output == nullptr || owned) output = &key;
    if (owned) break;
  }
  if (output == nullptr) return std::nullopt;
  static const std::vector<const Challenge*> none;
  const auto held = siblings.find(py::lower(*output));
  const auto& kin = held == siblings.end() ? none : held->second;
  const Sym made = intern(*output);
  Refs candidates = material_candidates(
      challenge, variant_candidates(challenge, by_output.at(py::lower(*output)), kin), kin);
  if (fishcutting::is_cut_output(made)) candidates = fishcutting::unclaimed(candidates, cuts);
  return std::pair{made, std::move(candidates)};
}

bool returned(const RecipeRow& recipe, const RecipeMaterial& material) {
  return std::ranges::any_of(kReturnedMaterials, [&](const auto& pair) {
    return str(recipe.output) == pair.first && str(material.name) == pair.second;
  });
}

// The first material of `recipes` the walk cannot route, or `""`.
//
// **The diagnosis behind a dropped method**, so `unpriced` can say *which*
// input it wanted rather than only that it wanted one. `rate_for` returns a
// bare `None` because it is the hot path and the answer it needs is
// yes-or-no; this walks the same materials again and is called only once
// that has already failed, over the memoised `input_seconds` closure
// `estimate.material_seconds` builds - so the second walk is a lookup.
//
// **One name, from the first candidate.** A challenge can join several
// recipes (`Mounted bass` joins three, one per display tier) and they
// usually share the material that blocks them; where they do not, this
// names one of them rather than claiming to be the whole story.
//
// `""` where every material routes, which is not "nothing was wrong" - a
// recipe with no tick cost and no `stated_ticks` entry is refused by
// `rate_for` before its materials are ever asked about. Blank therefore
// means "not an input", and the caller must not render it as one.
Sym unroutable(const Refs& recipes, const Collect& collect) {
  for (const RecipeRow* recipe : recipes)
    for (const RecipeMaterial& material : recipe->materials)
      if (!returned(*recipe, material) && !collect(material.name, material.quantity)) return material.name;
  return intern("");
}

// Seconds for one whole action of `recipe`, and how many of them its materials
// are, or nothing where either half is unknown.
std::optional<std::pair<double, double>> action_seconds(const RecipeRow& recipe, const Collect& collect,
                                                        const OMap<double>& stated_ticks = {}) {
  const auto materials = material_seconds(recipe, collect);
  const auto ticks = ticks_for(recipe, stated_ticks);
  if (!ticks || !materials) return std::nullopt;
  return std::pair{kTickSeconds * *ticks + trip_seconds(recipe) + *materials, *materials};
}

// The fastest of `recipes` that prices end to end, and what it was made of.
//
// The materials are **summed, never recovered by subtracting the ticks back off
// the total**. That subtraction left 4.4e-16 where a shop-bought material should
// have been exactly zero, and every caller asking "did the materials cost
// anything" got the wrong answer for seventeen of twenty-one methods.
//
// **Nothing drops the method, and drops its material cost with it - which
// biases the wrong way**: see `refuse_dropped`.
std::optional<Chosen> rate_for(const RecipeRefs& recipes, const Collect& collect, const OMap<double>& stated_ticks = {}) {
  std::optional<Chosen> best;
  for (const RecipeRow* recipe : recipes) {
    const auto action = action_seconds(*recipe, collect, stated_ticks);
    if (!action || action->first <= 0) continue;
    const double rate = recipe->experience * 3600.0 / action->first;
    if (!best || rate > best->rate) best = Chosen{recipe, rate, action->second};
  }
  return best;
}

OMap<Sym> interned(const Lut<const char*>& table) {
  OMap<Sym> out;
  for (const auto& [from, to] : table) out[from] = intern(to);
  return out;
}

}  // namespace

const std::vector<RecipeRow>& rows_of(const Recipes& recipes, std::string_view skill) {
  static const std::vector<RecipeRow> none;
  const auto* rows = recipes.find(intern(skill));
  return rows == nullptr ? none : *rows;
}

bool replaceable(const Rate& rate) {
  static const Names held{"default", "exact", "contained"};
  return held.contains(rate.match);
}

void drop_replaceable(OMap<OMap<Rate>>& training, const std::unordered_set<Sym>& tasks) {
  OMap<OMap<Rate>> kept;
  kept.reserve(training.size());
  for (auto& [task, skills] : training) {
    if (!tasks.contains(task)) {
      kept[task] = std::move(skills);
      continue;
    }
    OMap<Rate> survivors;
    for (const auto& [skill, rate] : skills)
      if (!replaceable(rate)) survivors[skill] = rate;
    if (!survivors.empty()) kept[task] = std::move(survivors);
  }
  training = std::move(kept);
}

const OMap<Sym>& hand_aliases() {
  static const OMap<Sym> out = interned(kHandAliases);
  return out;
}
const OMap<Sym>& material_aliases() {
  static const OMap<Sym> out = interned(kMaterialAliases);
  return out;
}

std::string ActionRate::key() const {
  std::vector<std::string> names;
  for (const Sym material : materials) names.push_back(py::lower(str(material)));
  std::ranges::sort(names);
  std::string out = str(skill) + '\x1f' + py::lower(str(output)) + '\x1f' + py::lower(str(variant));
  for (const std::string& name : names) out += '\x1f' + name;
  return out;
}

std::vector<std::string> join_keys(const Challenge& challenge, std::string_view skill) {
  std::vector<std::string> keys;
  for (const char* field : {"Output", "Output Object"})
    if (const Value* made = get(*challenge.raw, field); made != nullptr && made->is_str())
      if (const std::string_view name = py::strip(str(made->s)); !name.empty()) keys.emplace_back(name);
  const std::string_view task = str(challenge.name);
  keys.emplace_back(py::strip(without_verb(strip_task_markup(task))));
  std::string span;
  if (const std::size_t open = task.find("~|"); open != std::string_view::npos)
    if (const std::size_t close = task.rfind("|~"); close != std::string_view::npos && close >= open + 2)
      span = py::strip(task.substr(open + 2, close - open - 2));
  if (!span.empty()) keys.push_back(span);
  const std::size_t plain = keys.size();
  for (std::size_t at = 0; at < plain; ++at) {
    const auto found = dosed(keys[at]);
    const std::string name = found ? found->first : keys[at];
    for (const char other : {'4', '3', '2', '1'})
      if (!found || other != found->second) keys.push_back(name + "(" + other + ")");
  }
  if (const std::size_t hash = span.find('#'); hash != std::string::npos)
    if (const std::string_view page = py::strip(std::string_view(span).substr(0, hash)); !page.empty()) keys.emplace_back(page);
  if (!skill.empty() && !span.empty()) keys.push_back(span + " (" + std::string(skill) + ")");
  if (!span.empty() && span.back() >= '0' && span.back() <= '9') {
    std::string_view bare = span;
    while (!bare.empty() && bare.back() >= '0' && bare.back() <= '9') bare.remove_suffix(1);
    if (bare = py::strip(bare); !bare.empty()) keys.emplace_back(bare);
  }
  for (std::size_t at = 0, end = keys.size(); at < end; ++at) keys.push_back(keys[at] + " (empty)");
  std::vector<std::string> out;
  std::unordered_set<std::string> seen;
  for (std::string& key : keys)
    if (!key.empty() && seen.insert(key).second) out.push_back(std::move(key));
  return out;
}

double trip_seconds(const RecipeRow& recipe) {
  std::vector<double> quantities;
  for (const RecipeMaterial& material : recipe.materials) quantities.push_back(material.quantity);
  const double consumed = py::sum(quantities);
  return consumed <= 0 ? 0.0 : kTripSeconds * consumed / kCarrySlots;
}

std::optional<double> material_seconds(const RecipeRow& recipe, const Collect& collect) {
  double total = 0.0;
  for (const RecipeMaterial& material : recipe.materials) {
    if (returned(recipe, material)) continue;
    const auto seconds = collect(material.name, material.quantity);
    if (!seconds) return std::nullopt;
    total += *seconds;
  }
  return total;
}

std::optional<double> ticks_for(const RecipeRow& recipe, const OMap<double>& stated_ticks) {
  if (recipe.timed()) return recipe.ticks;
  if (const double* stated = stated_ticks.find(recipe.output)) return *stated;
  return recipe.ticks && *recipe.ticks == 0.0 ? std::optional(kZeroTickTicks) : std::nullopt;
}

RecipeBook::RecipeBook(std::shared_ptr<const ChunkInfo> info, std::shared_ptr<const Recipes> recipes,
                       const OMap<Sym>& aliases)
    : info_(std::move(info)), recipes_(std::move(recipes)) {
  herblore::stated_ticks(*recipes_, stated_);
  chisel::stated_ticks(*recipes_, stated_);
  yewtree::stated_ticks(*recipes_, stated_);
  greenman::stated_ticks(*recipes_, stated_);
  gnomecooking::stated_ticks(*recipes_, stated_);
  fremennikicons::stated_ticks(*recipes_, stated_);
  measured::stated_ticks(*recipes_, stated_);
  feathering::stated_ticks(*recipes_, stated_);
  potionsteps::stated_ticks(*recipes_, stated_);

  for (const auto& [skill, rows] : *recipes_) {
    std::vector<const Challenge*> challenges;
    if (const Category* category = info_->category(skill))
      for (const ChalId id : category->members)
        if (info_->at(id).defined) challenges.push_back(&info_->at(id));
    fishcutting::stated_ticks(challenges, rows, stated_);

    ByOutput plain;
    for (auto& [output, found] : index_recipes(rows)) plain[py::lower(str(output))] = std::move(found);
    const ByOutput by_output = with_aliases(plain, aliases);
    const OMap<Refs> cuts = fishcutting::cut_recipes(challenges, rows);
    const OMap<Refs> tablets = lectern::tablet_recipes(challenges, rows);
    std::unordered_map<const Challenge*, std::vector<std::string>> keys;
    Siblings siblings;
    for (const Challenge* challenge : challenges) {
      if (!challenge->primary) continue;
      std::vector<std::string>& held = keys[challenge];
      for (std::string& key : join_keys(*challenge, str(skill)))
        if (by_output.contains(py::lower(key))) held.push_back(std::move(key));
      if (!held.empty()) siblings[py::lower(held.front())].push_back(challenge);
    }

    OMap<Join>& joins = joins_[skill];
    for (const Challenge* challenge : challenges) {
      if (!challenge->primary) continue;
      Join join;
      if (const Refs* rows_for = tablets.find(challenge->name)) join.tablets = *rows_for;
      const std::vector<std::string>& held = keys[challenge];
      if (const Refs* cut = cuts.find(challenge->name)) {
        join.output = cut->front()->output;
        join.candidates = *cut;
      } else if (auto found = costing::joined(*challenge, held, by_output, siblings, cuts)) {
        join.output = found->first;
        join.candidates = std::move(found->second);
      }
      if (!join.candidates.empty() || !join.tablets.empty()) joins[challenge->name] = std::move(join);
    }
  }
}

std::optional<RecipeBook::Join> RecipeBook::joined(const OMap<Join>& joins, Sym task, const Nested& valid) const {
  const Join* join = joins.find(task);
  if (join == nullptr) return std::nullopt;
  if (!join->tablets.empty())
    if (Refs tablets = lectern::castable(join->tablets, valid); !tablets.empty())
      return Join{tablets.front()->output, std::move(tablets), {}};
  if (join->candidates.empty()) return std::nullopt;
  return Join{join->output, join->candidates, {}};
}

OMap<std::pair<Sym, double>> RecipeBook::challenge_experience(const Nested& valid) const {
  OMap<std::pair<Sym, double>> found;
  for (const auto& [skill, joins] : joins_)
    for (const auto& [task, _] : joins) {
      const auto join = joined(joins, task, valid);
      if (!join) continue;
      std::optional<double> paid;
      for (const RecipeRow* recipe : join->candidates)
        if (recipe->timed() || stated_.contains(recipe->output)) {
          const double each = recipe->experience / std::max(recipe->output_quantity, 1.0);
          paid = paid ? std::min(*paid, each) : each;
        }
      if (paid && *paid > 0) found[task] = {skill, *paid};
    }
  return found;
}

std::pair<std::vector<ActionRate>, RecipeCoverage> RecipeBook::computed_rates(const Nested& valid,
                                                                              const Collect& collect) const {
  const auto by_name = [](Sym name) -> const std::string& { return str(name); };
  std::vector<ActionRate> priced;
  std::vector<std::pair<Sym, Sym>> dropped;
  RecipeCoverage coverage;
  std::vector<Sym> skills;
  for (const auto& [skill, _] : joins_) skills.push_back(skill);
  std::ranges::sort(skills, {}, by_name);
  for (const Sym skill : skills) {
    const OMap<Join>& joins = *joins_.find(skill);
    std::vector<Sym> tasks;
    for (const auto& [task, _] : sub(valid, skill))
      if (const Challenge* challenge = info_->challenge(skill, task); challenge != nullptr && challenge->primary)
        tasks.push_back(task);
    std::ranges::sort(tasks, {}, by_name);
    int found = 0;
    for (const Sym task : tasks) {
      const auto join = joined(joins, task, valid);
      if (!join) continue;
      const auto chosen = rate_for(join->candidates, collect, stated_);
      if (!chosen) {
        dropped.emplace_back(task, unroutable(join->candidates, collect));
        continue;
      }
      ++found;
      ActionRate rate{task, skill, chosen->rate, chosen->recipe->experience, *ticks_for(*chosen->recipe, stated_),
                      chosen->materials, join->output, {}, trip_seconds(*chosen->recipe),
                      chosen->recipe->variant};
      for (const RecipeMaterial& material : chosen->recipe->materials) rate.materials.push_back(material.name);
      priced.push_back(std::move(rate));
    }
    if (!tasks.empty()) coverage.skills[skill] = {found, static_cast<int>(tasks.size())};
  }
  std::ranges::stable_sort(dropped, {}, [&](const auto& entry) -> const std::string& { return str(entry.first); });
  for (const auto& [task, missing] : dropped) coverage.dropped[task] = missing;
  return {std::move(priced), std::move(coverage)};
}

std::optional<Chosen> RecipeBook::recipe_for_task(const Nested& valid, Sym task, Sym skill, const Collect& collect) const {
  const OMap<Join>* joins = joins_.find(skill);
  if (joins == nullptr || !sub(valid, skill).contains(task)) return std::nullopt;
  const auto join = joined(*joins, task, valid);
  return join ? rate_for(join->candidates, collect, stated_) : std::nullopt;
}

std::string base_task(std::string_view task) {
  return std::string(task.ends_with(kAltSuffix) ? task.substr(0, task.size() - kAltSuffix.size()) : task);
}

void refuse_dropped(OMap<OMap<Rate>>& training, const OMap<Sym>& dropped, const std::unordered_set<Sym>& pinned) {
  std::unordered_set<Sym> refused;
  for (const auto& [task, _] : dropped)
    if (!pinned.contains(task)) refused.insert(task);
  if (!refused.empty()) drop_replaceable(training, refused);
}

void apply(OMap<OMap<Rate>>& training, const std::vector<ActionRate>& computed, const std::unordered_set<Sym>& pinned) {
  static const Sym unmatched = intern("default");
  // A recipe that could be any of several tasks says nothing about which.
  std::unordered_map<std::string, std::set<std::string>> seen;
  for (const ActionRate& rate : computed) seen[rate.key()].insert(base_task(str(rate.task)));
  for (const ActionRate& rate : computed) {
    if (pinned.contains(rate.task)) continue;
    const OMap<Rate>* skills = training.find(rate.task);
    const Rate* existing = skills == nullptr ? nullptr : skills->find(rate.skill);
    if (existing != nullptr && !replaceable(*existing)) continue;
    if (existing != nullptr && existing->match != unmatched && seen[rate.key()].size() > 1) continue;
    training[rate.task][rate.skill] = {rate.xp_per_hour, kRecipeSource, kComputedMatch};
  }
}

}  // namespace chunksim::costing
