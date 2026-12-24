#include "costing/fightscripts.hpp"

namespace chunksim::costing::fightscripts {

const OMap<FightScript>& scripts() {
  static const OMap<FightScript> held = [] {
    OMap<FightScript> found;
    const auto add = [&](FightScript script) { found[intern(script.name)] = std::move(script); };
    for (FightScript (*script)() :
         {doom_of_mokhaiotl::script, duke_sucellus::script, grotesque_guardians::script, hueycoatl::script,
          hydra::script, kalphite_queen::script, nex::script, nightmare::script, phantom_muspah::script, sire::script,
          vorkath::script, yama::script, zulrah::script})
      add(script());
    for (std::vector<FightScript> (*several)() : {moons::scripts, royal_titans::scripts, vetion::scripts})
      for (FightScript& script : several()) add(std::move(script));
    return found;
  }();
  return held;
}

}  // namespace chunksim::costing::fightscripts
