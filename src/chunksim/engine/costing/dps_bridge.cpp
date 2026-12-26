#include "costing/dps_bridge.hpp"

namespace chunksim::costing::dps_bridge {

std::string library_version() {
#ifdef CHUNKSIM_DPS_VERSION
  return CHUNKSIM_DPS_VERSION;
#else
  return {};
#endif
}

}  // namespace chunksim::costing::dps_bridge

#ifndef CHUNKSIM_DPS

namespace chunksim::costing::dps_bridge {

const bool kAvailable = false;
struct Index {};
struct Fights {};
struct Session::Impl {};
namespace {
[[noreturn]] void refuse() { throw Unavailable("this build has no combat calculator in it"); }
}  // namespace
std::shared_ptr<const Index> load_index() { return nullptr; }
Session::Session(const ChunkInfo&, const Derived&, const SkillLevels&, const Index&, std::shared_ptr<const Fights>, Spread) { refuse(); }
Session::~Session() = default;
Coverage Session::enrich(Heuristics&, const std::unordered_set<Sym>&, const OMap<std::unordered_set<Sym>>&) { refuse(); }
OMap<CombatRate> Session::price_combat(const std::vector<Sym>&, const OMap<MonsterStats>&, const OMap<double>&) { refuse(); }
std::map<int, double> Session::combat_curve(Sym, Sym, Sym, std::optional<double>, double) { refuse(); }
OMap<double> Session::run_seconds() { refuse(); }
std::shared_ptr<const Fights> Session::fights() const { refuse(); }

}  // namespace chunksim::costing::dps_bridge

#else

#include <osrs_dps/calc.hpp>
#include <osrs_dps/monsters.hpp>
#include <osrs_dps/scaling.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "costing/activities.hpp"
#include "costing/slayer.hpp"
#include "derive/boosts.hpp"

