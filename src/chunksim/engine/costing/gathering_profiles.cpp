#include "costing/gathering.hpp"

namespace chunksim::costing::gathering {
namespace {

const Sym kConfirmed = intern("confirmed"), kInferred = intern("inferred"), kGuess = intern("guess");

// The five skills this model answers for, and what is unusual about each.
//
// **Membership is the gate**: a skill absent here is not modelled, which is the
// refusal this project takes everywhere rather than approximating. Agility is
// deliberately out - an obstacle is a fixed-time course lap rather than a node
// with a respawn, and `remote/skill_tables.py` already reads a real per-course
// hourly figure for it, which is the better answer and not a stopgap.
// The five skills this model answers for, and what is unusual about each.
//
// **Membership is the gate and it is not the same as being priced.** A skill
// here is modelled only for the *loops* whose numbers have been checked
// against something the wiki publishes; `strict_kinds` refuses the rest, which
// is why Thieving appears with an empty table and prices nothing. Agility is
// absent outright - an obstacle is a fixed-time course lap rather than a node
// with a respawn, and `remote/skill_tables.py` already reads a real per-course
// hourly figure for it, which is the better answer and not a stopgap.
//
// **Every fitted number is `costing/gathering_overhead.py`'s**, and that
// harness is the authority - re-run it rather than adjusting one by eye. What
// each skill's evidence actually is, measured against the wiki's own training
// guides over every method in the export:
//
// | skill | rows | geometric mean | within 1.25x |
// |---|---|---|---|
// | Woodcutting | 16 | 1.07x | 11/16 |
// | Fishing | 5 | 1.03x | 5/5 |
// | Hunter | 16 | 1.00x | 12/16 |
// | Thieving | 14 | 1.00x | 14/14 |
// | Mining | 4 | 0.86x | 1/4 |
// | Mining (`--stated-curves`) | 21 | 1.00x | 21/21 |
//
// **Read the last three rows the opposite way round from how they look.**
// Thieving's 14/14 is an identity rather than evidence - the model's stall
// rate *is* the published restock time, so agreement is arithmetic - while
// Mining's 1/4 is a statement about the four published rows and not about the
// model: one is a tick-manipulation figure and the rest are the bottom of a
// range quoted at a level the harness does not evaluate at.
//
// **Mining's real evidence is the row under it**, and it is the best-supported
// number in this file: thirteen published rows across two rocks, six and seven
// levels apart, against two free parameters each, all thirteen inside 1.25x.
// That is `gathering_overhead.fit_stated_curves`, and it exists because two
// rocks the wiki charts nothing for tabulate hourly figures instead - which is
// the same statement a chart makes, read from the other end.
//
// **The fourteenth row is the one nothing was fitted against at all.** A
// crashed star's chance is the wiki's own chart and its interval the pickaxe
// table, and the Shooting Stars page states an outcome for both together:
// "with a Dragon pickaxe and 90+ mining, players can expect approximately
// 30,000 experience per hour". The model says 30,212. That is two published
// inputs meeting a published output with nothing of this project's in
// between, which is the strongest shape of evidence in this file and the one
// `gathering_overhead.CHECKED_RATES` exists to keep. The Duke Sucellus salt
// deposit is the same shape and even barer: certain, endless, and priced by
// the pickaxe table alone, so 5 experience every 2.83 ticks is 10,601/hr
// against a reported 10,600 with nothing here chosen at all.
// What cutting jungle costs, level by level, in ticks.
//
// **The sentence this is a transcription of**, from all three jungle pages:
// "At Woodcutting level 10, players cut jungle in 16 tick intervals. Every 10
// woodcutting levels (20, 30, 40, so on) the time to cut is decreased by 1
// tick, until at 90 Woodcutting players cut at a speed of 8 ticks." Nine
// steps, and the last one holds to 99.
const Steps kJungleTicks = {
  {10, 16.0},
  {20, 15.0},
  {30, 14.0},
  {40, 13.0},
  {50, 12.0},
  {60, 11.0},
  {70, 10.0},
  {80, 9.0},
  {90, 8.0},
};

// What one chop of a Chambers sapling pays, level by level.
//
// **Two formulas, and the page hands you both.** Mod Ash on the yield: "the
// max is your visible Woodcutting level divided by 12 ... At level 96 that'd
// be 8. The game picks a random number 0-max inclusive, with equal chance of
// each integer. If it rolls 0, it treats it as 1." And the experience for `k`
// kindling is `30 * H_k`, the harmonic number - which the page does not say
// but its own table is, exactly, at six of eight rows.
//
// So a chop pays the mean of `30 * H_k` over that clamped uniform, and this
// is that mean at each level the maximum steps up. It reproduces the wiki's
// published `Avg` column, and where it does not the wiki is what moved: 77.7
// and 81.5 are its truncations of 77.7857 and 81.5357, and **its avg-kindling
// figure of 2.2667 at level 60 is a typo for 2.6667**, which its own 48.5
// experience on the same row proves, since only the correct distribution
// gives that.
//
// Computed rather than transcribed for exactly that reason - a table that
// reproduces seven of its source's rows and corrects the eighth is worth
// more than one that copies all eight.
const Steps kSaplingExperience = {
  {1, 30.0},
  {24, 35.0},
  {36, 40.0},
  {48, 44.5},
  {60, 48.5},
  {72, 364.5 / 7},
  {84, 442.2857142857143 / 8},
  {96, 523.8214285714286 / 9},
};

// The level-99 end of the Civitas fishing spot's curve, **solved** from the
// one row its page publishes. See the note beside `stated_curves` below.
constexpr double kCivitasHigh = 56.0;

// Raw shrimps' charted ends, the only other level-1 net curve the wiki draws.
// Their ratio is what stands in for the Civitas spot's unpublished low end.
constexpr double kShrimpLow = 48.0;

constexpr double kShrimpHigh = 256.0;

}  // namespace

const Lut<SkillProfile>& profiles() {
  static const Lut<SkillProfile> found = {
    // **Four ticks is the wiki's, not a fit** - the Woodcutting page states it -
    // and pinning it is what makes the other two constants mean something. Left
    // free the fit pulls it to 2.5 to absorb the spread between oak and willow.
    // `node_seconds` is what a tree the wiki tabulates no cycle for costs you:
    // a normal tree hands over one log and vanishes.
    //
    // **The blisterwood tree is the exception the two constants are wrong
    // for, and its own page says both halves.** `{{Woodcutting info}}` gives
    // it `time = 0 seconds` - it does not fall, it does not regrow, there is
    // nothing to wait for - and the prose gives it "a 1/10 chance of
    // 'depleting' with every log chopped. When this happens, the player stops
    // woodcutting and must click again to resume." So a depletion is not a
    // tree gone and a walk to the next; it is one interrupted action on a tree
    // you are still standing at. Charged as an ordinary tree it read 48,122/hr
    // against a published 85,000, because 2.4 seconds of walking was billed
    // against every one of the ten logs a depletion covers.
    //
    // There is exactly one blisterwood tree, sealed in the Arboretum, so the
    // one-tick re-click is the whole of the downtime and 0.6 is the game's own
    // quantum for it rather than a fit. The result is 81,780/hr at 99 with a
    // dragon axe. That reads 0.96x against the guide and cannot honestly read
    // higher: 4 ticks at the charted 73.05% is 3.286 seconds a log whatever
    // you do, which puts the *zero-downtime ceiling* at 83,273 - the published
    // 85,000 is above what the mechanics allow, so it is a rounding rather
    // than a target.
    //
    // **The three jungles at Tai Bwo Wannai break all three constants at once**,
    // which is why they went unpriced long after the chart for them was
    // scraped. Their page states every replacement:
    //
    // - the cadence is the *level's*, not the machete's - see
    //   `stepped_interval`. The machete is still the chance, which is what the
    //   four charted series are.
    // - "Jungle is cut in four sections, and once all four sections are cut the
    //   jungle becomes depleted", so a patch is four resources rather than one.
    // - the respawn is 90 seconds and now arrives from `{{Woodcutting info}}`
    //   like every rock's. It binds: at 99 the rolling is 6 seconds and the
    //   floor 11.25, so what a jungle rate measures is the wait.
    //
    // Nothing publishes an hourly figure for cutting jungle, so there is no row
    // to check these against - which is the honest state of it and the reason
    // every input here is a sentence off the page rather than a fit.
    {"Woodcutting", [] {
        SkillProfile p;
        p.roll_ticks = 4.0;
        p.tool_axis = "chance" ;
        p.tool_tiers = true;
        p.worked = 2.0;
        p.node_seconds = 2.4;
        p.yields = {
          {"blisterwood tree", 10.0},
          {"light jungle", 4.0},
          {"medium jungle", 4.0},
          {"dense jungle", 4.0},
          // "Mature juniper trees have a 1 in 16 chance of depleting when
          // receiving a log", so sixteen logs share the 8-second respawn -
          // which is what makes that respawn cost nothing and the rolling
          // the whole of the rate.
          {"mature juniper tree", 16.0},
        };
        // "Infected roots don't deplete, so one action will continue cutting
        // until a player's inventory is filled with logs", and the infobox
        // agrees with a `time = 0 seconds`. Nothing to wait for and nowhere to
        // hop to, so the roll is the whole cost.
        p.endless = {"infected root"};
        p.node_seconds_at = {{"blisterwood tree", 0.6}};
        p.stepped_interval = {
          {"light jungle", kJungleTicks},
          {"medium jungle", kJungleTicks},
          {"dense jungle", kJungleTicks},
        };
        // **Eleven values and the wiki will not average them**, unlike the
        // rubium geode. It states the parts instead: 10 experience for a demon
        // tear, 25 for a log, 35 for both, against a drop table of 15/17 and
        // 2/17 - so a cut pays `(10*15 + 25*2) / 17`. The page checks its own
        // arithmetic two paragraphs later, quoting "an average of 202.5 demon
        // tears and 2,700 Woodcutting experience" before 27 logs fill the
        // inventory, and 229.5 cuts at 200/17 is 2,700 exactly.
        //
        // The infobox says `10 - 35`, which `parse_skill_info` reads as 10 -
        // the leading figure, right for limestone's respawn and wrong here.
        // Stating the mean is what stops a range being read as its floor.
        p.stated_experience = {{"infected root", 200.0 / 17.0}};
        // **The one tree nobody has charted, and the only assumption in this
        // skill.** Its page states every other half of the loop - "A roll to
        // receive a log is done every 4 game ticks", the 1/16 depletion, the
        // 8-second respawn - and then, for the chance: "The chance to
        // successfully chop is affected by the axe used and Woodcutting level
        // ... Mature juniper trees have a very low cut difficulty, and players
        // with a high Woodcutting level likely max out the chance to receive a
        // log." Prose, and no numbers behind it.
        //
        // Maple is the donor because it opens three levels away, at 45 against
        // juniper's 42, so the two are asked for at the same point in a
        // player's climb. **It is a floor rather than a match, and the sentence
        // above says so**: maple reaches 0.367 at 99 with a dragon axe, where
        // "max out" is what `Tree` and `Oak tree` do at 1.000. Nothing here can
        // choose between them - the difference is 19,266/hr against 52,500 -
        // so this takes the conservative one and reports `inferred`, which is
        // the same posture every other assumption in this file takes.
        // **A sapling is a level-1 tree and nobody has charted it**, so it
        // spends the level-1 tree's chart - the like-for-like comparison
        // rather than a generous one, since `Tree` is what "a tree you can
        // chop at level 1" means everywhere else in the game.
        p.shared_curves = {
          {"mature juniper tree", "Maple tree"},
          {"sapling (chambers of xeric)", "Tree"},
        };
        // **The one action here whose payout climbs rather than its speed.**
        // See `_SAPLING_EXPERIENCE`: a Chambers sapling hands over more
        // kindling the higher you are, and is worth 30 experience a chop at
        // level 1 against 58.2 at 96. That shape is the whole of why it is a
        // real method at 1 and a poor one at 99 - the tree it competes with
        // gets faster over the same span, and this only gets richer.
        p.stated_experience_at = {{"sapling (chambers of xeric)", kSaplingExperience}};
        // **The page states the whole loop and then checks it for you**, which
        // is why this is priced rather than left to its guide figure - and the
        // check is what settles an apparent contradiction on the same page.
        //
        // Every input is read: "A roll to receive a log is done every 4 game
        // ticks when chopping", a charted cut chance, 10 experience for a tear
        // and 25 for a log against a 15/17 and 2/17 table, and "Infected roots
        // don't deplete" beside a `time = 0 seconds` - so there is no hop and
        // no respawn, which is what `endless` says. That prices 12,960/hr at 99
        // with a dragon axe.
        //
        // The headline reads "rates *up to* 700 tears and ~9,100 experience
        // per hour being possible", which looks like a ceiling this sits 42%
        // over. It is not, and the page's own worked example is the proof:
        // "a single click will yield an average of 202.5 demon tears and 2,700
        // Woodcutting experience before the inventory is filled with 27 logs".
        // Twenty-seven logs at 2/17 is 229.5 successes, which pays 202.5 tears
        // and 2,700 experience exactly, and takes 750 seconds at four ticks
        // and 0.7344 - **12,960 an hour**. So the two figures are the same
        // activity measured over different clocks: this one over the chopping,
        // the headline over the chopping *and* the trips between clicks. Every
        // other method here is priced the first way, and Woodcutting banks
        // nothing precisely because you drop the logs.
        //
        // This module refused the method for a while on the ceiling reading,
        // and the uncharged version it fell back to landed at 7,472/hr - 0.82x
        // against the guide, which looked like agreement and was Woodcutting's
        // tree-hop billed against a node the page says does not deplete. Two
        // errors cancelling is the failure mode to watch for here, not a rate
        // that disagrees with a headline.
        //
        // **Three of them are not methods at all**, which is a different
        // refusal from the one above and the same one Mining makes of lunar
        // ore and a Motherlode rockfall.
        //
        // `Wear ~|lumberjack outfit|~ pieces` and its Forestry twin are
        // collection tasks: an outfit is a bonus on whatever you were already
        // chopping, so there is no action to repeat and nothing that would be
        // an experience *rate*. The swaying tree is the other shape of
        // non-method - a single object you chop for a `Branch`, whose own
        // infobox states **1 experience** and which no chart or respawn
        // describes, because there is nothing repeatable to describe.
        //
        // None of the three names an object this model could have priced
        // anyway, which is the reason to refuse them by name rather than let
        // them fall through: an absent rate reads as a gap somebody should go
        // and close, and a refusal reads as the decision it is.
        p.refuses = {
          {"lumberjack outfit", "a bonus on whatever you were chopping, not an action"},
          {"forestry outfit", "a bonus on whatever you were chopping, not an action"},
          {"swaying tree", "one object worth one experience, with nothing to repeat"},
        };
        return p;
      }()},
    // A pickaxe changes how often the game rolls, never whether the roll wins.
    //
    // **Every rock's respawn is published, one rock at a time.** This project
    // spent a long time believing otherwise and fitting a single constant to
    // stand in for all of them, because it went looking for a Woodcutting-style
    // table - a page tabulating despawn and respawn for every rock - and there
    // is none. The figure is in each rock's own `{{Mining info}}` infobox, in a
    // `time` field no other skill's infobox carries, on 96 pages: copper 2.4
    // seconds, iron 5.4, coal 30, lovakite 35, gem rocks 59.4, runite 720. That
    // is a three-hundred-fold spread and no one constant could ever have stood
    // for it - runite priced as iron is a training method, which it is
    // emphatically not.
    //
    // So the fitted constant is gone and what is left is the *hop*: 0.6
    // seconds, one tick, to stand up and start on the next rock. That is a game
    // mechanic rather than a fit, and it is charged **on top of** the respawn
    // rather than instead of it - see `SkillProfile.hops` for why a rock pays
    // both waits where a stall pays one.
    //
    // `worked` is 3, the ordinary cluster. It is the one number here still
    // chosen rather than read, and the guide's own prose is what it is chosen
    // against: the Legends' Guild and Isle of Souls mines "have 4 iron rocks
    // close to each other", named as the *tick-manipulation* spots, so three is
    // the conservative reading of an ordinary one.
    //
    // **The Mining training guide's own figures cannot judge this and must not
    // be fitted against**, which is why `gathering_overhead.FITTED` no longer
    // names Mining. All three of its rows are unusable for the purpose, each
    // for its own reason: granite's 87,000 is labelled `Granite (3-tick)` and
    // the guide says outright the method "is not worth doing without tick
    // manipulation", a technique this model has no representation of; gem rocks'
    // 46,000 and iron's 45,000 are the *bottom* of ranges quoted against level
    // bands (`46,000-75,000 ... at levels 50-99`, `45,000-55,000 below level
    // 60`) where the harness evaluates at 99; and iron's second band,
    // `70,000-80,000 from level 60`, is the Mining Guild, where ores respawn at
    // twice the rate - a location property, not a rate.
    //
    // What the model does answer for is the band it can be compared to
    // honestly. Iron below 60, three rocks, dragon pickaxe: 47,400 at level 45
    // rising to 53,900 at 60, against a published `45,000-55,000 below level
    // 60`. A band reproduced across its whole span is better evidence than the
    // single point the old constant was fitted to.
    {"Mining", [] {
        SkillProfile p;
        p.tool_axis = "interval" ;
        p.worked = 3.0;
        p.node_seconds = 0.6;
        p.hops = true;
        // **Forty-eight, and the wiki counted them.** The Shilo Village Mine
        // page states the underground portion "contains an additional 48 gem
        // rocks", which is the rare case where the count `worked_at` wants is
        // published outright rather than judged. The exact figure barely
        // matters and that is the point: anything above nine puts 59.4 seconds
        // of respawn below the rolling, so the rate stops depending on the
        // count at all and becomes what the success chart says. An entry that
        // is insensitive to its own value is one that cannot be a fit in
        // disguise.
        // **Eighteen, counted off the page like the gem rocks below.** The
        // Camdozaal Mines location table lists eighteen barronite spots, and
        // the exact figure matters no more here than it does there: four is
        // already enough that a twenty-second yield covers a sixty-second
        // respawn and the wait disappears.
        p.worked_at = {{"gem rocks", 48.0}, {"barronite rocks", 18.0}};
        // **Guaranteed, and Mod Ash said so.** `Rune essence (rock)` quotes
        // him: "the essence rock doesn't have a random roll based on your stat
        // like other rocks do - it's like everyone gets a 100% chance at any
        // level. But a better pickaxe can let you roll more frequently." So the
        // rock is charted nowhere because there is nothing to chart, and the
        // rate is the pickaxe interval alone. Both essences share the rock -
        // the challenges name `Rune Essence rock` and differ only in what comes
        // out of it - so one entry answers for both.
        p.fixed_chances = {
          {"rune essence", {1.0, kConfirmed}},
          // **Digging never fails and the spot never runs out**, so the whole
          // of a soil spot is its four-tick cadence - see `fixed_interval`,
          // which is what lets a trowel be priced at all in a skill costed
          // off pickaxes. One entry answers all five spots: upstream
          // disambiguates them by location and they are the same action.
          {"soil", {1.0, kConfirmed}},
          // **One published figure, so one flat chance and not a curve.**
          // `Ancient essence crystals` states "at level 90 mining with a
          // crystal pickaxe and Prospector kit, players can expect ~10,000
          // mining xp per hour" against 13.5 xp a mine, and that is the only
          // number anywhere - the essence *quantity* climbs with level but
          // the experience does not, so nothing says the chance moves either.
          // Recovered through `gathering_overhead --stated-curves`, which is
          // why it is `INFERRED`: one parameter against one observation is
          // the weakest shape this file has, and the ladder cannot help
          // because the rock is far easier than its level implies - level 75
          // interpolated gives 2,512/hr against a published 10,000.
          {"ancient essence crystals", {0.34, kInferred}},
          // **Certain, and at a cadence no pickaxe changes** - an
          // amalgamation averages 2.5 ticks whoever swings at it, which is
          // why it needs a `fixed_interval` as well as a chance. It is a
          // quest-line action rather than a training method and the rate it
          // comes out at says so.
          {"amalgamation", {1.0, kConfirmed}},
          // Certain like the ordinary clay it is, and paying the same token
          // 5 experience - the level 70 on the challenge gates the Cam Torum
          // mine rather than the swing. That is why the ladder is wrong for
          // it and a stated chance is right: interpolated at 70 it would
          // borrow adamantite's odds and read a fifteenth of the truth.
          {"soft clay rocks", {1.0, kConfirmed}},
          // **The three Ghorrock salts never fail; what they do is run out.**
          // Each page states it and Mod Ash is quoted for the figure - "it's
          // a flat 1/7 chance of depletion" - so the roll is certain and the
          // 5.4-second respawn is charged once per seven mines. See `yields`,
          // which is where that half lives; without it the model charges a
          // fresh respawn for every 5 experience.
          {"te salt rocks", {1.0, kConfirmed}},
          {"urt salt rocks", {1.0, kConfirmed}},
          {"efh salt rocks", {1.0, kConfirmed}},
          // **The fourth salt, and the one that never runs out at all.** The
          // deposit in Duke Sucellus' chamber is certain like the Ghorrock
          // three and has no depletion to charge, so its whole rate is the
          // pickaxe: 5 experience every 2.83 ticks is 10,601/hr with a dragon
          // pickaxe, against a reported 10.6k. Nothing is fitted - the two
          // halves are the mechanic and the tool table, and they multiply out
          // to the observed figure on their own.
          {"salt deposit", {1.0, kConfirmed}},
          // An ash pile never fails either; what it costs is the walk to the
          // next one. See `node_seconds_at`, which is where that half lives.
          {"ash pile", {1.0, kConfirmed}},
          {"volcanic ash", {1.0, kConfirmed}},
        };
        // The same rock, from the same page: it holds "an unlimited supply of
        // essence and never deplete". Its `{{Mining info}}` `time` is `N/A`,
        // which is the infobox saying the same thing.
        //
        // **A crashed star is the other kind of endless**, for the length of a
        // visit rather than for ever: it degrades through its tiers over hours
        // and you mine one spot for about forty minutes, so within the loop
        // being priced there is no depletion, no respawn and nowhere to hop.
        // The wiki's own figure is quoted the same way - "mining consistently"
        // with the time spent *locating* stars named separately as what makes
        // a real hour vary - so this prices an hour at a star, not an hour of
        // the activity.
        p.endless = {
          "rune essence", "shooting star", "shooting stars", "soil",
          // The crystals move rather than deplete - "only one spot will be
          // active at a time, switching between two other nearby spots
          // randomly with 60 to 90 seconds between each movement" - so there
          // is nothing to wait for, and the following-around is inside the
          // published figure the chance was recovered from.
          "ancient essence crystals",
          "salt deposit",
          // **Two deposits taking turns, so there is never a wait.** "Only
          // one of the two deposits is active at a time; the moment one
          // depletes, the other replenishes" - and one lasts four to five
          // minutes, so what a depletion costs is a walk across the room
          // every few hundred seconds. That is below the resolution of
          // anything else here.
          "rubium deposit",
          // The same two-deposit dance as rubium, and stated the same way:
          // "two deposits are located close together in the mine, with only
          // one of them being minable at a time. The minable deposit
          // alternates regularly every 4.5 to 5 minutes."
          "infernal shale deposit",
        };
        // **Two curves recovered from published rate tables**, where the wiki
        // charts neither rock but quotes hourly figures against level for both.
        // The fit is `gathering_overhead.fit_stated_curves`; re-run it rather
        // than editing these by eye.
        //
        // - `Rubium rocks` tabulates seven rows from 48 to 99 on its own page.
        //   At 30 xp an action and a rock that yields about seven splinters
        //   before depleting, the hop amortises to a twelfth of a second and
        //   the loop is pure rolling. 7/7 within 1.25x, geometric mean 0.999.
        // - `Pay-to-play Mining training` tabulates calcified rocks in two
        //   columns, 3-tick and not. **The second is the one taken**, for the
        //   same reason granite is refused as a target entirely: this model has
        //   no representation of tick manipulation, and fitting to a column
        //   that assumes it would bury the technique inside a success chance.
        //   6/6 within 1.25x, geometric mean 1.000, and the calcified figures
        //   are quoted against the cycle below rather than against a hop: the
        //   first version of this pair was fitted before that cycle existed and
        //   read 1.22x fast at every level afterwards while still looking
        //   converged, which is why the harness now fits through `rate_at`.
        //
        // A negative `low` is not a parse error - amethyst's real chart is
        // -18/10. It means the rock is unmineable well above its own
        // requirement, which is what the published rows say.
        // Four ticks, flat, for a spot dug with a trowel rather than swung at
        // with a pickaxe. See `SkillProfile.fixed_interval`.
        p.fixed_interval = {{"soil", 4.0}, {"amalgamation", 2.5}};
        // **Six and a half seconds of running per pile, and the running is the
        // method.** Ash piles are certain, yield four, and respawn in thirty
        // seconds - none of which binds, because sixteen of them scattered over
        // the Fossil Island Volcano are cycled in minutes. What is left is the
        // distance, which no page states in seconds, so it is recovered from
        // one that states the outcome: "at high Mining levels, it is possible
        // to obtain over 6,500 ash per hour", against 10 experience per drop
        // "regardless of the number of ash mined at once" and six ash a mine at
        // 97. That is 10,833/hr, and 6.5 seconds reproduces it.
        //
        // One parameter against one observation, the weakest shape here - but
        // the alternative was charging a volcano the same tick that three
        // touching iron rocks cost, which read 14,400/hr.
        p.node_seconds_at = {{"volcanic ash", 6.5}, {"ash pile", 6.5}};
        // **Refused because it is not mining**, which is the distinction
        // `refuses` exists for. A rockfall in the Motherlode Mine is an
        // obstacle in the player's way - clearing one is what lets the ore vein
        // beside it be worked, and that vein is `pay-dirt`, already priced.
        // Nobody trains on rockfalls, and offering a rate for one would put a
        // method in the band walk that no player would ever pick.
        //
        // **Belt and braces today**: nothing charts a rockfall, so it is
        // refused for want of a curve before this is reached. The entry is here
        // to say the refusal is a decision rather than a gap, and to hold if a
        // chart ever appears.
        // **A refusal matches every name the challenge offers, so check what
        // else generates that name before adding one.** `infernal shale rocks`
        // was tried here and could not work: the rock rewrite turns the
        // *deposit's* `Output: Infernal shale` into `Infernal shale rocks` too,
        // so refusing the rocks refused its sibling as well - which showed up
        // as the deposit's curve fitting to nothing at all. Both are priced
        // now, but the trap is general: anything keyed by name can catch a
        // method that merely generates that name.
        p.refuses = {
          {"rockfall", "an obstacle in front of the vein, and the vein is priced"},
          // **A different object that shares a name with the rocks.** The
          // monolith's `Output` is `Sunstone` like theirs, so it reached
          // their curve and their 28 experience through the rock rewrite and
          // priced at 43,864/hr. It is a quest-line object paying 15, with no
          // chart of its own, so the honest answer is nothing.
          {"sunstone monolith", "a quest-line object paying 15, with no chart of its own"},
          // **Legitimately worth nothing.** `Lunar ore`'s own infobox states
          // `xp = 0`, so the model refuses it for want of a numerator - and
          // that reads as a gap rather than as the answer. Naming it here
          // says the difference: there is nothing missing, mining it simply
          // pays no experience and it is not a training method.
          {"lunar ore", "its own infobox states xp = 0, and the zero is the answer"},
          // **Not a rock so much as a spawner.** Mining an elemental rock
          // summons a monster; killing the monster is what drops the ore, and
          // the swing itself pays nothing. Refused for the same reason lunar
          // ore is - the zero is the answer, not a missing figure - and the
          // combat half is not this module's to price.
          {"rock (elemental)", "a spawner - the swing pays nothing and the kill is combat's"},
          // **Below the floor this project will quote.** Panning pays so
          // little that the estimator's own 1,000/hr default would outrank
          // anything honest here, so it is not offered as a training method
          // at all rather than offered as the worst one.
          {"panning point", "pays less than the floor this project would quote"},
        };
        p.stated_curves = {
          {"rubium rocks", {69.0, 247.5}},
          {"calcified rocks", {-11.5, 177.5}},
          // **Solved from two points the page states in prose**, rather than
          // fitted against rates like the pair above: "mining another
          // sunstone rock with momentum active will have a higher chance to
          // succeed, scaling from 75% success rate at level 50 Mining to a
          // 100% success rate at level 92". Two points determine the game's
          // own linear interpolation exactly, and this pair reproduces both -
          // 0.7539 at 50, within the 1/256 quantum of 0.75, and 1.0000 at 92.
          //
          // **It is the *momentum* curve, and that is what makes the whole
          // entry `INFERRED` rather than confirmed.** A sunstone roll has two
          // chances - one with momentum and one without - and the wiki
          // publishes only the first. Modelling the pair properly is a
          // two-state chain: succeed and you hold momentum for 5 ticks, which
          // is inside the next roll whatever pickaxe you hold, so you stay;
          // fail and you drop back to a base chance nothing states. Charging
          // the momentum curve for every roll assumes you never drop out,
          // which is **exact at level 92 and above** - there the momentum
          // chance is 1, so a chain that enters the momentum state never
          // leaves it - and optimistic below, by however much the unpublished
          // base chance is worse.
          {"sunstone rocks", {117.4, 265.6}},
          // **Two rows, two parameters - exactly determined and no more.**
          // The deposit page tabulates 5,000/hr at level 75 and
          // 10,000-11,000 at 97, and the low end of the second is taken for
          // the same reason the 3-tick column is refused elsewhere: the
          // conservative reading of a range this model has no way to earn the
          // top of. It reproduces both at 0.99x, which is arithmetic rather
          // than agreement at two points against two parameters - the
          // evidence here is that the *shape* is the game's linear
          // interpolation, not that the fit converged.
          {"rubium deposit", {-38.0, 30.5}},
          {"infernal shale deposit", {-15.5, 24.0}},
          // **The rocks beside it share that curve, and the wet cloth is out
          // of scope on purpose.** Every figure published for
          // `Infernal shale rocks` is Jim's wet cloth - 40-50k "with decent
          // execution", "over 60k" with perfect timing, and the money-making
          // guide's 35,960 the scrape holds - and this model has no
          // representation of that technique, exactly as it has none of the
          // 3-tick granite it also declines to price.
          //
          // **This was left uncurved once, so that the observed figure would
          // survive, and that was the wrong call.** The layering exists to
          // prefer the model, and a wet-cloth measurement is not a
          // measurement of the method the model prices; keeping it meant the
          // estimator quoting a technique it cannot represent for one rock
          // while refusing to for granite. The rocks are priced as ordinary
          // mining and the cloth is simply not modelled.
          //
          // The deposit's own curve is the base, being the same shale at the
          // same level with the same experience table, and the page's only
          // remark about the rocks - "seem to be between iron and coal in
          // time to mine" - is deliberately *not* used: read as a chance it
          // gives 45,400/hr at level 78, which is inside the wet-cloth range
          // and so cannot be what mining them without the cloth costs.
          // Against the shared curve the cloth reads as a 4-7x speed-up,
          // which is what "a powerful swing that can usually instantly mine
          // the rock" should be worth against a roll landing about one time
          // in ten.
          {"infernal shale rocks", {-15.5, 24.0}},
        };
        // 28 rather than the infobox's `23-28`, for the same reason: the 28 is
        // what momentum pays and the model above assumes momentum. **The 20%
        // is not part of this** - the page gives it as "a 20% chance to mine an
        // additional chunk", which is a second sunstone in the bag and not a
        // second lot of experience, so it changes the loot and not the rate.
        p.stated_experience = {
          {"sunstone rocks", 28.0},
          // **Forty, and the wiki did the arithmetic.** A rubium geode pays
          // one of eleven equally-likely figures from 10.0 to 100.0 and the
          // page tabulates them with the average underneath: exactly 40.00.
          // The infobox writes the same thing as `xp = 10-100`, which is a
          // range, so the scrape takes the low end - pricing every geode at
          // a quarter of what it pays.
          {"rubium deposit", 40.0},
          // **42.73, weighted, and the wiki weighted it.** Infernal shale
          // pays one of ten figures from 13.2 to 100.0, nine at 1/11 and the
          // 100 at 2/11, and the deposit page tabulates the average
          // underneath. Keyed on the shale rather than on either rock,
          // because `Infernal shale` is the `Output` both name and it is the
          // shale that pays. Neither page carries a `{{Mining info}}` this
          // could have been scraped from - the deposit's is a `{{Skill info}}`
          // and writes it `13-100` besides.
          {"infernal shale", 42.73},
        };
        // Both figures are the pages' own. See `SkillProfile.yields`.
        // Both spellings, because the join reaches whichever the challenge
        // names first and `Mine ~|nickel ore|~` offers its `Output` before its
        // `Objects` - keyed one way it silently kept charging the full respawn.
        p.yields = {
          {"rubium rocks", 7.0},
          {"nickel rocks", 9.0},
          {"nickel ore", 9.0},
          // A flat 1/7 chance of depleting per mine is seven mines a rock on
          // average. **Basalt is in the same quote and is not in the same
          // branch above** - it has a real chart, so only its yield is stated
          // here; the salts needed both halves.
          {"te salt rocks", 7.0},
          {"urt salt rocks", 7.0},
          {"efh salt rocks", 7.0},
          {"basalt rock", 7.0},
          {"basalt rocks (mining)", 7.0},
          // **"Unlike other ore rocks, ash piles can be mined several times
          // before being depleted. Ash piles have a 1/4 chance of being
          // depleted when they are mined."** Four mines a pile, and it is
          // what makes the 30-second respawn stop binding entirely - sixteen
          // piles emptied every fourth swing are cycled in minutes, so the
          // limit is the mining and the running and never the wait.
          {"ash pile", 4.0},
          {"volcanic ash", 4.0},
        };
        // 70 seconds of yielding against a 30-second respawn - the guide states
        // the first, the infobox the second. See `SkillProfile.stated_cycles`.
        // **Both of barronite's halves are on its own infobox**, which is the
        // only page in the export stating a depletion time beside a respawn:
        // `time = 1 minute` against `typename = Depletion time, type = 20
        // seconds`, and the prose repeats it - "rocks deplete 20 seconds after
        // they start being mined". A rock that yields for twenty seconds is a
        // duty cycle, and priced as a restock instead it read 2,880/hr, as
        // though sixty seconds bought one shard.
        p.stated_cycles = {
          {"calcified rocks", {70.0, 30.0}},
          {"barronite rocks", {20.0, 60.0}},
        };
        // **Three rocks nobody charted, interpolated from the ones either
        // side.** See `_ladder_curve` for the arithmetic and the hold-out
        // measurement. Daeyalt opens at exactly silver's level, so it takes
        // silver's chart outright rather than interpolating anything.
        p.interpolated = {
          "lovakite ore", "lovakite rocks",
          "nickel ore", "nickel rocks",
          "daeyalt ore", "daeyalt rocks",
        };
        // The nine standard ores, in level order. Multi-series rocks are out on
        // purpose - see `SkillProfile.curve_ladder`.
        p.curve_ladder = {
          "copper rocks",
          "blurite rocks",
          "iron rocks",
          "silver rocks",
          "coal rocks",
          "gold rocks",
          "mithril rocks",
          "adamantite rocks",
          "runite rocks",
        };
        return p;
      }()},
    // **A fishing spot does not deplete**; it relocates. Five ticks a roll is
    // the game's rather than a fit - net, bait, harpoon and cage share it - and
    // what the fit moves is the bank run, which every published Fishing figure
    // has inside it where every published Woodcutting one does not.
    //
    // `Miscellaneous` is deliberately absent, which refuses barbarian fishing:
    // it is a **cascading** roll (sturgeon, then salmon, then trout, each on
    // the previous one failing) and this model rolls once. Priced as a single
    // roll it read 0.73x, and the gap is the mechanic rather than the constant.
    {"Fishing", [] {
        SkillProfile p;
        p.depletes = false;
        p.strict_kinds = true;
        p.roll_ticks_by_kind = {
          {"Small net", 5.0},
          {"Big net", 5.0},
          {"Bait", 5.0},
          {"Fly", 5.0},
          {"Harpoon", 5.0},
          {"Lantern harpoon", 5.0},
          {"Small net, Big net", 5.0},
          // The calculator's catch-all, and it really is one - see `refuses`.
          {"Miscellaneous", 5.0},
          // **Deep sea trawling, and the interval is a derivation.** Each
          // shoal rolls every 3 ticks, or every 2 if the net is clicked each
          // tick, and its own success chart says how often that roll lands.
          // Three of the four money-making guides agree that fish an hour is
          // `9,880 x chance` - within 4% of each other - which against the
          // quarter-experience every one of them applies is a roll every 2.43
          // ticks, sitting inside the bracket the page states.
          {"Trawling", 2.43},
          // **Marlin is scarcity, not slowness.** Its guide implies 5,610
          // rather than 9,880 because marlin shoals are the rarest and the
          // hour is spent sailing between them; the roll at one is the same.
          // One constant against one observation, so its 1.01x is arithmetic.
          {"Trawling (scarce)", 4.28},
          //
          // **Haddock and giant krill are the two rows nothing checks.** No
          // guide costs either, so they are this constant extrapolated one
          // tier below where it was measured - 35,942/hr and 33,637/hr, which
          // continue the fall from yellowfin's 44,241 as the tier drops. The
          // experience is read (a shoal states it, and the krill's is
          // recovered from its rod figure) and the chance is charted; the
          // pace is the extrapolation.
          //
          // Each shoal is priced on *its own* experience rather than on the
          // mix of fish it really yields, which the guides do carry. That is
          // worth 5% at worst - yellowfin reads 0.949x because its shoal
          // gives more of the dearer fish than its own 155.5 - and it is what
          // lets the two uncosted shoals be priced at all, since nobody
          // publishes their mix.
        };
        // A shoal is caught from a boat and the guides quote it that way, so no
        // trip is charged - see `unbanked`.
        p.loop_at = {
          // **A bream is a leechfin with a different number on it.** Both are
          // big-net fish; the leechfin has a chart and a calculator row and
          // the bream has neither, so it borrows the one and takes its loop
          // from here. Its own experience is stated on its page.
          {"raw bream", "Big net"},
          // **The calculator files this spot under no loop at all**, so
          // `strict_kinds` refused it however well its chance were known.
          // Its own `{{Fishing info}}` names the tool - `Big fishing net` -
          // which is the loop the calculator would have given it, so this
          // reads the page rather than choosing a pace.
          {"fishing spot (civitas illa fortis)", "Big net"},
          {"bluefin shoal", "Trawling"},
          {"halibut shoal", "Trawling"},
          {"yellowfin shoal", "Trawling"},
          {"haddock shoal", "Trawling"},
          {"giant krill shoal", "Trawling"},
          {"marlin shoal", "Trawling (scarce)"},
        };
        // Barbarian fishing is trained by dropping, so its published figures
        // carry no bank run - see `unbanked`.
        p.unbanked =
        {
          "leaping sturgeon",
          "leaping salmon",
          "leaping trout",
          "bluefin shoal",
          "halibut shoal",
          "yellowfin shoal",
          "haddock shoal",
          "giant krill shoal",
          "marlin shoal",
        }
        ;
        p.assumed_curves = {{"raw bream", "Leechfin"}};
        // **One published point, so half solved and half borrowed** - weaker
        // than Mining's pair above, and said rather than hidden.
        //
        // `Fishing spot (Civitas illa Fortis)` is tagged "Needs skilling
        // success chart" and never charted, but its page states one row: "at
        // level 99, players can expect 20-30 house keys per hour and around
        // 2,000 Fishing experience". Its `{{Fishing info}}` gives 7.5
        // experience a catch and its drop table puts house keys at 1/10, so
        // that sentence says the same thing twice - 2,000/7.5 is **267 catches
        // an hour**, and a tenth of 267 is 26.7 keys, inside the 20-30 beside
        // it. Two figures written for different reasons agreeing is what makes
        // this evidence rather than a reading.
        //
        // A big net rolls every 5 ticks, so an hour is 1,200 rolls and the
        // chance at 99 is 267/1200 = 0.2225. Inverting `success_chance` there
        // gives `CIVITAS_HIGH`, which reproduces 2,004/hr and 26.7 keys.
        //
        // **The low end is borrowed and nothing checks it.** No level below 99
        // is published, so it comes from the shape of the only other level-1
        // net curve the wiki draws - raw shrimps at 48/256 - applied to this
        // high end. That is `assumed_curves`' kind of inference wearing
        // `stated_curves`' clothes, which is why the entry is `INFERRED` and
        // why a reader doubting the climb below 99 is right to.
        p.stated_curves = {
          {"fishing spot (civitas illa fortis)", {
              kCivitasHigh * kShrimpLow / kShrimpHigh,
              kCivitasHigh,
          }},
        };
        p.cascades = {
          // **Barbarian fishing, and the order is the mechanic.** The best
          // fish is rolled first and each failure falls through to the next,
          // which `Skilling success rate` documents under "Cascading
          // chances". Priced as a single roll these read 0.73x, because two
          // of the three rolls an action makes were going uncounted.
          {"leaping sturgeon", {"Leaping sturgeon", "Leaping salmon", "Leaping trout"}},
          {"leaping salmon", {"Leaping sturgeon", "Leaping salmon", "Leaping trout"}},
          {"leaping trout", {"Leaping sturgeon", "Leaping salmon", "Leaping trout"}},
        };
        // **The junk spots were left unpriced on purpose, and one of them is
        // now priced.** They are all the same thing - a spot that yields refuse
        // rather than fish, worth about 2,000 an hour at 99 - and the standing
        // decision was that none is a training method so costing one would only
        // put a floor-height band in front of a reader.
        //
        // **That reasoning still holds and the status was still wrong.** A band
        // that cannot win costs a reader nothing, because `training_bands`
        // takes a running maximum; what does cost them is `unpriced`, which
        // means "somebody should go and close this" and was saying it about a
        // decision. So Civitas illa Fortis is priced below - its page turned
        // out to state enough to solve, which is more than the comment
        // crediting it with "about 2,000" implied - and the big-net junk loot
        // is `refused` with its reason, which is what the other three needed
        // all along.
        //
        // `Fishing spot (The Stranglewood)` is the same shape as Civitas, level
        // 1 and 7.5 experience, and states no rate at any level - so it keeps
        // the refusal it already had rather than borrowing Civitas's curve:
        // two spots yielding refuse are not evidence about each other's
        // chance.
        //
        // **Camdozaal is left unpriced on purpose.** Raw guppy, cavefish,
        // tetra and catfish - everything at `Fishing spot (Camdozaal)` - have
        // their experience now, their own `{{Fishing info}}` states it, but no
        // `{{Skilling success chart}}` exists for any of them and no
        // guide costs them, so a rate would be invented rather than read. They
        // are also among the slowest methods in the skill, so nothing would
        // ever pick one: the cost of leaving them is a gap in the coverage
        // count and nothing in an estimate. Decided rather than overlooked.
        p.refuses = {
          // **Keyed by the challenge's `Output`, not by its node, and that
          // distinction is the whole entry.** The junk loot comes out of
          // `Fishing spot (big net, harpoon)` - the same object that yields
          // raw bass, cod, mackerel and shark - so naming the node refused
          // all four and dropped shark onto a money-making guide, measured.
          // `Big net junk loot` is upstream's own name for what this
          // challenge alone produces. Unlike Civitas illa Fortis beside it,
          // no page states a rate for it at any level, so there is nothing
          // to solve from and a chance would be invented.
          {"big net junk loot", (
              "yields refuse rather than fish and no page states a rate for it"
          )},
          // **Aerial fishing has no success roll at all** - "a catch
          // is guaranteed each time the bird is sent" - so there is
          // nothing here for a success curve to describe. It is priced
          // as one activity paying two skills by `costing/aerial.py`,
          // and refused from the node walk so it cannot be priced twice.
          //
          // **These four are priced, so the sentence is never printed.**
          // `coverage.REFUSED` renames an *unpriced* row, and `aerial.py`
          // answers for all four - it is here because a refusal states its
          // reason whether or not anybody reads it.
          {"greater siren", "aerial fishing never misses - costing/aerial.py prices it"},
          {"mottled eel", "aerial fishing never misses - costing/aerial.py prices it"},
          {"bluegill", "aerial fishing never misses - costing/aerial.py prices it"},
          {"common tench", "aerial fishing never misses - costing/aerial.py prices it"},
        };
        p.bank_seconds = 74.0;
        return p;
      }()},
    // **Traps are the mechanic, and they are published.** Box trapping, net
    // trapping and bird snaring run several traps at once, 1 to 5 across levels
    // 1 to 80, and the Wilderness allows a sixth for black chinchompas - which
    // the Hunter and Box trap pages both state, and which is the only reason
    // black reads faster than carnivorous when the two share a curve exactly.
    //
    // The intervals are still fitted, and they are the honest kind of fitted:
    // what the model cannot see is how often prey walks past a trap, which no
    // page publishes, so one number per loop stands in for prey density. Four
    // loops carry one, and `Deadfall`'s is a single row against a single
    // parameter - exactly identified, so its 1.00x is arithmetic rather than
    // agreement, the same standing as Mining's `node_seconds`.
    //
    // **`Bird snare` and `Pitfall` are absent because nothing published can
    // check them**, and `strict_kinds` therefore refuses both. They keep their
    // place in `parallel_kinds` all the same: the trap table is a fact about
    // those loops whether or not this model prices one.
    //
    // **`Bird snare` is the one interval derived rather than fitted, and it is
    // three inferences deep.** No page isolates a bird-snaring rate; the only
    // figure that mentions one is the training guide's "up to 20,000
    // experience per hour with two traps" for levels 15-21, which is ruby
    // harvests caught *while* two snares run. Subtracting what this model says
    // the butterflies pay at 21 - 13,018 - leaves 6,982 for the birds, and two
    // traps at a 0.578 chance on 61 xp put a bird in a snare every 60.6 ticks.
    // So it rests on the borrowed butterfly curve and on the butterfly interval
    // as well as on the guide, and should be the first thing re-derived if
    // either moves.
    //
    // It earns its place at the bottom rather than the top: a crimson swift is
    // 1,319/hr at level 1, which is the only thing at all between level 1 and
    // the butterflies at 15, and it beats the floor that stood there.
    //
    // **Anchored at two traps, so the five-trap end is extrapolation**, and it
    // reads too fast there: a cerulean twitch comes out at 25,416/hr at level
    // 60, above the swamp lizards nobody would leave for it. The suspect step
    // is that traps divide the interval, which assumes bird density scales with
    // how many snares you set rather than being a property of the area. Neither
    // cached map reaches a bird area, so no band moves on the evidence to hand;
    // a map that does should be read with this in mind, and one published
    // high-level figure would settle it.
    //
    // The residual is density and reads as density. The two Wilderness rows sit
    // slow (black chinchompa 0.77x, black salamander 0.69x) and the lowest-level
    // row sits fast (swamp lizard 1.48x), which is what one number per loop
    // buys against guides quoting their best spot.
    {"Hunter", [] {
        SkillProfile p;
        p.depletes = false;
        p.strict_kinds = true;
        p.roll_ticks_by_kind = {
          {"Falconry", 10.0},
          {"Box trap", 90.0},
          {"Deadfall", 105.0},
          {"Net trapping", 154.0},
          {"Crab trapping", 57.0},
          {"Butterfly net", 7.0},
          {"Bird snare", 61.0},
          // **Two observations, one parameter.** Both antelopes are certain
          // catches, so their published rates say only how often one walks
          // into a pit: 30.0 ticks off the moonlight figure and 27.3 off the
          // sunlight one, which 28.5 splits at 1.05x and 0.96x.
          {"Pitfall", 28.5},
          // **Borrowed from box trapping, not fitted**, because nothing
          // publishes a rabbit-snaring rate to fit against. The Hunter page
          // groups rabbit snaring with box, net and bird as the four loops
          // run several traps at a time, so a rabbit approaching a snare is
          // taken to happen as often as a chinchompa approaching a box. That
          // makes every white-rabbit rate `INFERRED` - see `inferred_loops`.
          {"Rabbit snare", 101.0},
          // Fitted against feldip weasel and razor-backed kebbit, the two
          // tracked creatures with published rates.
          {"Tracking", 21.5},
          // **Borrowed from box trapping, which is what it is.** A magic box
          // is placed and an imp walks into it, and imps are ordinary fixed
          // spawns that keep to their wander radius rather than the roaming
          // world spawns their name suggests - so the density a box-trap
          // interval encodes is the right kind of quantity here, where it is
          // not for a wandering impling. Nothing publishes an imp rate, so
          // this is `INFERRED` like rabbit snaring.
          {"Magic box", 90.0},
          // **A dig and the run to the next casting.** One tick to dig, four
          // to reach the next spot, and it repeats without limit.
          {"Digging", 5.0},
          // `Goat hunting`: "a little over 6 ticks on average to catch each
          // goat ... approximately 900 goats per hour can be processed",
          // which is 4 seconds and is what this reproduces.
          {"Goat pit", 6.667},
          // `Stymphike`: click, then wait. The page's own estimate is
          // 120,000-143,000/hr and 65 ticks against 1,350 experience puts it
          // at 124,615.
          {"Stymphike", 65.0},
        };
        // **What the calculator groups by is not always what the game does.**
        // The export names the trap in each challenge's `Items`, which is the
        // better authority: a tropical wagtail carries `Bird snare` where the
        // calculator states no loop at all, and a white rabbit carries
        // `Rabbit snare` where the calculator files it under `Other` next to an
        // imp.
        p.loop_at = {
          {"tropical wagtail", "Bird snare"},
          {"rabbit hole", "Rabbit snare"},
          {"white rabbit", "Rabbit snare"},
          // `Other` is the calculator's shrug, and the wiki's own name for
          // this is magic box trapping.
          {"imp", "Magic box"},
          // No calculator row at all, so no loop comes with its experience -
          // the export names the trap in `Items`.
          {"letvek (hunter)", "Box trap"},
          // Three activities the calculator states no loop for, each its own
          // technique: a spade, a baited pit and a spear.
          {"sandworm castings", "Digging"},
          {"wyrmscraig goat", "Goat pit"},
          {"stymphike", "Stymphike"},
        };
        p.inferred_loops = {"Rabbit snare", "Magic box"};
        // **The pitfall five, and the two kinds of number in one place.** The
        // antelope pages state the odds outright - "players will always succeed
        // in hunting sunlight antelopes" - so those are readings. The three
        // cats hunted the same way have no chart anywhere and no prose either;
        // half is a stand-in so the method has a number, and it is marked as
        // one. Anything that turns up about them replaces it.
        p.fixed_chances = {
          {"sunlight antelope", {1.0, kConfirmed}},
          {"moonlight antelope", {1.0, kConfirmed}},
          // **A dig always yields**; the sandworm chart is the split between
          // a bucket of sandworms and one of sand, and its two series sum to
          // one. Same for the goat and the stymphike, whose published rates
          // are quoted as a flat catches-per-hour with no failure in them.
          {"sandworm castings", {1.0, kConfirmed}},
          {"wyrmscraig goat", {1.0, kConfirmed}},
          {"stymphike", {1.0, kConfirmed}},
          {"spined larupia", {0.5, kGuess}},
          {"horned graahk", {0.5, kGuess}},
          {"sabre-toothed kyatt", {0.5, kGuess}},
        };
        // **Three butterflies the wiki has not charted, given the worst chart
        // it has.** `Category:Needs skilling success chart` lists ruby harvest,
        // snowy knight and sapphire glacialis; black warlock, sunlight moth and
        // moonlight moth are charted and climb identically, differing only in
        // what they are worth where they open. Black warlock opens lowest, so
        // it is the one lent - an assumed curve should be the pessimistic one.
        // Delete an entry when its own chart appears; do not update it.
        p.assumed_curves = {
          {"ruby harvest", "Black warlock"},
          {"snowy knight", "Black warlock"},
          {"sapphire glacialis", "Black warlock"},
          // **The wiki says this one outright**: "The hunting technique is
          // the same as for chinchompas", and the ferret is on
          // `Category:Needs skilling success chart` like the butterflies
          // above. Its two box-trap siblings, the embertailed jerboa and the
          // letvek, say no such thing and stay refused - a shared trap is not
          // a shared chance, and the sentence is what makes this one safe.
          // **Every box-trap creature is the same technique**, which the
          // ferret's page says outright - "The hunting technique is the same
          // as for chinchompas" - and which the trap itself implies for the
          // rest. Only the carnivorous chinchompa is charted; the others
          // borrow that chart moved to their own level.
          {"ferret (hunter)", "Chinchompa (Hunter)"},
          {"embertailed jerboa", "Chinchompa (Hunter)"},
          {"letvek (hunter)", "Chinchompa (Hunter)"},
          // **Noose-wand tracking, of which one of five is charted.** Polar
          // kebbit carries the chart and the other four are the same trail
          // followed to the same burrow, so they borrow it. Unlike the box
          // traps this one can be *checked*: two of the five have published
          // rates, and the interval fitted against them lands within 6% of
          // both.
          {"common kebbit", "Polar kebbit"},
          {"feldip weasel", "Polar kebbit"},
          {"desert devil", "Polar kebbit"},
          {"razor-backed kebbit", "Polar kebbit"},
        };
        p.refuses = {
          // **`Butterfly net` is a grab-bag, the way Fishing's
          // `Miscellaneous` is**, and the twelve implings in it share the
          // tool and nothing else. A butterfly field puts one in front of
          // you; an impling is a rare wandering spawn you chase, and the
          // seven-tick interval is fitted against ruby harvest and
          // sapphire glacialis, which are neither. Nothing published
          // prices an impling, so there is no way to tell how far wrong
          // that would be - and unrefused they took 50 -> 99 on the
          // second cached map at 24,750/hr, which is a whole climb
          // decided by an extrapolation.
          {"baby impling", "a wandering rare spawn, and no published figure prices one"},
          {"young impling", "a wandering rare spawn, and no published figure prices one"},
          {"gourmet impling", "a wandering rare spawn, and no published figure prices one"},
          {"earth impling", "a wandering rare spawn, and no published figure prices one"},
          {"essence impling", "a wandering rare spawn, and no published figure prices one"},
          {"eclectic impling", "a wandering rare spawn, and no published figure prices one"},
          {"nature impling", "a wandering rare spawn, and no published figure prices one"},
          {"magpie impling", "a wandering rare spawn, and no published figure prices one"},
          {"ninja impling", "a wandering rare spawn, and no published figure prices one"},
          {"crystal impling", "a wandering rare spawn, and no published figure prices one"},
          {"dragon impling", "a wandering rare spawn, and no published figure prices one"},
          {"lucky impling", "a wandering rare spawn, and no published figure prices one"},
        };
        p.certain_kinds = {"Crab trapping"};
        // **The deadfall is here for the second reason `parallel_kinds` gives
        // and not the first.** The scraped multi-trap table is about box, net,
        // bird and rabbit; the deadfall's own limit is flat and lives in
        // `worked_by_kind`. What membership buys is that two traps set at once
        // divide the rolling interval, which is the whole point of the change.
        p.parallel_kinds =
        {
          "Box trap",
          "Net trapping",
          "Bird snare",
          "Rabbit snare",
          "Crab trapping",
          "Deadfall",
          // The `Magic box` page carries its own copy of the trap table,
          // identical to the Hunter page's, so the skill-wide steps serve
          // it and no second table is needed.
          "Magic box",
        }
        ;
        // **Stated as one number by the update that introduced it**: "the
        // deadfall trap limit has increased from 1 to 2" (19 August 2026,
        // `Summer Sweep Up - Hunter & Skilling`), repeated on the `Deadfall`
        // page itself. No level appears in either statement, which is why this
        // is flat rather than a table.
        p.worked_by_kind = {{"Deadfall", 2.0}};
        // **The one creature the two-trap change exempts**, and the same
        // update says so in the same breath: "maniacal monkeys remain limited
        // to one trap". It is also the row `Deadfall`'s 105-tick interval is
        // fitted against - `wiki:hunter`'s 51,000, reproduced at 1.00x - so
        // keeping it at one trap is what leaves that fit standing rather than
        // silently making it 1.6x its own source.
        //
        // **Which also means the two-trap end is unanchored**, the caveat
        // `Bird snare` carries one step further out: the only published
        // deadfall figure is the exempt creature's, so nothing checks that a
        // second boulder really halves the wait. It is the same assumption
        // every other trap loop here makes, and it is a doubling from the
        // anchor rather than bird snaring's 2-to-5, so it is carried without a
        // provenance cap - but one published post-rebalance figure for any of
        // the five would settle it, and that is the first thing to look for.
        p.worked_at = {{"maniacal monkey (hunter)", 1.0}};
        p.parallel_bonus = {
          {"black chinchompa (hunter)", 1.0},
          {"black salamander (hunter)", 1.0},
        };
        return p;
      }()},
    // **Both halves of Thieving are published outright; neither is fitted.**
    //
    // *Pickpocketing*: "NPCs may be pickpocketed every two ticks (1.2 seconds)"
    // and a failure "prevents the player from ... further pickpocketing for
    // eight ticks (4.8s)". The roll already charges two of those eight, so the
    // stun costs the other six - 3.6 seconds - which is what `fail_seconds`
    // means. This is what supersedes `wiki:pickpockets`, and non-circularly.
    //
    // **That source is a flat cadence with no success chance in it at all**,
    // which is worth measuring rather than assuming, because it is what
    // decides whether the guide can judge this model. Across all twenty-one
    // pickpocket rows the export joins, `published / experience` is 1028.57 -
    // `3600 / 3.5` - to five figures on eighteen of them and within 3% on the
    // other three. So the guide prices every target at 3.5 seconds a
    // pickpocket whether it fails once in twenty or two times in five.
    //
    // That is why the model disagrees with it in *both* directions and why
    // neither reading is a defect: a warrior at 94% success comes out 2.34x
    // the guide, and a vyre at 59% comes out 0.59x. `TestThePickpocketGuideIs
    // AFlatCadence` pins the measurement so a later "the model is 2.3x fast on
    // pickpockets" cannot be answered by moving `fail_seconds`.
    //
    // *Stalls*: a stall hands over one item and restocks, so the published
    // restock time is the floor and `Tables.respawns` carries it for all
    // thirty. Two ticks is **the game's minimum interaction cadence rather
    // than a measurement**, and it is deliberately a lower bound: the floor is
    // a `max`, so a rolling time that is too short can only make the respawn
    // win, which it does for every stall the wiki tabulates a rate for.
    // A failed stall steal costs the attempt and nothing else - there is no
    // stun - hence `fail_seconds_by_kind`.
    //
    // *Loops from the infobox*: a `Thieving info` states its own `type`, and
    // that is the input this skill was actually short of - see
    // `remote/gathering.LOOP_INFO_TEMPLATES`. `strict_kinds` refuses a node
    // with no loop, so 240 scraped experience figures moved nothing on their
    // own; with the loop beside them, ten methods join.
    //
    // `Other` stays unmeasured and `strict_kinds` refuses it.
    {"Thieving", [] {
        SkillProfile p;
        p.depletes = false;
        p.strict_kinds = true;
        // **A chest cycle is not a stall's.** A stall is two ticks of clicking
        // against a restock that is nearly always the longer of the two, so its
        // interval barely shows. A chest has to be searched for traps, opened
        // and looted, and at the one location anybody publishes a rate for you
        // walk between three of them - which is the whole cost, since three in
        // rotation means the restock never binds. **One parameter against one
        // observation**, the same standing as Mining's `node_seconds`: 15.5
        // ticks is what reproduces the Rogues' Castle figure of 270,154/hr.
        //
        // **This used to say "nothing else published can check it", and
        // something did.** `Chest (Aldarin Villas)` states 400 successful opens
        // an hour at level 60, which 15.5 ticks misses by 2.9x - so the number
        // is a measurement of Rogues' Castle rather than of a chest. What
        // differs is whether an attempt can fail: at Rogues' Castle every one
        // succeeds, so the cost per chest is the *walk* to the next of three,
        // where a chest you fail at stays shut in front of you and is retried
        // in place. The fallible ones therefore name their own interval in
        // `fixed_interval` rather than sharing this one.
        // **A door is an obstacle and `costing/shortcuts.py` already prices
        // one.** Eight ticks an attempt is that module's `SHORTCUT_TICKS`,
        // borrowed outright: an Agility shortcut and a picked lock are the
        // same shape - a thing in the way, an experience for getting past it,
        // and no page anywhere stating how often you can do it. Measured over
        // the whole wiki, **not one of the 22 `Door`/`Trap`/`Trapdoor` pages
        // carries a `time`**, so there was nothing inside the family to infer
        // from and the borrow is from the nearest published obstacle instead.
        //
        // `inferred_loops` marks what that costs: a borrowed interval caps the
        // whole rate at `INFERRED` however well charted its chance is.
        //
        // **What the numbers say is that doors are bad methods**, which is
        // `shortcuts.py`'s own finding about shortcuts: 2,250/hr for the
        // Underground Pass cage up to 37,500 for the Yanille Dungeon door,
        // against a Rogues' Castle chest at 271,626.
        p.roll_ticks_by_kind = {
          {"Pickpocket", 2.0},
          {"Stalls", 2.0},
          {"Chests", 15.5},
          {"Door", 8.0},
          {"Trapdoor", 8.0},
        };
        // **A chest that can fail is retried, not walked away from.** See the
        // note above for why that is a different cadence from the 15.5 ticks
        // beside it.
        //
        // 6.8 ticks is what reproduces `Chest (Aldarin Villas)`'s own published
        // figure - "at level 60 Thieving, approximately 400 chests can be
        // successfully opened per hour" - **against the curve that figure
        // assumes**, which `Thieving training` states in the same breath:
        // "bring a lockpick and some stamina or super energy potions". At the
        // lockpick series that is 883 attempts an hour, so 4.08 seconds each.
        // The chance spent afterwards is still the plain one, because a
        // lockpick is an item this map may not hold - the same split
        // `costing/pickpocket.py` makes between what a published figure is
        // calibrated on and what an estimate here is allowed to assume.
        //
        // One parameter against one observation, like the 15.5 above, and the
        // second published sentence is the residual rather than a second fit:
        // "without a lockpick or energy potions, only rates up to 40,000 can be
        // expected" over levels 36-45, where this reads 37,905 to 46,868. High
        // at the top of that band, because losing the potions lengthens the run
        // back from the failure teleport and nothing here has a term for it.
        //
        // **The Isle of Souls chest borrows that number and is the weaker of
        // the two.** Nothing publishes a rate for it, but its own page
        // describes the same mechanic in the same words - "it is possible to
        // trigger a trap and get teleported out of the dungeon" - so it is a
        // fallible chest retried in place, and 15.5 ticks would price it as a
        // walk between three that never fail. That is `INFERRED` in this file's
        // own vocabulary: a measurement of the same kind of thing moved onto an
        // uncharted one. It is named here rather than defaulted by kind so the
        // judgement is visible per node and a third chest has to make it again.
        //
        // **Four more borrow it, and the stone chest is what settles them.**
        // The Thieving page's own table gives the rusty, tarnished, stone and
        // reinforced chests a restock of `0 seconds` - "the chest's loot
        // respawns instantly", as the stone chest's page puts it - so there is
        // no wait to walk off and the attempt is the whole cost. All four also
        // carry a `Teleport chance upon failure` chart, which is the Aldarin
        // mechanic stated outright.
        //
        // **The published figure decides between the two intervals rather than
        // fitting a third.** `Stone chest` says "players can expect to gain
        // over 85,000 experience per hour", and at 280 experience that is 304
        // opens an hour. At 15.5 ticks it would need a success chance of
        // 0.784, where its chart tops out at **0.605** at level 99 - so the
        // walk-between-three interval cannot produce the wiki's own number at
        // any level. At 6.8 it is reached at level 68, twelve above where the
        // chest opens, which is what a figure quoted without a level should
        // look like.
        p.fixed_interval = {
          {"chest (aldarin villas)", 6.8},
          {"chest (isle of souls dungeon)", 6.8},
          {"rusty chest", 6.8},
          {"tarnished chest", 6.8},
          {"stone chest", 6.8},
          {"reinforced chest", 6.8},
          // **And a coffin, which is the shape rather than the wording this
          // time.** An ogre coffin is picked where you stand until it opens
          // - its own page describes nothing but the lock - and at level 20
          // the toolless chart gives one attempt in ten, so what an hour of
          // it costs is attempts and not walking. The Rogues' Castle 15.5
          // measures a walk between three chests that never fail, which is
          // the wrong half of the pair.
          {"ogre coffin", 6.8},
        };
        // **There is no restock to wait for and the page says why**: the
        // coffins sit together, and "they can be safespotted by standing
        // between the northern coffin and the centre coffin allowing you to
        // continuously pick the coffins". One opens and you turn to the next.
        //
        // Stated as nought here rather than left missing because the Thieving
        // page's `Respawn Time` table carries every other chest and not these -
        // they are quest scenery rather than a thieving loop - and a guard that
        // exists to catch an untabulated *stall* should not refuse a node whose
        // own page describes the loop. See `stated_respawns`.
        //
        // **Not modelled, and named so it is not mistaken for an oversight**:
        // every failure drains 1-4 Thieving levels and the drain stacks, so a
        // long session runs below the level this prices it at. Nothing states
        // how fast it is restored in practice, and the rate is 2,816/hr at the
        // bottom of the climb either way.
        p.stated_respawns = {
          {"ogre coffin", 0.0},
          // **Stated outright, which is rare**: "there is no respawn time to
          // continue to steal from it". Carried even though `Pickpocket` is
          // not a `restock_kinds` member, so the fact is on the record next
          // to the loop it explains.
          {"candles", 0.0},
        };
        // **The three pages in the whole corpus that state one**, and the two
        // doors are here for completeness rather than for effect: both are
        // chartless, so they never fail and the figure is never spent. See
        // `fail_experience`.
        p.fail_experience = {
          {"ogre coffin", 0.5},
          {"door (h.a.m. hideout jail)", 0.5},
          {"door (port sarim jail)", 0.5},
        };
        p.fail_seconds = 3.6;
        // **A door that does not open costs another attempt and nothing
        // else** - there is no stun and no teleport, you simply try again, and
        // `roll_seconds / chance` is already that.
        p.fail_seconds_by_kind = {
          {"Stalls", 0.0},
          {"Chests", 0.0},
          {"Door", 0.0},
          {"Trapdoor", 0.0},
        };
        // **A door with no chart cannot fail**, which is the wiki's own
        // convention and which its own prose confirms for the one door that
        // says anything: `Gate (Underground Pass Shortcut)` is "100%
        // successful below the required level". `certain_kinds` is checked
        // *after* a chart, so the seven doors carrying one still use it.
        p.certain_kinds = {"Stalls", "Chests", "Door", "Trapdoor"};
        // A door has nothing to restock: it is a lock, not a container.
        p.restock_kinds = {"Stalls", "Chests"};
        p.inferred_loops = {"Door", "Trapdoor"};
        // **A door whose own `type` is blank.** `Door (H.A.M. Hideout Jail)`
        // states its level and its 4 experience and leaves the field empty
        // where every sibling fills it, so the kind comes from here - which is
        // what `loop_at` is for.
        p.loop_at = {
          {"door (h.a.m. hideout jail)", "Door"},
          // **A candle stand that behaves like an NPC, and its own page says
          // so.** `{{Thieving info}}` gives it a level and 20 experience and
          // leaves `type` blank, and the prose explains why the obvious
          // answer is wrong: "this stand is unique compared to **stalls**
          // where there is no respawn time to continue to steal from it, and
          // **it can be failed**". A stall is certain and restock-bound and
          // this is neither - it fails, and "upon failing to steal the
          // candle, the player is moved 1 space south-west, **stunned for a
          // few seconds**, dealt 1 damage". A roll, a stun and nothing to
          // wait for is a pickpocket's loop wearing an object's name.
          {"candles", "Pickpocket"},
        };
        // **Its chance is borrowed and nothing charts it**, which is what makes
        // this one a `GUESS`-grade reading however exactly the rest is stated.
        // The warrior is the nearest thing the wiki does chart: a fallible
        // steal that stuns, opening five levels above the candles at 25 against
        // 20 and paying 26 against 20. `assumed_curves` keeps the slope and
        // moves the line, so the candles reach the warrior's opening chance
        // where *they* open - 52.7% at level 20 - and it is reported
        // `inferred` and labelled `assumed as Candles` in the rate itself.
        //
        // **It cannot decide a climb and that is why a borrow is tolerable
        // here.** 13,000/hr at its own level is a tenth of what the same map's
        // blackjacking pays and a fortieth of the Rogues' Castle chest; the
        // alternative was the last `unpriced` row in the skill, which says
        // "nothing reached this" where the truth is "everything but one
        // number".
        p.assumed_curves = {{"candles", "Warrior (Thieving)"}};
        // **The same NPC with a different loot table.** `Guard (H.A.M.
        // Storerooms)` has no success chart anywhere, which is why it was
        // refused with the other six uncharted pickpockets - and it is not
        // like them: the H.A.M. Member's chart is *its* chart. Both are H.A.M.
        // members, both pay **22.2** experience, and the guard's own infobox
        // differs only in stating level 20 where the member's says 15.
        //
        // **`shared_curves` rather than `assumed_curves`**, so the line is
        // taken where it is drawn rather than re-anchored to open at 20: the
        // claim is that the chance is the same function of level, not that the
        // two creatures are equally hard at their own opening levels. It reads
        // 61.3% at 20 against the member's 59.0% at 15.
        //
        // It is `INFERRED`, which is right: nobody has charted this NPC, and
        // what makes it defensible where a median over the eighteen is not is
        // that this names one donor for one borrower and says why.
        p.shared_curves = {{"guard (h.a.m. storerooms)", "H.A.M. Member"}};
        // **A trap is the one kind here that pays nothing.** Six of the seven
        // `{{Thieving info}}` pages typed `Trap` state `xp = 0` and the
        // seventh is a speartrap the export carries no challenge for - a trap
        // is a hazard to avoid rather than an action that pays, so there is no
        // numerator and none is coming.
        //
        // **Doors were refused beside it and are not any more.** The argument
        // was that "you unlock a door once and it stays unlocked", which is
        // not what disqualifies a method: `costing/shortcuts.py` prices an
        // Agility shortcut, the same shape, at a stated eight ticks and
        // reports the honest low numbers. See `roll_ticks_by_kind`.
        p.refused_kinds = {{"Trap", "a hazard to avoid rather than an action that pays"}};
        p.refuses = {
          // **Legitimately worth nothing**, the same shape as Mining's lunar
          // ore: `{{Thieving info}}` on `Movario` states `xp = 0`. He is
          // pickpocketed for a quest item, and the zero is the answer rather
          // than a figure nobody has scraped.
          {"movario", "its own infobox states xp = 0, and the zero is the answer"},
          // **The only chart on their page is a knock-out chance, and the
          // node walk read it as a pickpocket one.** Both Pollnivneach
          // bandits are blackjacked - see `costing/blackjack.py`, which
          // prices the method they are actually used for - and their *awake*
          // chance is one of the seven nothing charts. Left to this model
          // they came out at 202,488/hr apiece, three errors compounding:
          // the knockout curve read as a steal, the two-tick awake cadence
          // with no stun, and the bearded bandit taking the no-beard one's
          // 84.3 experience because `#Bearded` is stripped before the join.
          //
          // One key catches both, which is the point: `_names` drops the
          // anchor, so `bandit (pollnivneach)` is what each of them offers.
          {"bandit (pollnivneach)", (
              "only a knock-out chart, and blackjacking is what it is for"
          )},
          // **The one door with no data at all.** `Grubby Door` has no
          // `{{Thieving info}}`, so nothing states its experience and the
          // eight-tick interval has no numerator to spend. Named here rather
          // than left blank for Woodcutting's swaying-tree reason.
          {"grubby door", "no infobox anywhere states its experience"},
          // **0.2 experience and a long animation.** The Grim Tales
          // obstacle's `{{Skill info}}` states `skill1exp = 0.2` - a fifth
          // of a point for climbing over a wall once during a quest. Named
          // here rather than left blank for Woodcutting's swaying-tree
          // reason: an absent rate reads as a gap, and this is the answer.
          {"crumbling wall (grim tales)", (
              "0.2 experience for a long climb, and it is a quest obstacle"
          )},
        };
        // **Three chests sit together at the Rogues' Castle**, which its own
        // `{{Map}}` pins show and which is why the guide's rate beats anything
        // one chest could give: 20.4 seconds of restock shared three ways is
        // 6.8, shorter than the cycle, so the wait stops mattering at all.
        // Every other chest and stall the wiki tabulates is worked one at a
        // time, which is what the published figures for them describe.
        p.worked_at = {{"chest (rogues' castle)", 3.0}};
        return p;
      }()},
  };
  return found;
}

}  // namespace chunksim::costing::gathering
