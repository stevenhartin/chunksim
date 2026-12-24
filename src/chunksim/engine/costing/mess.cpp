// The Hosidius Mess, which hands you the ingredients.
//
// **A Cooking minigame that charges nothing for what it cooks**, and that is
// both why it is worth modelling and why nothing else here could reach it. The
// page says it outright: "The Mess is notable for offering Cooking training
// without any requirements to gather materials, making it particularly useful
// for Ironman and Ultimate Ironman accounts." Flour, meat, potatoes, cheese,
// tomatoes, pineapples, bowls, dishes and knives all come out of cupboards
// inside the building.
//
// That is exactly the asymmetry `recipe_rates.apply` describes from the other
// side. A `{{Recipe}}` exists for each of the three foods and joins upstream's
// challenges perfectly well - and then loses its input, because `Servery
// uncooked pie` has no route anywhere in the export and never will: it is made
// in a kitchen a chunk map either holds or does not. Priced through the recipe
// layer the method is dropped; priced as an activity it is one of the best
// Cooking rates in the game, precisely because everything else is charged for
// its materials and this is not.
//
// ### Three foods, three levels, and every figure published
//
// `Mess` states the gate for each - "20 Cooking is required to cook servery meat
// pie, 25 for servery stew, and 65 for servery pineapple pizza" - which is
// upstream's own `Level` on all three, exactly. It then states each food's rate
// twice over, and the two agree:
//
//     food             lvl   per turn-in   per inventory   realistic    perfect
//     Servery meat pie  20        ~160       ~2,300 (14)   48,000-55,000  60,000+
//     Servery stew      25        ~168       ~2,400 (14)   60,000-69,000  72,000+
//     Pineapple pizza   65        ~369       ~5,000 (13)  165,000-180,000 200,000+
//
// **The two columns are a real check on each other.** 14 x 160 is 2,240 against
// a stated 2,300; 14 x 168 is 2,352 against 2,400; 13 x 369 is 4,797 against
// 5,000 - each 2.5% to 4% low, and in the same direction for the same reason.
// The turn-in is not the whole of what an inventory pays: cooking the servery
// raw meat and cooking the uncooked pie are Cooking actions too, and the
// per-inventory figure carries them where the turn-in figure does not.
//
// ### Which figure is spent, and what that costs
//
// **The low end of the realistic band**, which is `costing/pyramid.py`'s rule
// for a range the page itself hedges ("depending on Cooking level and
// concentration levels"). The stated ceilings are recorded and not spent, for
// `costing/sepulchre.py`'s reason: "with perfect clicks" is a claim about a
// human rather than a mechanic, and tick-perfect is not a rate.
//
// The cost is stated rather than hidden. The pizza reads **165,000/hr** where
// the page's perfect figure is above 200,000, and there is a further 94,000/hr
// stew variant on the page - dropping the meat and unfinished stews and picking
// them up one at a time - which is not carried either, being a strictly harder
// regime than the one its own band was observed under.
//
// **Nothing is banded within a food.** The page ties the level dependence to
// burning and states two of the three thresholds (58 for stews, 68 for plain
// pizzas) but bundles it with concentration in one range, so where inside the
// band a given level falls is not something the page says. Three foods opening
// at 20, 25 and 65 already give the activity a three-step curve, and
// `training_bands` takes the running maximum over them.
//
// ### No material cost, deliberately
//
// `Heuristics.material_seconds_per_xp` is filled from the recipe corpus, and
// these three fill nothing there because their inputs have no route - so a
// `ComputedMethod` here carries no material charge, which is the right answer
// rather than a lucky one. It is the same trap `costing/gotr.py` fell into from
// the other direction: an activity that gathers what it consumes must carry no
// material cost at all, and charging the essence twice cost Runecraft its whole
// climb.
//
// Pure: nothing but the valid set comes in.
#include "costing/activities.hpp"

namespace chunksim::costing::mess {
namespace {

struct Food {
  const char *task = "", *name = "";
  int level = 1;
  double turn_in = 0;
  int per_inventory = 0;
  double inventory_experience = 0;
  Ends realistic;
  double perfect = 0;
  std::optional<int> no_burn_level;

  // The low end of the realistic band: see the comment at the top.
  double xp_per_hour() const { return realistic.low; }
};

constexpr const char* kSkill = "Cooking";
// The three foods, in the order the page lists them.
const std::vector<Food> kFoods = {
  [] {
    Food p;
    p.task = "Make a ~|servery meat pie|~";
    p.name = "servery meat pie";
    p.level = 20;
    p.turn_in = 160.0;
    p.per_inventory = 14;
    p.inventory_experience = 2300.0;
    p.realistic = {48000.0, 55000.0};
    p.perfect = 60000.0;
    return p;
  }(),
  [] {
    Food p;
    p.task = "Make a ~|servery stew|~";
    p.name = "servery stew";
    p.level = 25;
    p.turn_in = 168.0;
    p.per_inventory = 14;
    p.inventory_experience = 2400.0;
    p.realistic = {60000.0, 69000.0};
    p.perfect = 72000.0;
    p.no_burn_level = 58;
    return p;
  }(),
  [] {
    Food p;
    p.task = "Make a ~|servery pineapple pizza|~";
    p.name = "servery pineapple pizza";
    p.level = 65;
    p.turn_in = 369.0;
    p.per_inventory = 13;
    p.inventory_experience = 5000.0;
    p.realistic = {165000.0, 180000.0};
    p.perfect = 200000.0;
    p.no_burn_level = 68;
    return p;
  }(),
};
// The stew variant the page describes and this does not carry: "It is
// possible to achieve around 94,000 experience per hour by dropping the meat
// and unfinished stews before cooking them, and picking them up one at a
// time to use on the range." A strictly harder regime than the one the band
// beside it was observed under, so it is recorded rather than spent.
constexpr double kStewDropTrickPerHour = 94000.0;



}  // namespace

// `{"Cooking": (...)}` for whichever foods a map can reach.
//
// One band a food rather than a curve within one - see the module docstring
// on why the page's own range cannot be located against level. The three
// opening levels give the activity its curve, and `training_bands` takes the
// running maximum over them.
Methods methods(const Nested& valid) {
  Offers out;
  for (const Food& food : kFoods)
    if (offered(valid, kSkill, food.task))
      out.add(kSkill, food.name, food.xp_per_hour(), food.level, confirmed(), food.task);
  return std::move(out.found);
}

}  // namespace chunksim::costing::mess