namespace chunksim::costing::dps_bridge {

const bool kAvailable = true;

namespace {

using osrs_dps::CombatStyle, osrs_dps::DefenceReductions, osrs_dps::Loadout, osrs_dps::RaidInputs, osrs_dps::Target;

// One game tick.
constexpr double kSecondsPerTick = 0.6;
// Ticks lost between one kill and the next: at least one to shift focus to
// another monster, and generally another to close the distance. Applied to
// every kill, boss or not, though a boss's respawn dwarfs it.
constexpr int kRetargetTicks = 2;
// Enforced respawn wait per kill, for a boss.
//
// **Respawn only costs anything when the monster is the scarce thing.** A
// slayer cave holds enough aberrant spectres that the next one is always
// ready; a boss lair holds one, so its timer lands on every kill. Rather than
// read a per-monster timer off the wiki, this takes a flat 15 seconds for
// anything in the export's `bossMonsters` and nothing for everything else -
// which is wrong per boss and about right on average.
constexpr double kBossRespawnSeconds = 15.0;
// Seconds to bank: teleport out, restock food and potions, return. Used for
// everything that is not a boss; see `BOSS_BANKING_FRACTION` for why bosses
// are handled the other way.
constexpr double kBankingSeconds = 120.0;
// A boss's banking cost, as a share of the fight itself.
//
// **Bosses do not get the measured banking model, deliberately.** Working a
// trip out from damage taken needs the damage to be right, and for a boss it
// is not: nobody fights General Graardor without Protect from Melee, and
// overhead prayers are not modelled - the library declines to, matching
// upstream, because some monsters hit through them. Feeding roughly double
// the real damage into a trip length put 10 of 33 bosses below one kill per
// trip and dragged the whole boss half to 0.45 of the wiki's rate.
//
// A share of the fight is the better shape, and the arithmetic agrees: a
// 120-second bank run over a plausible trip is 20% of a 20-second kill, 10%
// of a 100-second one and 12% of a 200-second one - near enough flat across
// the range, because an easier boss buys more kills per trip in proportion to
// how much quicker it dies. 15% sits in the middle of that.
//
// Not fitted to the wiki, and it cannot be: the boss half already sits at
// 0.70 with *no* banking at all, so any fit would be reading the gear gap and
// calling it banking.
constexpr double kBossBankingFraction = 0.15;
// Healing an inventory carries - roughly 15 food at 20 each. Added to the
// player's Hitpoints level to give the damage a trip can absorb before it has
// to end.
constexpr double kInventoryHealing = 300.0;
// The export stores magic damage as a display percentage; the library wants
// upstream's `magic_str`, in tenths of a percent. See the top of this file.
constexpr double kMagicDamageScale = 10;
// Specials assumed landed before the fight proper. Two is a realistic opener
// on a full bar, not a maximum - a longer fight regenerates energy and lands
// more, which this does not model.
constexpr int kOpeningSpecials = 2;

constexpr const char* kStyleNames[fightscripts::kStyles] = {"Melee", "Ranged", "Magic", "Stab", "Slash", "Crush"};
// The three a player trains. The substyles after them serve bosses that need one
// damage type and nothing else.
constexpr Style kOffensiveStyles[] = {Style::Melee, Style::Ranged, Style::Magic};
constexpr Style kMeleeSubstyles[] = {Style::Stab, Style::Slash, Style::Crush};
Sym style_name(Style style) { return intern(kStyleNames[static_cast<std::size_t>(style)]); }

// The skills a boost is looked for in. **`Attack` is absent because the export has
// no `Attack` table**, so a melee attack roll goes unboosted.
constexpr const char* kBoostedSkills[] = {"Strength", "Ranged", "Magic", "Defence"};

struct PrayerTier {
  Style style;
  std::vector<const char*> names;
  int prayer = 0, defence = 0;
  const char* item = nullptr;
};
// Prayer tiers per style, strongest first: `(prayers, prayer level, defence
// level, item required)`. The first tier the player qualifies for wins.
//
// Below the capes, the accuracy and strength prayers are **separate and
// stack**, which is why these are sets rather than single names - a player at
// 40 Prayer runs Ultimate Strength *and* Incredible Reflexes together.
//
// Rigour and Augury are gated on an item rather than only a level, because
// they are unlocked by a scroll that has to be obtained. That makes them
// checkable against what the map reaches, unlike Piety, whose quest
// requirement nothing here records - Piety is granted on level alone, which
// is the one optimistic assumption in this table.
const std::vector<PrayerTier> kPrayerTiers{
    {Style::Melee, {"Piety"}, 70, 70},
    {Style::Melee, {"Chivalry"}, 60, 65},
    {Style::Melee, {"Ultimate Strength", "Incredible Reflexes"}, 34},
    {Style::Melee, {"Superhuman Strength", "Improved Reflexes"}, 16},
    {Style::Melee, {"Burst of Strength", "Clarity of Thought"}, 7},
    {Style::Ranged, {"Rigour"}, 74, 0, "Dexterous prayer scroll"},
    {Style::Ranged, {"Eagle Eye"}, 44},
    {Style::Ranged, {"Hawk Eye"}, 26},
    {Style::Ranged, {"Sharp Eye"}, 8},
    {Style::Magic, {"Augury"}, 77, 0, "Arcane prayer scroll"},
    {Style::Magic, {"Mystic Might"}, 45},
    {Style::Magic, {"Mystic Lore"}, 27},
    {Style::Magic, {"Mystic Will"}, 9},
};

// The strongest standard-spellbook attack spell at each Magic level. Without
// one a magic loadout has **no max hit at all** and the library refuses it -
// which is how magic silently priced nothing at all until this table existed.
//
// Runes are not checked. A map holding a magic weapon is assumed to be able
// to cast with it, which is the optimistic direction and the one assumption
// here that is not gated on reachability. Elemental spells resolve by tier
// inside the library anyway, so naming the tier is what matters, not the
// element.
constexpr std::pair<int, const char*> kSpellTiers[] = {
    {95, "Fire Surge"}, {85, "Water Surge"}, {75, "Fire Wave"},  {65, "Water Wave"},  {59, "Fire Blast"},
    {47, "Water Blast"}, {35, "Fire Bolt"},  {23, "Water Bolt"}, {13, "Fire Strike"}, {1, "Wind Strike"}};

// The wilderness weapons, whose bonus is worth +50% damage and is gated on
// **two** things the export cannot express: being in the wilderness, and the
// weapon being charged.
//
// The export carries charge state *in the name* - `Webweaver bow` and
// `Webweaver bow (u)` are separate entries with **identical stats** - where
// the library carries it as `Loadout.weapon_version`. Identical stats mean
// `bis` picks between them on a tie, and it picked the uncharged one; the
// library's special case then never fired, because its name list holds only
// `Webweaver bow`. Translating the suffix into `weapon_version` is what makes
// the two models agree, and it is only done when the charged form is
// genuinely reachable - a map holding only the uncharged one keeps it.
const Names kWildernessWeapons{"Craw's bow",       "Webweaver bow",      "Viggora's chainmace",
                               "Ursine chainmace", "Thammaron's sceptre", "Accursed sceptre"};
// The uncharged suffix the export appends. Not a general rule - only the
// weapons above have a charge state this library models.
constexpr std::string_view kUnchargedSuffix = " (u)";

// Bosses that are not soloable, and whose kill time is therefore not a number
// this module should produce. The wiki's rates for these describe a *team*,
// so comparing against them is meaningless too. Curated: nothing in the
// export marks group content.
const Names kGroupBosses{"Nex", "Corporeal Beast", "The Nightmare", "Verzik Vitur", "Tekton", "Great Olm",
                         "Nylocas Vasilias", "Pestilent Bloat", "Sotetseg", "Xarpus", "Maiden of Sugadinti"};

// Which melee damage type each export attack bonus corresponds to. Ordered,
// because a weapon with equal bonuses resolves to the first.
// Version suffixes that mark a **stage of one fight** rather than an
// alternative monster. The distinction matters because `best_kill` resolves
// an ambiguous name by taking the fastest version, which is right for
// substitutable monsters - kill whichever `Cave bug` is easier - and wrong
// for these, where you fight every one of them in sequence and pricing the
// softest phase under-reports the whole kill.
//
// Nothing in the data marks the difference: the library's `Target.phase` is
// unpopulated for all 2,907 entries and the four `Abyssal Sire` phases carry
// identical hitpoints and defence, so the version *string* is the only
// signal there is. On the real export this catches 13 of 284 ambiguous names
// - a small share, but every one of them is a boss, which is where an
// estimate spends its hours.
constexpr std::string_view kSequentialVersions[] = {"phase", "stage", "wave", "delve", "enraged", "transition"};

int level_of(const SkillLevels& levels, const char* skill, int floor = 1) {
  const int* held = levels.find(intern(skill));
  return held != nullptr ? *held : floor;
}

// The best temporary boost, prayer and spell a map allows, and what a special
// attack weapon opens with.
struct Kit {
  // Skill -> levels gained, as `boosts::combat_boost` finds them.
  OMap<int> boosts;
  // Style name -> the prayers to run. See `kPrayerTiers`.
  OMap<std::vector<Sym>> prayers;
  // The strongest castable standard-book spell, or `""` for none.
  std::string spell;
  // Defence draining the map can bring, already counted in specials.
  std::optional<DefenceReductions> reductions;
  // The Wilderness weapons this map can hold charged. See `charged_form`.
  std::unordered_set<Sym> charged;
  // Monsters the map places in the wilderness, which is half of what gates
  // the wilderness weapons' +50%. See `wilderness_monsters`.
  std::unordered_set<Sym> wilderness;
  int boost(const char* skill) const {
    const int* held = boosts.find(intern(skill));
    return held != nullptr ? *held : 0;
  }
};

// Whether a chunk id names a region inside the wilderness.
//
// A chunk id is an OSRS region id, so the coordinates fall straight out of
// it. See `_WILDERNESS_REGION_X`.
bool in_wilderness(std::string_view chunk) {
  if (chunk.empty() || !std::ranges::all_of(chunk, [](char c) { return c >= '0' && c <= '9'; })) return false;
  std::int64_t region = 0;  // not `long`, which is 32 bits on Windows
  for (const char c : chunk) region = std::min(region * 10 + (c - '0'), std::int64_t{1} << 40);
  const std::int64_t x = region >> 8, y = region & 255;
  return x >= 46 && x < 53 && y >= 55 && y < 63;
}

// Every monster the map places inside the wilderness.
//
// `SourceIndex.monsters` keys each monster's locations as `"{chunk}-{section}"`,
// so this is the chunk half of those keys run through `in_wilderness`. A
// monster placed in several chunks counts if *any* of them is in the
// wilderness, since that is where someone chasing its drop would go.
std::unordered_set<Sym> wilderness_monsters(const SourceIndex& index) {
  std::unordered_set<Sym> found;
  for (const auto& [monster, places] : index.monsters)
    for (const auto& [key, _] : places) {
      const std::string_view place = str(key);
      if (in_wilderness(place.substr(0, place.find('-')))) {
        found.insert(monster);
        break;
      }
    }
  return found;
}

// The boosts, prayers, spell and defence draining this map can bring.
//
// `items` is `ChallengeResult.available_items` and `source_index` the
// `SourceIndex` - the same pair `boosts` takes, and for the same reason:
// the narrower `SourceIndex.items` omits anything obtainable only by making
// it, which silently loses boosts that are baked rather than dropped.
Kit assemble_kit(const ChunkInfo& info, const SkillLevels& levels, const SourceTable& items, const SourceIndex& index) {
  Kit kit;
  for (const char* skill : kBoostedSkills)
    kit.boosts[intern(skill)] =
        static_cast<int>(boosts::combat_boost(info, intern(skill), level_of(levels, skill), items, index));
  for (const PrayerTier& tier : kPrayerTiers) {
    const Sym style = style_name(tier.style);
    if (kit.prayers.contains(style) || level_of(levels, "Prayer") < tier.prayer || level_of(levels, "Defence") < tier.defence) continue;
    if (tier.item != nullptr && !items.contains(intern(tier.item))) continue;
    for (const char* name : tier.names) kit.prayers[style].push_back(intern(name));
  }
  const int magic = level_of(levels, "Magic") + kit.boost("Magic");
  for (const auto& [level, name] : kSpellTiers)
    if (magic >= level) {
      kit.spell = name;
      break;
    }
  const auto held = [&](const char* weapon) { return items.contains(intern(weapon)); };
  const auto specials = [&](const char* weapon) { return held(weapon) ? kOpeningSpecials : 0; };
  if (held("Elder maul") || held("Dragon warhammer") || held("Arclight") || held("Emberlight") || held("Accursed sceptre"))
    kit.reductions = DefenceReductions{.accursed = held("Accursed sceptre"),
                                       .elder_maul = specials("Elder maul"),
                                       .dragon_warhammer = specials("Dragon warhammer"),
                                       .arclight = specials("Arclight"),
                                       .emberlight = specials("Emberlight")};
  for (const auto& [name, _] : items)
    if (kWildernessWeapons.contains(name)) kit.charged.insert(name);
  kit.wilderness = wilderness_monsters(index);
  return kit;
}

// `name`'s charged form, where it is an uncharged weapon the map can charge.
Sym charged_form(Sym name, const Kit& kit) {
  const std::string_view text = str(name);
  if (!text.ends_with(kUnchargedSuffix)) return kNoSym;
  const Sym base = intern(text.substr(0, text.size() - kUnchargedSuffix.size()));
  return kWildernessWeapons.contains(base) && kit.charged.contains(base) ? base : kNoSym;
}

// One monster, priced: how long a kill takes and what did the killing.
//
// `monster` is the library's own key, which may carry a `#version` suffix
// the caller's name did not - see `match`. `style` names the BiS style that
// won, since the fastest of the three is what someone would actually use.
struct KillEstimate {
  std::string monster;
  // The style that won; of a scripted kill, its last phase's.
  Style style = Style::Melee;
  double ttk = 0;
  bool exact = true, scripted = false;
  // Damage the monster deals to the player per second of fighting, from the
  // library's reverse calculation. This is what makes the banking half of
  // the overhead a measurement rather than a guess.
  double damage_taken = 0;
  // Whether the export calls this a boss, which is what decides if a
  // respawn timer is on the critical path. See `BOSS_RESPAWN_SECONDS`.
  bool is_boss = false;
  // The winning loadout's attack speed in ticks, already carrying its
  // stance. Drives the tick quantisation in `overhead`.
  std::int64_t attack_speed = 4;
  // The target's health. **Carried here rather than looked up again**, so
  // that anything multiplying a kill rate by hitpoints uses the health of
  // the version that was actually simulated. `Wolf` has several versions
  // and the wiki's first row is not necessarily the one the library fought.
  double hitpoints = 0;

