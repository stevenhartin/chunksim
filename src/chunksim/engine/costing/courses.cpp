// Agility courses, derived from a lap and a lap time.
//
// **Two published numbers a course, and their product is the guide's own
// figure.** `Rooftop Agility Courses` tabulates all nine rooftop courses with
// their obstacle count, experience per lap and lap time in ticks; the four
// non-rooftop courses modelled here state the same two things in prose on their
// own pages. Multiplied out, every one lands on the rate `wiki:courses`
// publishes - within 5.2% on all thirteen and within 1% on eight:
//
//     course          xp/lap   lap s   derived  published  ratio
//     Draynor            120    43.2    10,000     10,000  1.000
//     Al Kharid          216    64.2    12,112     12,000  1.009
//     Varrock            270    66.0    14,727     14,000  1.052
//     Canifis            240    43.8    19,726     19,700  1.001
//     Falador            586    58.2    36,247     35,000  1.036
//     Seers' Village     570    43.8    46,849     46,800  1.001
//     Pollnivneach       890    60.6    52,871     52,300  1.011
//     Rellekka           780    51.0    55,059     55,000  1.001
//     Ardougne           889    45.6    70,184     70,000  1.003
//     Barbarian Outpost  153.3  32.0    17,246     18,200  0.948
//     Gnome Stronghold   110.5  34.0    11,700     10,000  1.170
//     Shayzien Basic     153.5  51.0    10,835     10,000  1.084
//     Shayzien Advanced  507.5  46.2    39,545     30,000  1.318
//     Colossal Wyrm Bas  633    71.4    31,916     44,000  0.725
//     Colossal Wyrm Adv  1053.6 86.4    43,900     44,000  0.998
//     Wilderness         571.4  45.0    64,112     66,600  0.963
//     Werewolf           730    38.0    69,158     69,500  0.995
//     Dorgesh-Kaan     2,750   156.0    63,462     63,000  1.007
//
// **That the numbers barely move is the point.** The Agility scrape was checked
// before any of this was written and found accurate, so what a model buys here
// is not a better answer but a *followable* one: a rate that is two facts about
// the game multiplied can be carried through a game update, where somebody's
// estimate has to be waited on.
//
// ### The base rate is priced, not the diary rate
//
// Three of the rooftop courses pay more once a hard Achievement Diary is done -
// Seers' by way of a teleport that shortens the lap, Pollnivneach and Rellekka
// by paying more experience for the same lap - and `wiki:courses` quotes the
// *diary* figure for all three. This prices the base, which is the conservative
// reading and the likelier one on a chunk-restricted map: a hard diary wants
// tasks all over its region, which is exactly what such a map does not have.
// `diary_experience_per_lap` and `diary_lap_seconds` carry the other half so the
// difference is visible rather than lost - it is 46,849 against 58,000 on Seers',
// and 55,059 against 65,000 on Rellekka.
//
// ### The three rows that do not reproduce the guide, and why that is fine
//
// Gnome Stronghold and both Shayzien courses state a **minimum** lap rather than
// an average, and this prices the minimum. The pages themselves show the two
// figures are the same lap rather than two measurements - Gnome Stronghold's
// reads "a lap will take a minimum of 34 seconds to complete. Therefore the
// average experience per hour will be around 10,000, depending on the player's
// concentration", which is its own 34 seconds run less carefully. Agility is
// about the easiest skill in the game to run tick-perfect, and this project
// prices a method done properly everywhere else - `wintertodt` world-hopped,
// `tempoross` not cooking, `sepulchre` not looting.
//
// **The Shayzien advanced course is the interesting one**, because its gap is
// not concentration and the page says what it is: "players can expect to stop
// failing the obstacles that make up the advanced course at around level 64
// Agility". So its 30,000 is an average over a stretch where you fail and its
// 39,545 is what the lap gives once you stop, and pricing either alone would be
// wrong at one end. It is the one course here carried as **two bands** - the
// stated average from 45, the lap-derived rate from 64 - which is what having
// both numbers is for.
//
// ### The Colossal Wyrm pair, and a guide that had gone stale
//
// These two were left to the guide for a while on what looked like an
// irreconcilable 1.7x disagreement, and the disagreement was real but the cause
// was not the model. **Both courses were rebalanced on 12 August 2026** - "the
// duration of the basic course has been increased by ~25%", "the advanced course
// by ~40%", and "increased experience ... on both courses" - and `wiki:courses`
// still carried the figure from before it.
//
// The page reconciles every number once the current ones are read. It gives 633
// experience for a basic lap and 1,053.6 for an advanced one, laps of 1:07.80 and
// 1:22.80, "3.6 seconds of downtime between laps", and its own rates of ~31,000
// and ~43,000. Those come out at 31,916 and 43,900. And the same page states the
// *pre-buff* laps, 54.0 and 58.8 seconds - at which the basic course paid
// 633 / 54.0s = 42,200 an hour, which is where the scraped 44,000 came from and
// why it was given to both courses.
//
// So the guide is not wrong about a course, it is right about a course that no
// longer exists. The correction is real: **the basic course was priced 1.38x
// too fast**, at the advanced course's old figure.
//
// ### `Canafis`
//
// The export spells it `Canafis Rooftop Course` and the wiki spells it
// `Canifis`. The task name is the key, so this file carries upstream's spelling;
// there is nothing to reconcile, only one place with two spellings of which one
// happens to be a lookup.
//
// Pure: nothing but the valid set comes in.
#include "costing/activities.hpp"