  double cycle_seconds() const { return static_cast<double>(attack_speed) * kSecondsPerTick; }
  // Fighting time lost to the attack cycle not dividing the kill.
  //
  // **The game runs on ticks and a weapon fires on its own cadence**, so a
  // kill does not end when the last point of health goes: it ends on the
  // attack that took it, and nothing can happen until the next cycle comes
  // round. A four-tick weapon acts every 2.4 seconds whatever the target
  // is doing, so a kill is always a whole number of cycles long.
  //
  // **One caveat, because it flatters this number slightly.** `ttk` is a
  // *mean* over kills that each already took a whole number of attacks, so
  // rounding the mean up is not the same as rounding each kill up - it
  // overstates by up to half a cycle. That bias is left in knowingly: it
  // stands in for the walking between spawns that nothing else here
  // charges for, and the measured spread is better with it than without
  // (mean absolute log ratio 0.81 against 0.85).
  double tick_waste() const {
    const double cycle = cycle_seconds();
    if (cycle <= 0 || ttk <= 0) return 0.0;
    return std::ceil(ttk / cycle) * cycle - ttk;
  }
  // Seconds of not-fighting this kill costs.
  //
  // Every kill pays the same two small mechanical costs first: `tick_waste`
  // for the attack cycle it cannot start early, and `RETARGET_TICKS` for
  // shifting focus to the next monster. Neither depends on what is being
  // killed, and together they are most of a trash mob's whole overhead.
  //
  // Then respawn plus banking, and **banking is worked out two different
  // ways and which one applies is the interesting part**.
  //
  // *A boss* pays `BOSS_RESPAWN_SECONDS` for its timer, since its lair
  // holds one of it, plus `BOSS_BANKING_FRACTION` of the fight. It does
  // **not** use the damage measurement below: that needs the damage to be
  // right, and for a boss it is not, because overhead prayers are not
  // modelled and nobody fights one without them.
  //
  // *Everything else* pays no respawn - there is always another spectre in
  // the cave - and a banking cost amortised over a trip. A trip ends when
  // damage taken exhausts what the player can absorb, so it yields
  // `health_pool / (damage_taken * ttk)` kills and each carries its share
  // of one bank run. That reduces to `banking * damage_per_kill /
  // health_pool`: **the banking cost is proportional to the damage a kill
  // costs you**. A rat that never lands a hit needs no trip at all and
  // gets nothing.
  //
  // The two branches meet in the middle rather than clashing: a boss's
  // share-of-the-fight works out at 10-20% across the whole range of kill
  // times, which is what the damage model would give if its damage input
  // were trustworthy.
  double overhead(double health_pool = kInventoryHealing + 99.0, double banking = kBankingSeconds) const {
    const double mechanical = tick_waste() + kRetargetTicks * kSecondsPerTick;
    if (is_boss) return mechanical + kBossRespawnSeconds + kBossBankingFraction * ttk;
    const double damage_per_kill = damage_taken * ttk;
    if (damage_per_kill <= 0 || health_pool <= 0) return mechanical;
    return mechanical + banking * damage_per_kill / health_pool;
  }
  // Kills per hour: this kill's fighting time plus its overhead.
  //
  // `overhead` overrides the computed one, for callers comparing models.
  double kills_per_hour(std::optional<double> overhead = {}) const {
    const double cycle = ttk + (overhead ? *overhead : this->overhead());
    return cycle > 0 ? 3600.0 / cycle : 0.0;
  }
  // How `monster` was reached from the requested name: `exact` when the
  // library indexed that name itself, `variant` when the name was ambiguous
  // and the easiest version was chosen. Mirrors `heuristics`'s habit of
  // recording how a join was made rather than only its result.
  Sym match() const { return intern(scripted ? "scripted" : exact ? "exact" : "variant"); }
};

using Kills = std::vector<std::pair<Style, KillEstimate>>;
using Candidates = std::vector<const Target*>;

using Loadouts = std::vector<std::pair<Style, Loadout>>;

// Everything a fight's outcome can depend on, bar where the monster stands.
// **Of the items only the charged form of something worn is in it**: another
// reachable potion that is not the best one changes no fight.
std::string fight_signature(const OMap<Sym>& picks, const SkillLevels& levels, const Kit& kit) {
  std::string key;
  const auto add = [&](std::string_view text) { key.append(text).push_back('\x1f'); };
  std::vector<std::string> rows;
  const auto flush = [&] {
    std::ranges::sort(rows);
    for (const std::string& row : rows) add(row);
    rows.clear();
    add("");
  };
  for (const auto& [slot, name] : picks) rows.push_back(str(slot) + "\x1e" + str(name));
  flush();
  for (const auto& [skill, level] : levels) rows.push_back(str(skill) + "\x1d" + std::to_string(level));
  flush();
  for (const auto& [skill, boost] : kit.boosts) rows.push_back(str(skill) + "\x1d" + std::to_string(boost));
  flush();
  for (const auto& [style, names] : kit.prayers)
    for (const Sym name : names) rows.push_back(str(style) + "\x1e" + str(name));
  flush();
  add(kit.spell);
  if (const auto& r = kit.reductions)
    for (const std::int64_t part : {std::int64_t{r->accursed}, r->elder_maul, r->dragon_warhammer, r->arclight, r->emberlight})
      add(std::to_string(part));
  add("");
  for (const auto& [_, name] : picks)
    if (const Sym base = charged_form(name, kit); base != kNoSym) rows.push_back(str(base));
  flush();
  return key;
}

// One style's worn set, or nothing where the map fills no slot of it.
std::optional<Loadout> build_loadout(const ChunkInfo& info, const OMap<Sym>& picks, const SkillLevels& levels, const Kit& kit,
                                     Style style) {
  const std::string prefix = std::string(kStyleNames[static_cast<std::size_t>(style)]) + "-";
  OMap<Sym> worn;  // slot -> item
  for (const auto& [key, name] : picks)
    if (str(key).starts_with(prefix)) worn[intern(std::string_view(str(key)).substr(prefix.size()))] = name;
  if (worn.empty()) return std::nullopt;
  for (auto& [_, name] : worn)
    if (const Sym base = charged_form(name, kit); base != kNoSym) name = base;

  static const Sym weapon_slot = intern("weapon"), two_handed_slot = intern("2h");
  Loadout loadout;
  const Equip* weapon = nullptr;
  Sym weapon_pick = kNoSym;
  for (const auto& [slot, name] : worn) {
    if (name == kNoSym || str(name).empty()) continue;
    if (slot == weapon_slot || (slot == two_handed_slot && weapon_pick != weapon_slot)) weapon_pick = slot;
    const Equip* entry = info.equipment().find(name);
    if (entry == nullptr) continue;
    const auto num = [&](Stat stat) { return static_cast<std::int64_t>((*entry)[stat]); };
    loadout.bonuses += {.attack_stab = num(Stat::AttackStab), .attack_slash = num(Stat::AttackSlash),
                        .attack_crush = num(Stat::AttackCrush), .attack_magic = num(Stat::AttackMagic),
                        .attack_ranged = num(Stat::AttackRanged), .defence_stab = num(Stat::DefenceStab),
                        .defence_slash = num(Stat::DefenceSlash), .defence_crush = num(Stat::DefenceCrush),
                        .defence_magic = num(Stat::DefenceMagic), .defence_ranged = num(Stat::DefenceRanged),
                        .melee_strength = num(Stat::MeleeStrength), .ranged_strength = num(Stat::RangedStrength),
                        .magic_damage = static_cast<double>(num(Stat::MagicDamage)) * kMagicDamageScale,
                        .prayer = num(Stat::Prayer)};
  }
  const Sym weapon_name = weapon_pick != kNoSym ? *worn.find(weapon_pick) : kNoSym;
  if (weapon_name != kNoSym) weapon = info.equipment().find(weapon_name);

  const double stated = weapon != nullptr ? (*weapon)[Stat::AttackSpeed] : 4;
  const std::int64_t base_speed = stated > 0 ? static_cast<std::int64_t>(stated) : 4;
  const bool ranged = style == Style::Ranged, magic = style == Style::Magic;
  loadout.attack_speed = std::max<std::int64_t>(1, base_speed + (ranged ? -1 : 0));
  loadout.two_handed = weapon != nullptr && weapon->slot == two_handed_slot;
  if (ranged) {
    loadout.style = CombatStyle::Ranged;
  } else if (magic) {
    loadout.style = CombatStyle::Magic;
  } else {
    // The attack a melee weapon is best at; the first named on a tie.
    const auto bonus = [&](Stat stat) { return weapon != nullptr ? (*weapon)[stat] : 0.0; };
    loadout.style = CombatStyle::Stab;
    double best = bonus(Stat::AttackStab);
    if (bonus(Stat::AttackSlash) > best) loadout.style = CombatStyle::Slash, best = bonus(Stat::AttackSlash);
    if (bonus(Stat::AttackCrush) > best) loadout.style = CombatStyle::Crush;
  }
  loadout.levels = {.attack = level_of(levels, "Attack"),
                    .strength = level_of(levels, "Strength") + kit.boost("Strength"),
                    .defence = level_of(levels, "Defence") + kit.boost("Defence"),
                    .ranged = level_of(levels, "Ranged") + kit.boost("Ranged"),
                    .magic = level_of(levels, "Magic") + kit.boost("Magic"),
                    .hitpoints = level_of(levels, "Hitpoints", 10),
                    .prayer = level_of(levels, "Prayer")};
  // A boost sharpens a spell but does not raise the tier it casts at.
  loadout.base_magic = level_of(levels, "Magic");
  loadout.stance = ranged ? "Rapid" : magic ? "Accurate" : "Aggressive";
  // A melee substyle is not a key the prayers are held under, so it fights
  // without one. Kept: it is what the Python does.
  if (const auto* names = kit.prayers.find(style_name(style)))
    for (const Sym name : *names) loadout.prayers.insert(str(name));
  if (magic) loadout.spell = kit.spell;
  // **The export's item names lag the wiki's**, and the library refuses an old
  // spelling rather than quietly dropping its effect - which here reads as a
  // style that cannot fight. Translated on the way in and nowhere else: the
  // export is keyed by its own spelling.
  for (const auto& [_, name] : worn) loadout.worn.insert(osrs_dps::current_item_name(str(name)));
  if (weapon_name != kNoSym) {
    loadout.weapon_name = osrs_dps::current_item_name(str(weapon_name));
    if (kWildernessWeapons.contains(weapon_name)) loadout.weapon_version = "Charged";
  }
  return loadout;
}

// A `Loadout` per offensive style, from `BisResult.picks`.
//
// `picks` is keyed `"{style}-{slot}"`, so each style's worn set is every
// pick whose key starts with it. Slots the map cannot fill are simply
// absent, which is a thinner set rather than an error - an early chunk with
// no magic weapon should price a magic kill badly, not refuse to price it.
//
// `levels` is `estimate.infer_levels`'s floor, so an unproven skill reads as
// level 1 and the kill comes out slow. That is the conservative direction.
//
// `kit` adds the prayers, potion boosts and spell the map can reach. Without
// one the loadouts are bare gear, which is a *far* slower fight than anyone
// actually has - see `Kit`.
//
// **Also builds `MELEE_SUBSTYLES`' three loadouts, when `picks` carries
// them** - `Stab`/`Slash`/`Crush`, each ranked on its own attack bonus
// rather than the best of the three. `derived.bis.picks` always has the
// keys; every caller before `costing/moons` simply had nothing that
// needed them, so this is silent for everyone else.
Loadouts build_loadouts(const ChunkInfo& info, const OMap<Sym>& picks, const SkillLevels& levels, const Kit& kit = {}) {
  Loadouts found;
  const auto add = [&](Style style) {
    if (auto loadout = build_loadout(info, picks, levels, kit, style)) found.emplace_back(style, std::move(*loadout));
  };
  std::ranges::for_each(kOffensiveStyles, add);
  std::ranges::for_each(kMeleeSubstyles, add);
  return found;
}

// `loadout` with the fight's circumstances set.
//
// Both are properties of *where and why* the fight happens rather than of
// the gear, which is why they are applied per monster rather than baked in
// when the loadout is built: the same bow is worth half as much again
// against a wilderness boss as against anything else.
Loadout with_buffs(Loadout loadout, bool on_task, bool wilderness) {
  loadout.buffs.on_slayer_task = on_task;
  loadout.buffs.in_wilderness = wilderness;
  return loadout;
}

// One kit's loadouts, armed for a circumstance the first time it is met - which
// is a write, so **one that several threads will fight with is armed for all of
// them first**: see `ready`.
struct Armoury {
  Loadouts plain;
  mutable std::array<Loadouts, 4> buffed;  // by [on task][in the Wilderness]
  const Loadouts& armed(bool on_task, bool wilderness) const {
    if (!on_task && !wilderness) return plain;
    Loadouts& held = buffed[(on_task ? 2u : 0u) + (wilderness ? 1u : 0u)];
    if (held.empty())
      for (const auto& [style, loadout] : plain) held.emplace_back(style, with_buffs(loadout, on_task, wilderness));
    return held;
  }
  void ready() const {
    for (const bool on_task : {false, true})
      for (const bool wilderness : {false, true}) armed(on_task, wilderness);
  }
};

const KillEstimate* quickest(const Kills& kills) {
  const KillEstimate* best = nullptr;
  for (const auto& [_, kill] : kills)
    if (best == nullptr || kill.ttk < best->ttk) best = &kill;
  return best;
}

struct Fight {
  bool on_slayer_task = false, wilderness = false, boss = false, prefer_damage = false;
  std::optional<RaidInputs> raid;
  std::optional<DefenceReductions> reductions;
};

// Who counts as a slayer monster and who as a boss, by the export's own lists.
struct Lists {
  std::unordered_set<Sym> slayer, bosses;
};
// `name` met wherever `kit`'s map keeps it.
Fight fight_against(Sym name, const Kit& kit, const Lists& lists) {
  return {.on_slayer_task = lists.slayer.contains(name), .wilderness = kit.wilderness.contains(name),
          .boss = lists.bosses.contains(name), .raid = {}, .reductions = kit.reductions};
}

// One `Phase`'s own contribution to a scripted kill's total time.
//
// `kill` is `phase.target` priced as a whole fight from full health, so
// `target.hitpoints / kill.ttk` is this phase's own damage-per-second - the
// figure `Phase.hp_share` divides. `None` only when the phase genuinely
// cannot be damaged, which `kills_by_style` would already have refused
// upstream by returning no kill at all.
std::optional<double> phase_seconds(const Phase& phase, const Target& target, const KillEstimate& kill) {
  if (kill.ttk <= 0 || target.hitpoints <= 0) return std::nullopt;
  const auto hitpoints = static_cast<double>(target.hitpoints);
  const double base_dps = hitpoints / kill.ttk;
  const double phase_hp = hitpoints * phase.hp_share;
  if (phase.reduced_seconds <= 0) return phase_hp / base_dps + phase.idle_seconds;
  const double reduced_rate = base_dps * phase.reduced_dps_fraction;
  const double reduced_damage = reduced_rate * phase.reduced_seconds;
  if (reduced_damage >= phase_hp) {
    if (reduced_rate <= 0) return std::nullopt;
    return phase_hp / reduced_rate + phase.idle_seconds;
  }
  const double remaining = phase_hp - reduced_damage;
  return phase.reduced_seconds + remaining / base_dps + phase.idle_seconds;
}

// What gates a real kill beyond the fight itself, where it is a function of the
// fight's own seconds.
const Lut<double (*)(double)>& simple_gated_corrections() {
  static const Lut<double (*)(double)> kCorrections{
      {"Hespori", hespori::effective_seconds},          {"Giant Mole", giant_mole::effective_seconds},
      {"Duke Sucellus", duke_sucellus::effective_seconds}, {"Vorkath", vorkath::effective_seconds},
      {"Nex", nex::effective_seconds},                  {"Zalcano", zalcano::effective_seconds}};
  return kCorrections;
}
// `seconds` a kill of `name`, corrected; nothing for a boss needing no correction.
std::optional<double> corrected(Sym name, double seconds) {
  const auto* correction = simple_gated_corrections().find(name);
  return correction != nullptr ? std::optional((*correction)(seconds)) : std::nullopt;
}

// How long a target takes in each kind of run, whose scaling differs.
struct RunKills {
  KillSeconds theatre, chambers, challenge, tombs, waves;
};
// Every run those kills can finish, never quicker than the pace somebody has published for it.
OMap<double> floored_runs(const RunKills& kills) {
  OMap<double> found;
  const auto floored = [&](const char* place, const std::optional<Encounter>& run, double floor) {
    if (run) found[intern(place)] = std::max(run->seconds(), floor);
  };
  const auto published = [](const char* raid) { return *raids::published_seconds().find(intern(raid)); };
  floored(raids::kTheatre, theatre::run(theatre::kNormal, kills.theatre), published(raids::kTheatre));
  floored(raids::kChambers, xeric::run(xeric::kNormal, kills.chambers), published(raids::kChambers));
  floored(raids::kChallengeMode, xeric::run(xeric::kChallenge, kills.challenge), xeric::kChallengeWorldRecordSeconds);
  floored(raids::kTombs, tombs::run(tombs::kGuideRaidLevel, kills.tombs), published(raids::kTombs));
  for (const char* variant : {tzhaar::kFightCaves, tzhaar::kInferno})
    floored(variant, tzhaar::run(variant, kills.waves), tzhaar::run_seconds(variant, {}));
  floored(colosseum::kFortisColosseum, colosseum::run(kills.waves), colosseum::kPublishedSeconds);
  return found;
}

}  // namespace

struct Index {
  osrs_dps::MonsterIndex monsters;
  // `Name#version` under `Name`, less a name whose versions are one fight's
  // successive forms.
  std::unordered_map<std::string_view, Candidates> versions;

  Index() : Index(osrs_dps::load_monsters()) {}
  explicit Index(std::vector<Target> targets) : Index(osrs_dps::MonsterIndex(std::move(targets))) {}
  Index(const Index&) = delete;  // `versions` points into `monsters`
  Index& operator=(const Index&) = delete;
  const std::vector<Target>& all() const { return monsters.all(); }
  Candidates candidates(std::string_view name) const {
    if (const Target* exact = monsters.get(name)) return {exact};
    const auto at = versions.find(name);
    return at == versions.end() ? Candidates{} : at->second;
  }

 private:
  explicit Index(osrs_dps::MonsterIndex held) : monsters(std::move(held)) {
    std::unordered_set<std::string_view> sequential;
    for (const Target& target : all()) {
      if (!target.identity->versioned) continue;
      versions[target.bare()].push_back(&target);
      std::string lowered = target.identity->version;
      std::ranges::transform(lowered, lowered.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
      if (std::ranges::any_of(kSequentialVersions, [&](std::string_view marker) { return lowered.contains(marker); }))
        sequential.insert(target.bare());
    }
    for (const std::string_view name : sequential) versions[name].clear();
  }
};

std::shared_ptr<const Index> load_index() { return std::make_shared<const Index>(); }

// Level -> kills an hour, and the health each is worth: a curve before any cap.
using RawCurve = std::map<int, std::pair<double, double>>;

struct Fights {
  std::string signature;
  std::unordered_set<Sym> wilderness;
  OMap<Rate> monsters;
  OMap<OMap<SlayerTask>> tasks;
  OMap<std::unordered_set<Sym>> candidates;  // master -> what its tasks could be here
  struct Priced {
    Style style;
    double kills_per_hour, hitpoints;
    Sym match;
  };
  std::unordered_map<Sym, std::vector<Priced>> combat;
  std::map<std::tuple<Sym, Sym, Sym>, RawCurve> curves;
};

namespace {

// `found[i] = make(i)`, in handfuls over whatever threads there are. **What the
// fights are is settled before any is fought and what they come to is read back
// in order**, so an answer never says how many threads it took.
template <class T, class F>
std::vector<T> fought_apart(const Spread& spread, std::size_t count, F make) {
  constexpr std::size_t kHandful = 8;
  std::vector<T> found(count);
  if (!spread || count <= kHandful) {
    for (std::size_t i = 0; i < count; ++i) found[i] = make(i);
  } else {
    spread((count + kHandful - 1) / kHandful, [&](std::size_t piece) {
      for (std::size_t i = piece * kHandful; i < std::min(count, (piece + 1) * kHandful); ++i) found[i] = make(i);
    });
  }
  return found;
}

// The best kill in each style across `candidates`, first found first.
Kills kills_by_style(const Armoury& armoury, std::string_view name, const Candidates& candidates, const Fight& how,
                     const fightscripts::Styles& styles = {}) {
  Kills best;
  const Loadouts& armed = armoury.armed(how.on_slayer_task, how.wilderness);
  std::vector<const Loadout*> chosen;
  std::vector<Style> in_style;  // the style each of them is for
  for (const auto& [style, loadout] : armed) {
    if (styles && !std::ranges::contains(*styles, style)) continue;
    chosen.push_back(&loadout);
    in_style.push_back(style);
  }
  if (chosen.empty()) return best;
  for (const Target* target : candidates) {
    Target scaled;
    const Target* met = target;
    if ((how.on_slayer_task && !target->is_slayer_monster) || how.raid || how.reductions) {
      scaled = *target;
      if (how.on_slayer_task) scaled.is_slayer_monster = true;
      if (how.raid || how.reductions) {
        RaidInputs inputs = how.raid.value_or(RaidInputs{});
        if (how.reductions) inputs.defence_reductions = *how.reductions;
        scaled = osrs_dps::scale(std::move(scaled), inputs);
      }
      met = &scaled;
    }
    // Every style at once, because the calculator is quicker at several than at each.
    const auto results = osrs_dps::dps_each(chosen, *met);
    for (std::size_t i = 0; i < chosen.size(); ++i) {
      if (!results[i]) continue;  // a fight it does not model
      const osrs_dps::DpsResult& result = *results[i];
      const Style style = in_style[i];
      const Loadout& loadout = *chosen[i];
      if (result.dps <= 0 || result.expected_ttk <= 0) continue;
      const KillEstimate found{.monster = target->name(),
                               .style = style,
                               .ttk = result.expected_ttk,
                               .exact = target->name() == name,
                               .damage_taken = osrs_dps::damage_taken_per_second(loadout, *met),
                               .is_boss = how.boss,
                               .attack_speed = loadout.attack_speed,
                               .hitpoints = static_cast<double>(met->hitpoints)};
      const auto score = [&](const KillEstimate& kill) {
        return how.prefer_damage ? kill.kills_per_hour() * kill.hitpoints : -kill.ttk;
      };
      const auto standing = std::ranges::find(best, style, &Kills::value_type::first);
      if (standing == best.end()) best.emplace_back(style, found);
      else if (score(found) > score(standing->second)) standing->second = found;
    }
  }
  return best;
}

// `script` priced against `candidates` - the same `(key, Target)` pairs
// `best_kill` was already handed for this boss's bare name - falling back
// to `index` for a phase `candidates` was never going to hold.
//
// **Usually reuses `candidates` rather than re-resolving the index**,
// because `candidate_targets(index, "Alchemical Hydra", versions)` already
// returns all four `#Serpentine`/`#Electric`/`#Fire`/`#Extinguished`
// entries - every key a `Phase.target` could name, since every phase's
// target shares the boss's own name prefix. **`costing/sire` is the
// exception**: its lung phase is fought against `Respiratory system`, a
// genuinely different monster with its own drop table, not an
// `Abyssal Sire#...` key - `candidate_targets(index, "Abyssal Sire", ...)`
// was never going to include it, because it is scoped to `"Abyssal
// Sire"`'s own name and versions by design. `index`, when given, is
// checked for exactly that case: a phase target absent from `candidates`
// but present in the library under its own bare name. A phase missing from
// *both* is refused rather than silently skipped, the same all-or-nothing
// rule `encounter.build` states for a raid room.
//
// Each phase gets its own style choice via `kills_by_style` on a
// single-entry candidate list - forcing the search onto exactly that
// phase's stats, which is what makes a form-swapping boss like Zulrah
// priceable per form rather than once for the whole fight.
//
// **Calls `kills_by_style` directly, never `best_kill`.** A phase whose
// `target` happens to equal the script's own `name` is not a hypothetical -
// `costing/nightmare`'s one phase is priced against `"Phosani's
// Nightmare"`, exactly the string `SCRIPTS` is keyed on - and `best_kill`
// checks `SCRIPTS` before anything else. Calling back into it here would
// recurse into this same function forever the day such a boss existed;
// calling the style search underneath it instead is both the fix and the
// right layer, since all this loop ever wanted from `best_kill` was "try
// every style, keep the fastest."
std::optional<KillEstimate> scripted_kill(const FightScript& script, const Armoury& armoury, const Index& index, const Fight& how) {
  double total_seconds = 0.0, total_hp = 0.0, weighted_damage_taken = 0.0;
  KillEstimate whole{.monster = script.name, .scripted = true, .is_boss = how.boss};
  // Off task and out of the Wilderness: a script is priced on the kit alone.
  const Fight plain{.boss = how.boss, .raid = {}, .reductions = how.reductions};
  for (const Phase& phase : script.phases) {
    const Target* target = index.monsters.get(phase.target);
    if (target == nullptr) return std::nullopt;
    const Kills styled = kills_by_style(armoury, phase.target, {target}, plain, phase.styles);
    const KillEstimate* kill = quickest(styled);
    if (kill == nullptr) return std::nullopt;
    const auto priced = phase_seconds(phase, *target, *kill);
    if (!priced || *priced <= 0) return std::nullopt;
    total_seconds += *priced;
    const double phase_hp = static_cast<double>(target->hitpoints) * phase.hp_share;
    total_hp += phase_hp;
    weighted_damage_taken += kill->damage_taken * phase_hp;
    whole.style = kill->style;
    whole.attack_speed = kill->attack_speed;
  }
  if (total_seconds <= 0 || total_hp <= 0) return std::nullopt;
  whole.ttk = total_seconds;
  whole.damage_taken = weighted_damage_taken / total_hp;
  whole.hitpoints = total_hp;
  return whole;
}

// The fastest way to kill `name` with the gear on offer, or `None`.
//
// Fastest across **both** axes: which BiS style to use, and - when the name
// was ambiguous - which version of the monster. Trying all three styles is
// not a nicety: a monster's defences are wildly uneven, and Zulrah's magma
// form takes **nothing** from melee while answering ranged normally. Picking
// a style up front would price a fight nobody would choose to have.
//
// **A scripted boss is priced by its script first.** `SCRIPTS` names every
// boss `costing/fightscripts` knows is not one damage race - the
// Alchemical Hydra swaps its whole stat block four times in a kill, and
// "which version resolves fastest" is the wrong question to ask about it.
// `_scripted_kill` reuses this same function per phase, on that phase's own
// single-key candidate list, so the ordinary style search still runs - just
// once per phase instead of once for the whole fight. `candidates` still has
// to be passed for a scripted boss: it is where each phase's own `Target` is
// read from, and an empty or stale one is refused exactly as it is below.
// **`index`, when given, is `_scripted_kill`'s fallback** for a phase whose
// target is not merely a version of `name` - `costing/sire`'s lung
// phase fights `Respiratory system`, a wholly different monster, so
// `candidates` (scoped to `"Abyssal Sire"`'s own versions) never carries
// it. Every real caller in this module already has a `MonsterIndex` in
// scope and passes it through; `None` is only for a caller (or a test) that
// knows every phase it will ever ask about shares the boss's own prefix.
//
// `reductions` drains the target's defence before any of that, which is the
// difference between a plausible boss time and a nonsensical one - defence
// drives accuracy, and accuracy drives everything.
//
// `None` means no combination produced a kill: an empty `candidates`, a
// loadout that cannot damage the target (`dps == 0`, which the library
// reports with `expected_ttk == 0`), or every pairing refused as
// `Unsupported`. All three are "do not price this", not "price it at zero".
std::optional<KillEstimate> best_kill(const Armoury& armoury, Sym name, const Candidates& candidates, const Index& index,
                                      const Fight& how) {
  if (const FightScript* script = fightscripts::scripts().find(name)) return scripted_kill(*script, armoury, index, how);
  const Kills found = kills_by_style(armoury, str(name), candidates, how);
  const KillEstimate* best = quickest(found);
  return best != nullptr ? std::optional(*best) : std::nullopt;
}

// Kills-per-hour for `monsters`, as `Rate`s ready to merge.
//
// Returns only what it could price. A monster missing from the result is one
// the caller should leave to the scraped rate or the default - this never
// substitutes a guess, because a wrong kill time is indistinguishable from a
// right one once it reaches a total. `GROUP_BOSSES` are skipped for that
// reason: a solo kill time for team content is not a number worth having.
//
// The `Rate.source` is `dps`, and `Rate.match` carries `KillEstimate.match`
// so an estimate can show which numbers rest on a variant choice.
OMap<Rate> price_monsters(const Armoury& armoury, const Index& index, const Kit& kit, const std::vector<Sym>& names,
                          const Lists& lists, std::optional<double> overhead = {}, const Spread& spread = {}) {
  OMap<Rate> rates;
  if (armoury.plain.empty()) return rates;
  static const Sym source = intern("dps");
  const auto kills = fought_apart<std::optional<KillEstimate>>(spread, names.size(), [&](std::size_t i) -> std::optional<KillEstimate> {
    if (kGroupBosses.contains(names[i])) return std::nullopt;
    return best_kill(armoury, names[i], index.candidates(str(names[i])), index, fight_against(names[i], kit, lists));
  });
  for (std::size_t i = 0; i < names.size(); ++i) {
    const Sym name = names[i];
    const auto& kill = kills[i];
    if (!kill) continue;
    if (const double kph = kill->kills_per_hour(overhead); kph > 0) rates[name] = {kph, source, kill->match()};
  }
  return rates;
}

std::optional<double> seconds_at(const OMap<Rate>& monsters, Sym name) {
  const Rate* rate = monsters.find(name);
  return rate != nullptr && rate->value > 0 ? std::optional(3600.0 / rate->value) : std::nullopt;
}

// `monsters`, with every entry in `_SIMPLE_GATED_CORRECTIONS` and
// `Skotizo` corrected for what gates a real kill beyond the fight itself,
// plus a `Rate` synthesised for each of `keyed_chests`' two chests - see
// each correction's own module for what it represents.
//
// **Only *corrects* an entry `freshly_priced` just computed.** Every
// correction reads `Rate.value` back into a time-to-kill and changes it;
// applying that twice - once here, once on a later call reusing the same
// corrected `Rate` - would silently compound the change every roll
// `enrich_incremental` reuses it for. `freshly_priced` is exactly what
// `price_monsters` returned *this call*, so a `Rate` already corrected on
// a previous call (and merely carried forward, unchanged, because the
// fight signature has not moved) is never corrected again. `enrich` has
// no reuse to guard against, so it passes the same dict for both
// parameters.
//
// `monsters` (as opposed to `freshly_priced`) is what `Skotizo`'s totem
// search and the chest synthesis below read a candidate's own kill time
// from - a candidate can be genuinely reachable and unchanged (reused, not
// fresh) on the very roll the thing depending on it first becomes
// reachable, and its rate is exactly as valid as a fresh one for the
// current signature.
//
// **The chests are a synthesis, not a correction, and the `freshly_priced`
// guard does not apply to them.** Neither chest is ever combat-simulated -
// it has no stat block - so neither ever appears in `freshly_priced` for
// the simple loop above to key off. Their rate is a pure function of
// *other* monsters' already-resolved rates, recomputed fresh every call;
// there is nothing self-referential to double-apply, so it always runs.
OMap<Rate> apply_gated_bosses(OMap<Rate> monsters, const OMap<Rate>& fresh) {
  for (const auto& [boss, _] : simple_gated_corrections()) {
    const Rate* rate = fresh.find(boss);
    if (rate == nullptr || rate->value <= 0) continue;
    const double total = *corrected(boss, 3600.0 / rate->value);
    monsters[boss] = {total > 0 ? 3600.0 / total : 0.0, rate->source, rate->match};
  }
  const KillSeconds kill_seconds = [&](Sym name) { return seconds_at(monsters, name); };
  const Sym skotizo = intern(skotizo::kSkotizo);
  if (const Rate* fought = fresh.find(skotizo)) {
    const auto totem = skotizo::totem_seconds(kill_seconds);
    if (totem && fought->value > 0) {
      const double total = *totem + 3600.0 / fought->value;
      monsters[skotizo] = {total > 0 ? 3600.0 / total : 0.0, fought->source, fought->match};
    } else {
      monsters.erase(skotizo);
    }
  }
  for (const Sym chest : keyed_chests::chests()) {
    const auto total = keyed_chests::effective_seconds(chest, kill_seconds);
    monsters[chest] = {total && *total > 0 ? 3600.0 / *total : 0.0, intern("derived:" + str(chest)), intern("keyed")};
  }
  return monsters;
}

// Rates for the slayer tasks the config has no measurement for.
//
// **Every task, not only the unmeasured ones.** The spreadsheet's rates are
// real observations, but of the *best* method, and the best method for a
// stackable task is chinning or bursting - `Spiders` at 3,360 kills an hour
// is one every 1.07 seconds, which is chinchompas into a stack. Those need
// Desert Treasure I or a box trap and the catching time behind it, so on a
// map without them the sheet is measuring an activity the player cannot
// perform. `SlayerTask.is_multi_target` names the 18 rows where that is
// unmistakable; the same objection applies more quietly to the rest, every
// one of which assumes gear this map does not have.
//
// So this computes the single-target rate for everything it can, and
// `with_slayer_rates` lets it win. The sheet's number stays reachable
// through `Heuristics.slayer` for anyone who wants to compare, and a task
// this cannot price keeps it.
//
// Two numbers make a task priceable, and both are now available:
//
// - **Kills per hour** from `best_kill`, with `on_slayer_task` set, since
//   being on the task is exactly the condition a black mask keys off.
// - **XP per kill from the monster's hitpoints.** In Old School RuneScape a
//   slayer kill awards experience equal to the monster's health, which held
//   on every one of the nine monsters checkable against the wiki's `slayxp`
//   - Banshee 22, Basilisk 75, Gargoyle 105, Abyssal demon 150. Note this is
//   *not* what the community sheet's `xp_per_kill` holds: that is averaged
//   over a task's whole monster mix, which is why a `Basilisks` task reads
//   335 against a Basilisk's own 75. Comparing the two looks like a
//   contradiction and is not.
//
// **The assignment size is left alone.** 115 of the 116 unpriced pairs on
// the real map already carry one from the wiki's assignment tables, so this
// fills in the rate beside a measured size rather than inventing both.
//
// **A task spanning several monsters is priced on the best XP an hour, not
// the fastest kill.** That is the one place this departs from `best_kill`'s
// policy, and it has to: a slayer kill pays the monster's health, so the
// quickest thing on a list is routinely the worst thing on it. `Scorpions`
// reaches a 2-hitpoint Scorpion that dies in 1.9 seconds and pays 1,500 XP
// an hour, and a King Scorpion that pays 16,176. Choosing on speed picked
// the former and under-reported the task tenfold; `Spiders` and `Zombies`
// were the same shape. Whichever monster wins, its hitpoints give the XP, so
// the two halves describe one monster rather than a mixture.
//
// **`reachable_monsters` narrows the candidates before the choice is made.**
// A `Dwarves` task names eight monsters and this map may hold two of them;
// pricing the fastest of all eight would quote a fight that is not on offer.
// Pass `SourceIndex.monsters`, which is already past its `taskUnlocks`
// gates. Passing nothing keeps every candidate, which is the wrong default
// for a real map and the right one for a test.
//
// **`reachable_masters` is the master's own NPC, and it is required**, as it
// is on `slayer.master_rates`: a master you cannot walk up to assigns
// nothing, so pricing their list is work spent on a rate no caller should
// quote. Neither takes a default, because a default that quietly means "do
// not filter" reads identically to a gated call and answers with fiction.
// The real map holds three of the ten masters.
OMap<OMap<SlayerTask>> price_slayer_tasks(const Armoury& armoury, const Index& index, const Kit& kit, const ChunkInfo& info,
                                          const Heuristics& heuristics, const std::unordered_set<Sym>& masters,
                                          const Lists& lists, const std::unordered_set<Sym>& reachable = {},
                                          const Spread& spread = {}) {
  OMap<OMap<SlayerTask>> filled;
  if (armoury.plain.empty()) return filled;
  struct Fought {
    std::optional<KillEstimate> kill;
    std::int64_t hitpoints = 0;
    double kills_per_hour = 0;
  };
  // Every task to price, and once each everything it could send you to fight.
  struct Asked {
    Sym master, task;
    const SlayerTask* known;
    std::vector<std::size_t> monsters;  // into `named`
  };
  std::vector<Asked> asked;
  std::vector<Sym> named;
  std::unordered_map<Sym, std::size_t> at;
  for (const auto& [master, tasks] : mapping(info.data(), "slayerMasterTasks")) {
    if (tasks.as_dict() == nullptr || !masters.contains(master)) continue;
    const OMap<SlayerTask>* known_here = heuristics.slayer.find(master);
    if (known_here == nullptr) continue;
    for (const auto& [task, _] : *tasks.as_dict()) {
      const SlayerTask* known = known_here->find(task);
      if (known == nullptr || known->count() <= 0) continue;
      std::vector<Sym> monsters = slayer::task_monsters(info, task);
      if (!reachable.empty()) std::erase_if(monsters, [&](Sym monster) { return !reachable.contains(monster); });
      std::ranges::sort(monsters, {}, [](Sym monster) -> const std::string& { return str(monster); });
      Asked& wanted = asked.emplace_back(master, task, known);
      for (const Sym monster : monsters) {
        const std::string_view name = str(monster);
        const Sym bare = intern(name.substr(0, name.find('#')));
        const auto [place, fresh] = at.try_emplace(bare, named.size());
        if (fresh) named.push_back(bare);
        wanted.monsters.push_back(place->second);
      }
    }
  }
  const auto fought = fought_apart<Fought>(spread, named.size(), [&](std::size_t i) {
    Fought answer;
    const Candidates candidates = index.candidates(str(named[i]));
    Fight how = fight_against(named[i], kit, lists);
    how.on_slayer_task = true;
    answer.kill = best_kill(armoury, named[i], candidates, index, how);
    if (answer.kill) {
      answer.kills_per_hour = answer.kill->kills_per_hour();
      for (const Target* target : candidates)
        if (target->name() == answer.kill->monster) {
          answer.hitpoints = target->hitpoints;
          break;
        }
    }
    return answer;
  });
  for (const auto& [master, task, known, monsters] : asked) {
    const Fought* best = nullptr;
    double best_xp_per_hour = 0.0;
    for (const std::size_t monster : monsters) {
      const Fought& found = fought[monster];
      if (!found.kill) continue;
      const double xp_per_hour = static_cast<double>(found.hitpoints) * found.kills_per_hour;
      if (xp_per_hour > best_xp_per_hour) best = &found, best_xp_per_hour = xp_per_hour;
    }
    if (best == nullptr || best->hitpoints <= 0 || best->kills_per_hour <= 0) continue;
    SlayerTask& priced = filled[master][task] = *known;
    priced.xp_per_kill = static_cast<double>(best->hitpoints);
    priced.kills_per_hour = best->kills_per_hour;
    priced.source = intern("dps");
  }
  return filled;
}

// What `name` comes to in each style, by damage an hour: the one part of a
// training rate that is a fight.
std::vector<Fights::Priced> combat_row(const Armoury& armoury, const Index& index, const Kit& kit, Sym name, const Lists& lists) {
  Fight how = fight_against(name, kit, lists);
  how.prefer_damage = true;
  std::vector<Fights::Priced> row;
  for (const auto& [style, kill] : kills_by_style(armoury, str(name), index.candidates(str(name)), how))
    row.push_back({style, kill.kills_per_hour(), kill.hitpoints, kill.match()});
  return row;
}

// `combat_curve` before its cap, which is the half that costs 99 fights.
RawCurve combat_curve_raw(const ChunkInfo& info, const OMap<Sym>& picks, const SkillLevels& levels, const Kit& kit,
                          const Index& index, Sym monster, Sym style, Sym skill, const Lists& lists, const Spread& spread = {}) {
  RawCurve found;
  const Candidates candidates = index.candidates(str(monster));
  const auto named = std::ranges::find(kStyleNames, std::string_view(str(style)));
  if (candidates.empty() || named == std::end(kStyleNames)) return found;
  Fight how = fight_against(monster, kit, lists);
  how.prefer_damage = true;
  using Row = std::optional<std::pair<double, double>>;
  const auto rows = fought_apart<Row>(spread, 99, [&](std::size_t i) -> Row {
    SkillLevels sample = levels;
    sample[skill] = static_cast<int>(i) + 1;
    auto loadout = build_loadout(info, picks, sample, kit, static_cast<Style>(named - std::begin(kStyleNames)));
    if (!loadout) return std::nullopt;
    Armoury one;
    one.plain.emplace_back(static_cast<Style>(named - std::begin(kStyleNames)), std::move(*loadout));
    const Kills kills = kills_by_style(one, str(monster), candidates, how);
    if (kills.empty() || kills[0].second.hitpoints <= 0) return std::nullopt;
    return std::pair(kills[0].second.kills_per_hour(), kills[0].second.hitpoints);
  });
  for (std::size_t i = 0; i < rows.size(); ++i)
    if (rows[i]) found[static_cast<int>(i) + 1] = *rows[i];
  return found;
}

// `raw` in damage an hour, once the spawn's own cap and the monster's experience
// multiplier are on it.
std::map<int, double> curve_applied(const RawCurve& raw, std::optional<double> cap, double multiplier) {
  std::map<int, double> found;
  for (const auto& [level, row] : raw) {
    const double rate = cap && *cap > 0 ? std::min(row.first, *cap) : row.first;
    if (rate > 0) found[level] = rate * row.second * multiplier;
  }
  return found;
}

// Lays `rates` onto `heuristics`, less what a correction pinned. How many went on.
int with_monster_rates(Heuristics& heuristics, const OMap<Rate>& rates, const std::unordered_set<Sym>& pinned = {}) {
  int laid = 0;
  for (const auto& [name, rate] : rates)
    if (!pinned.contains(name)) heuristics.monsters[name] = rate, ++laid;
  return laid;
}

// The same for `price_slayer_tasks`' answer, by master and then task. **A computed
// rate replaces the sheet's**: see `price_slayer_tasks`.
int with_slayer_rates(Heuristics& heuristics, const OMap<OMap<SlayerTask>>& filled,
                      const OMap<std::unordered_set<Sym>>& pinned = {}) {
  int laid = 0;
  for (const auto& [master, tasks] : filled) {
    const auto* kept = pinned.find(master);
    for (const auto& [task, rate] : tasks)
      if (kept == nullptr || !kept->contains(task)) heuristics.slayer[master][task] = rate, ++laid;
  }
  return laid;
}

// Every monster an estimate could ask about here, in name order. **From the index's
// drop rates and not the export's `drops`**: a slayer monster's table is under
// `skillItems.Slayer`, so the export's branch leaves every one of them out.
std::vector<Sym> priceable(const Derived& derived) {
  std::vector<Sym> found;
  for (const Sym provider : reachable_providers(derived))
    if (derived.index.drop_rates.contains(provider)) found.push_back(provider);
  std::ranges::sort(found, {}, [](Sym name) -> const std::string& { return str(name); });
  return found;
}

// A raid's own scaling, by the one input its difficulty is set with.
RaidInputs theatre_raid(int party_size) {
  RaidInputs raid;
  raid.party_size = party_size;
  return raid;
}
RaidInputs chambers_raid(std::string_view mode) {
  RaidInputs raid;
  raid.challenge_mode = mode == xeric::kChallenge;
  return raid;
}
RaidInputs tombs_raid(int raid_level) {
  RaidInputs raid;
  raid.toa_invocation_level = raid_level;
  return raid;
}

// One kill inside an instance: always a boss, never on a task, scaled by `raid`.
std::optional<KillEstimate> instanced_kill(const Armoury& armoury, const Index& index, const Kit& kit,
                                           const std::optional<RaidInputs>& raid, Sym name) {
  if (armoury.plain.empty()) return std::nullopt;
  const Candidates candidates = index.candidates(str(name));
  if (candidates.empty()) return std::nullopt;
  return best_kill(armoury, name, candidates, index, {.boss = true, .raid = raid, .reductions = kit.reductions});
}

}  // namespace

struct Session::Impl {
  const ChunkInfo& info;
  const Derived& derived;
  const SkillLevels& levels;
  const Index& index;
  Kit kit;
  Armoury armoury;
  Lists lists;
  Spread spread;
  std::shared_ptr<const Fights> previous;  // only where its kit is this one
  std::shared_ptr<Fights> now = std::make_shared<Fights>();