namespace chunksim::costing::courses {
namespace {

struct Course {
  const char* task = "";
  int level = 1;
  double experience_per_lap = 0, lap_seconds = 0, bonus_per_hour = 0;
  std::optional<double> diary_experience_per_lap{}, diary_lap_seconds{}, failing_rate{};
  std::optional<int> no_fail_level{};
  std::vector<const char*> also{}, redeems{};
  std::optional<std::pair<const char*, double>> ancillary{};
  double downtime_seconds = 0;
};

constexpr const char* kSkill = "Agility";
const std::vector<Course> kCourses = {
  // **The one lap time here that is a minimum rather than an average**, and
  // taken as one deliberately. The page says "a lap will take a minimum of
  // 34 seconds to complete. Therefore the average experience per hour will
  // be around 10,000, depending on the player's concentration" - so the
  // guide's 10,000 is the *unconcentrated* reading of the same 34 seconds,
  // not a different measurement. Seven simple obstacles and a completion
  // bonus is about the easiest course in the game to run tick-perfect, so
  // this prices the minimum and comes out at 11,700, which is 1.17x the
  // guide and the only row here that does not reproduce it. That is the
  // claim being made: not that the guide is wrong, but that its figure is
  // the same lap run less carefully.
  Course{"Access the ~|Gnome Stronghold Agility Course|~", 1, 110.5, 34.0},
  Course{"Access the ~|Draynor Village Rooftop Course|~", 1, 120.0, 43.2},
  // Both Shayzien courses state their own lap experience and a minimum lap
  // in one sentence: "yields 153.5 Agility experience for completion. The
  // basic course takes a minimum of 51.0 seconds to complete."
  Course{"Access the ~|Shayzien Basic Course|~", 1, 153.5, 51.0},
  Course{"Access the ~|Al Kharid Rooftop Course|~", 20, 216.0, 64.2},
  // 108-110 ticks; the slower end, which is the reading without the
  // diagonal-running trick the table's footnote describes.
  Course{"Access the ~|Varrock Rooftop Course|~", 30, 270.0, 66.0},
  [] {
    Course p;
    p.task = "Access the ~|Barbarian Outpost Agility Course|~";
    p.level = 35;
    p.experience_per_lap = 153.3;
    p.lap_seconds = 32.0;
    // **Upstream files the same task under Strength as well**, at
    // `Level: 1` with `Skills: {"Agility": 35}` beside it - so it states
    // the real gate as a *requirement* rather than as the band's level,
    // which is exactly right: Strength does not gate a lap.
    // See `Course.ancillary`.
    p.ancillary = {"Strength", 41.3};
    return p;
  }(),
  Course{"Access the ~|Canafis Rooftop Course|~", 40, 240.0, 43.8},
  // The advanced course adds the level its failures stop at, which is what
  // makes it two bands instead of one.
  [] {
    Course p;
    p.task = "Access the ~|Shayzien Advanced Course|~"; p.level = 45; p.experience_per_lap = 507.5; p.lap_seconds = 46.2;
    p.failing_rate = 30000.0; p.no_fail_level = 64;
    return p;
  }(),
  Course{"Access the ~|Falador Rooftop Course|~", 50, 586.0, 58.2},
  // **Both Colossal Wyrm courses were rebalanced on 12 August 2026** and the
  // guide had not caught up - see the top of this file. "Players never fail
  // obstacles on either course", so neither needs a failing band.
  [] {
    Course p;
    p.task = "Access the ~|Colossal Wyrm Basic Course|~"; p.level = 50; p.experience_per_lap = 633.0; p.lap_seconds = 67.8;
    p.downtime_seconds = 3.6;
    return p;
  }(),
  [] {
    Course p;
    p.task = "Access the ~|Wilderness Agility Course|~"; p.level = 52; p.experience_per_lap = 571.4; p.lap_seconds = 45.0; p.bonus_per_hour = 18400.0;
    p.also = {"Run the ~|Wilderness Agility Course|~ with the agility dispenser", };
    p.redeems = {"Trade in a ~|wilderness agility ticket|~ for xp", };
    return p;
  }(),
  [] {
    Course p;
    p.task = "Access the ~|Seers' Village Rooftop Course|~"; p.level = 60; p.experience_per_lap = 570.0; p.lap_seconds = 43.8;
    p.diary_experience_per_lap = 570.0; p.diary_lap_seconds = 36.0;
    return p;
  }(),
  Course{"Access the ~|Werewolf Agility Course|~", 60, 730.0, 38.0},
  [] {
    Course p;
    p.task = "Access the ~|Colossal Wyrm Advanced Course|~"; p.level = 62; p.experience_per_lap = 1053.6; p.lap_seconds = 82.8;
    p.downtime_seconds = 3.6;
    return p;
  }(),
  Course{"Access the ~|Dorgesh-Kaan Agility Course|~", 70, 2750.0, 156.0},
  [] {
    Course p;
    p.task = "Access the ~|Pollnivneach Rooftop Course|~"; p.level = 70; p.experience_per_lap = 890.0; p.lap_seconds = 60.6;
    p.diary_experience_per_lap = 1016.0;
    return p;
  }(),
  [] {
    Course p;
    p.task = "Access the ~|Rellekka Rooftop Course|~"; p.level = 80; p.experience_per_lap = 780.0; p.lap_seconds = 51.0;
    p.diary_experience_per_lap = 920.0;
    return p;
  }(),
  Course{"Access the ~|Ardougne Rooftop Course|~", 90, 889.0, 45.6},
};
// Courses left to the guide, and why. **Empty, and worth keeping as a place to
// say so**: every one of the eighteen the export offers is derived from a lap
// and a lap time, and a course that stops being derivable should be named here
// with the reason rather than quietly falling back.
const Lut<const char*> kUnmodelled;

// Laps an hour, from the lap time and any stated downtime.
double laps_per_hour(const Course& course, bool diary = false) {
  return 3600.0 / ((diary ? course.diary_lap_seconds.value_or(course.lap_seconds) : course.lap_seconds) +
                   course.downtime_seconds);
}

// Agility experience an hour: the lapping, and any lap-counter bonus.
//
// No level in it. A course is a fixed lap for a fixed reward, and what a
// level buys is *a better course* - which is why each carries its own
// opening level instead.
double rate_at(const Course& course, bool diary = false) {
  const double paid =
      diary ? course.diary_experience_per_lap.value_or(course.experience_per_lap) : course.experience_per_lap;
  return paid * laps_per_hour(course, diary) + course.bonus_per_hour;
}

// `(level, experience an hour)` for a course, one point or two.
//
// Two where the page states both what the course pays while you are still
// failing it and the level that stops - see `Course.failing_rate`. One
// everywhere else, because a course is a fixed lap for a fixed reward.
Steps bands_for(const Course& course) {
  if (!course.failing_rate || !course.no_fail_level) return {{course.level, rate_at(course)}};
  return {{course.level, *course.failing_rate}, {*course.no_fail_level, rate_at(course)}};
}

}  // namespace

// `{skill: (...)}` for whichever courses a map can reach.
//
// Agility for every course, and **Strength for the one lap that pays it** -
// see `Course.ancillary`, which is a second rate under one challenge rather
// than `Course.also`'s one rate under two.
Methods methods(const Nested& valid) {
  Offers out;
  for (const Course& course : kCourses) {
    std::vector<const char*> tasks{course.task};
    tasks.insert(tasks.end(), course.also.begin(), course.also.end());
    for (const char* task : tasks)
      if (offered(valid, kSkill, task))
        for (const auto& [level, paid] : bands_for(course))
          out.add(kSkill, marked(course.task), paid, level, confirmed(), task);
  }
  for (const Course& course : kCourses)
    if (course.ancillary && offered(valid, course.ancillary->first, course.task))
      out.add(course.ancillary->first, marked(course.task), laps_per_hour(course) * course.ancillary->second, 1,
              confirmed(), course.task);
  return std::move(out.found);
}

// `{task: why}` for a challenge that spends what a lap already counted.
//
// **A decision reading as a gap, which is what `coverage.REFUSED` is for.**
// The Wilderness course's agility dispenser hands out one ticket a lap and
// those tickets *are* `bonus_per_hour`, so `Trade in a ~|wilderness agility
// ticket|~ for xp` has had no rate on purpose since `bonus_per_hour` existed
// - the reasoning was in `Course.also`'s docstring and nowhere a reader of
// the report could see it, so the row printed `unpriced`: the one word that
// means "somebody should go and close this".
//
// **Only where the lap it double-counts was actually priced.** A map that
// cannot reach the course has no bonus for the ticket to be inside, and
// there the ordinary `unpriced` is the honest answer - the same gate
// `foundry.refused` puts on the bronze preform.
OMap<Sym> refused(const Nested& valid) {
  OMap<Sym> out;
  for (const Course& course : kCourses)
    if (course.bonus_per_hour != 0 && offered(valid, kSkill, course.task))
      for (const char* task : course.redeems)
        if (offered(valid, kSkill, task))
          out[intern(task)] = intern("redeeming a ticket the " + marked(course.task) +
                                     " lap already counts in its completion bonus");
  return out;
}

}  // namespace chunksim::costing::courses