  Impl(const ChunkInfo& info, const Derived& derived, const SkillLevels& levels, const Index& index)
      : info(info), derived(derived), levels(levels), index(index),
        kit(assemble_kit(info, levels, derived.challenges.available_items, derived.index)),
        armoury{build_loadouts(info, derived.bis.picks, levels, kit), {}} {
    for (const auto& [name, _] : info.slayer_monsters()) lists.slayer.insert(name);
    for (const auto& [name, _] : mapping(info.code_items(), "bossMonsters")) lists.bosses.insert(name);
    now->signature = fight_signature(derived.bis.picks, levels, kit);
    now->wilderness = kit.wilderness;
  }

  // What each master here could be asking for that this map has.
  OMap<std::unordered_set<Sym>> master_candidates() const {
    OMap<std::unordered_set<Sym>> out;
    for (const auto& [master, tasks] : mapping(info.data(), "slayerMasterTasks")) {
      if (!derived.index.npcs.contains(master) || tasks.as_dict() == nullptr) continue;
      auto& named = out[master];
      for (const auto& [task, _] : *tasks.as_dict())
        for (const Sym monster : slayer::task_monsters(info, task))
          if (derived.index.monsters.contains(monster)) named.insert(monster);
    }
    return out;
  }
};

Session::Session(const ChunkInfo& info, const Derived& derived, const SkillLevels& levels, const Index& index,
                 std::shared_ptr<const Fights> previous, Spread spread)
    : impl_(std::make_unique<Impl>(info, derived, levels, index)) {
  impl_->armoury.ready();
  impl_->spread = std::move(spread);
  if (previous && previous->signature == impl_->now->signature) impl_->previous = std::move(previous);
}
Session::~Session() = default;
std::shared_ptr<const Fights> Session::fights() const { return impl_->now; }

Coverage Session::enrich(Heuristics& heuristics, const std::unordered_set<Sym>& pinned_monsters,
                         const OMap<std::unordered_set<Sym>>& pinned_slayer) {
  Impl& in = *impl_;
  const Derived& derived = in.derived;
  Fights& now = *in.now;
  const Fights* usable = in.previous.get();
  now.candidates = in.master_candidates();
  if (in.armoury.plain.empty()) return {};

  const std::vector<Sym> offered = priceable(derived);
  std::vector<Sym> stale = offered;
  if (usable != nullptr) {
    const std::unordered_set<Sym> wanted(offered.begin(), offered.end());
    std::unordered_set<Sym> flipped;
    for (const auto& [name, rate] : usable->monsters) {
      if (in.kit.wilderness.contains(name) != usable->wilderness.contains(name)) flipped.insert(name);
      else if (wanted.contains(name)) now.monsters[name] = rate;
    }
    std::unordered_set<Sym> again = flipped;
    for (const Sym name : offered)
      if (!usable->monsters.contains(name)) again.insert(name);
    stale.assign(again.begin(), again.end());
    std::ranges::sort(stale, {}, [](Sym name) -> const std::string& { return str(name); });
  }
  if (!stale.empty()) {
    const OMap<Rate> fresh = price_monsters(in.armoury, in.index, in.kit, stale, in.lists, {}, in.spread);
    for (const auto& [name, rate] : fresh) now.monsters[name] = rate;
    now.monsters = apply_gated_bosses(std::move(now.monsters), fresh);
  }

  std::unordered_set<Sym> stale_masters;
  for (const auto& [master, _] : derived.index.npcs) {
    if (usable != nullptr) {
      const auto *mine = now.candidates.find(master), *theirs = usable->candidates.find(master);
      if (mine == nullptr ? theirs == nullptr : theirs != nullptr && *mine == *theirs) continue;
    }
    stale_masters.insert(master);
  }
  if (usable != nullptr)
    for (const auto& [master, tasks] : usable->tasks)
      if (derived.index.npcs.contains(master) && !stale_masters.contains(master)) now.tasks[master] = tasks;
  if (!stale_masters.empty()) {
    std::unordered_set<Sym> reachable;
    for (const auto& [monster, _] : derived.index.monsters) reachable.insert(monster);
    for (auto& [master, tasks] :
         price_slayer_tasks(in.armoury, in.index, in.kit, in.info, heuristics, stale_masters, in.lists, reachable, in.spread))
      now.tasks[master] = std::move(tasks);
  }

  Coverage seen;
  seen.offered = static_cast<int>(offered.size());
  for (const auto& [style, _] : in.armoury.plain) seen.styles.push_back(str(style_name(style)));
  std::ranges::sort(seen.styles);
  int answered = static_cast<int>(now.monsters.size());
  for (const auto& [_, tasks] : now.tasks) answered += static_cast<int>(tasks.size());
  seen.monsters = with_monster_rates(heuristics, now.monsters, pinned_monsters);
  seen.slayer_tasks = with_slayer_rates(heuristics, now.tasks, pinned_slayer);
  seen.pinned = answered - seen.monsters - seen.slayer_tasks;
  return seen;
}

OMap<CombatRate> Session::price_combat(const std::vector<Sym>& monsters, const OMap<MonsterStats>& stats,
                                       const OMap<double>& caps) {
  Impl& in = *impl_;
  OMap<CombatRate> best;
  if (in.armoury.plain.empty()) return best;
  const Fights* usable = in.previous.get();
  if (usable != nullptr) in.now->curves = usable->curves;
  std::vector<Sym> unseen;
  for (const Sym name : monsters) {
    if (kGroupBosses.contains(name)) continue;
    const std::vector<Fights::Priced>* held = nullptr;
    if (usable != nullptr && in.kit.wilderness.contains(name) == usable->wilderness.contains(name))
      if (const auto at = usable->combat.find(name); at != usable->combat.end()) held = &at->second;
    if (held != nullptr) in.now->combat[name] = *held;
    else unseen.push_back(name);
  }
  auto rows = fought_apart<std::vector<Fights::Priced>>(
      in.spread, unseen.size(), [&](std::size_t i) { return combat_row(in.armoury, in.index, in.kit, unseen[i], in.lists); });
  for (std::size_t i = 0; i < unseen.size(); ++i) in.now->combat[unseen[i]] = std::move(rows[i]);
  for (const Sym name : monsters) {
    if (kGroupBosses.contains(name)) continue;
    const std::vector<Fights::Priced>& row = in.now->combat[name];
    const double* cap = caps.find(name);
    const MonsterStats* stated = stats.find(name);
    const double multiplier = stated != nullptr ? stated->xp_multiplier() : 1.0;
    for (const auto& [style, kills, hitpoints, match] : row) {
      if (kills <= 0 || hitpoints <= 0) continue;
      const double rate = cap != nullptr && *cap > 0 ? std::min(kills, *cap) : kills;
      const double damage = rate * hitpoints * multiplier;
      const Sym key = style_name(style);
      const CombatRate* standing = best.find(key);
      if (standing == nullptr || damage > standing->damage_per_hour) best[key] = {name, damage, rate, hitpoints, multiplier, match};
    }
  }
  return best;
}

std::map<int, double> Session::combat_curve(Sym monster, Sym style, Sym skill, std::optional<double> cap,
                                            double multiplier) {
  Impl& in = *impl_;
  const auto [at, unseen] = in.now->curves.try_emplace({monster, style, skill});
  if (unseen)
    at->second = combat_curve_raw(in.info, in.derived.bis.picks, in.levels, in.kit, in.index, monster, style, skill, in.lists, in.spread);
  return curve_applied(at->second, cap, multiplier);
}

OMap<double> Session::run_seconds() {
  Impl& in = *impl_;
  const auto killing = [&](std::optional<RaidInputs> raid) -> KillSeconds {
    return [&in, raid = std::move(raid)](Sym name) -> std::optional<double> {
      const auto kill = instanced_kill(in.armoury, in.index, in.kit, raid, name);
      return kill ? std::optional(kill->ttk) : std::nullopt;
    };
  };
  return floored_runs({.theatre = killing(theatre_raid(theatre::kPartySize)),
                       .chambers = killing(chambers_raid(xeric::kNormal)),
                       .challenge = killing(chambers_raid(xeric::kChallenge)),
                       .tombs = killing(tombs_raid(tombs::kGuideRaidLevel)),
                       .waves = killing(std::nullopt)});
}

}  // namespace chunksim::costing::dps_bridge

#endif
