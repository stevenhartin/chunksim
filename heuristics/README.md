# heuristics/

**The file this describes is `src/chunksim/heuristics/overrides.json`.** It moved into the
package so it ships with the code: an install that did not carry it would price every estimate
differently from the checkout the numbers were measured on, and say nothing about why.

Hand-written corrections to the numbers `chunksim estimate` spends. Checked in, so
they are diffable, survive a re-scrape, and travel with the repo — which
nothing under the gitignored `cache/` would.

## The layers

```
defaults (heuristics) < computed (recipes) < scraped (cache/wiki_rates.json)
                         < modelled (gathering) < overrides.json
```

**Two computed layers, on opposite sides of the scrape**, and the asymmetry is deliberate. A recipe
and a money-making guide measure different things — the guide assumes you bought the silver bar,
the recipe charges you for mining it — so the guide keeps the method and `recipe_rates` only fills
the 1,000/hr floor. A success curve and a training guide measure the *same* thing, and the curve is
evaluated at your level with your best reachable axe where the guide is somebody else's account, so
it wins. The comment `costing/gathering` opens with is the authority.

The deepest value wins, key by key, so pinning one quest's hours does not
erase the length recorded beside it. `chunksim heuristics` regenerates the middle
layer and reports any value here that now disagrees with it — the override
still wins, it just says so rather than winning silently.

## What is worth correcting

Run `chunksim estimate` and look at what it flags:

- **The fastest rate opening the *earliest* band.** A climb is priced method by
  method as each unlocks, so a wrong rate is charged for every level between
  where it opens and where something faster does. A bad number at level 36 can
  cost more than a bad number at 90, which is the opposite of the old advice
  ("the entries that move a total") and worth re-reading if you learned that
  one. `chunksim estimate skilling` prints the bands under each skill with the
  level range and the XP each covers; the band carrying the most XP is the one
  to check first.
- **A `contained` join.** 163 of the 237 scraped training rates are `contained`
  rather than `exact`, and most are fine - "Cleaning grimy torstol" really is
  the guide for cleaning torstol. The dangerous kind, where the guide is about a
  *better* item, is now refused automatically: a guide another method names
  exactly is that method's, so `Mix a ~|combat potion|~` can no longer inherit
  315,000 xp/hr from *Making **super** combat potions*. That rule removed 11
  joins, all wrong. What it cannot catch is a guide nobody names exactly that is
  still about the wrong thing, which is why every band prints its provenance.
  Six skills - Firemaking, Fletching, Hunter, Sailing, Smithing, Woodcutting -
  have **no** `exact` join at all, so their rates deserve more scepticism.
  `Chop a ~|bloodwood tree|~` is the worked example of the kind that survives:
  it reached 47,520 from *Money making guide/Chopping engorged bloodwood
  trees*, which is the right tree and the wrong question - a profit page, on
  the far side of the layering from a training figure. The tree's own page
  states 65,000-70,000, and the override takes the low end.
- **A method that really is worth the floor, written down as such.** The
  Rogues' Den minigame pays only by *draining* a stat and letting you regain
  it: 12 experience a point, a wall trap drains 1 Thieving and a contortion
  bar 5 Agility, and you can drain at most your own level before you have to
  go and restore it. So a full Agility drain is nineteen failures for 1,140
  experience and a full Thieving drain is ninety-nine for 1,188 - the same
  total, five times the clicking. Both entries are hand judgements about what
  the restoring costs, and Thieving's 1,000 is the default floor stated
  deliberately rather than left to fall there. **That distinction is the point
  of the entry**: a rate nobody has looked at reads the same as one somebody
  has, and only the file can tell them apart.
- **An `exact` join is not automatically the right one either.** The training
  guide has one arctic pine row and two tasks contain its name, so `Chop
  ~|arctic pine logs|~` and `Split ~|arctic pine logs|~` both read 19,000/hr -
  and splitting is a 3-tick action paying 5 experience, which is 10,000/hr and
  cannot be anything else. Chopping a log and cutting it in half are different
  actions on the same noun; nothing in the join can see that. The wiki's own
  `{{Recipe}}` states both halves and `cache/reference/wiki_recipes.json`
  already carries them - the recipe layer sits *below* the scrape by design,
  so it never got the chance.
- **Skills still using the default rate.** The money-making guides cover 237 of
  the export's 2,710 training methods, because most ways of training a skill do
  not make money and so have no guide. What is left sits at 1,000 xp/hr,
  deliberately low so it looks slow rather than free. Under the band walk that
  floor usually applies to the *bottom* of a climb rather than all of it, so
  look at `floor_xp` (how much XP is unpriced) rather than at the skill's
  total.
- **A low slayer coverage figure.** Below about 50%, the master's rate has
  been renormalised over so few reachable tasks that it flatters the map.
- **Anything in `unpriced`.** Those are tasks whose items have no route this
  project can price at all; a `monsters` or `slayer` entry may fix them.

`cache/wiki_rates.json` is the full generated config and lists *every* quest,
monster and training method in the export, defaulted where nothing was found.
Copy the entry you want to change out of it and into the matching section
here, then edit the value.

## Sections

| Section | Key | Shape |
|---|---|---|
| `levels` | skill | your current level, an integer |
| `quests` | quest name | `{"hours": 4.0}` |
| `monsters` | monster name | `{"value": 27.0}` — kills per hour |
| `training` | the full task name | `{"<skill>": {"value": 50000.0}}` — XP per hour |
| `materials` | the full task name | `{"experience": 23000, "items": {"Runite bar": 28}}` — what one action pays and consumes |
| `slayer` | **master**, then task | `{"mean_count": 165, "xp_per_kill": 106, "kills_per_hour": 340, "extended": false}` |
| `rarities` | a rate word | a probability, e.g. `{"varies": 0.02}` |
| `runs` | a raid or wave minigame | `{"Inferno": 3150}` — **seconds** for one completion |

**`runs` is the section most worth an opinion**, because it is the only one where nothing was
scraped. The wiki publishes no Inferno time and no Fight Caves time, so `costing/instanced`
spends a figure this project chose: 52.5 minutes for the Inferno, 37.5 for the caves, and each
raid's own money-making guide for the other three. Correct it and *everything* that spends a run
moves at once — the pet, the cape, the boss kill — because they all come through one function.

The keys are the places as `costing/instanced.RUN_ONLY_PLACES` spells them: `Inferno`,
`Fight Caves`, `Chambers of Xeric`, `Theatre of Blood`, `Tombs of Amascut`. Seconds, not minutes,
to match `actions`; a zero or a negative is ignored rather than believed, since a run taking no time
would divide a pet's expectation to nothing.

A `training` pin outranks the gathering model too — it is the top layer for every source.

**`gathering.json` beside this file is not a correction file and is not hand-edited.** It is the
scraped gathering tables, regenerated wholesale by `chunksim gather-tables` and committed with the
change that needed it. Correct a modelled rate here in `overrides.json`, exactly as you would a
scraped one.

`levels` has no scraped layer and exists only here. **The map records no
current skill levels** — `maxSkill` is a declared cap and `passiveSkill` is
what is reachable *without* a training method. The estimator infers a floor
from your *completed* challenges instead: a ticked `Buy the Defence cape`
proves 99 Defence. That covers 22 skills on a well-played map where
`passiveSkill` covers five.

It is still a floor — nothing you have ticked above 75 Attack reads as more
than 75 — so set the real numbers here where it matters. Every skill row
prints the level it assumed, and slayer masters use the same numbers to
decide what they will offer you.

Example:

```json
{
  "levels": {"Mining": 74, "Slayer": 62},
  "monsters": {"General Graardor": {"value": 30.0}},
  "training": {
    "Mine ~|sunstone rocks|~": {"Mining": {"value": 62000.0}}
  }
}
```

The task names in `training` are the export's own, markup included. Copy them
verbatim from `cache/wiki_rates.json` rather than retyping them.

## Materials a recipe cannot describe

A published rate is quoted with the materials to hand — "299,000 an hour at
anglerfish" describes the range, not the trip before it — so the estimator adds
the gathering before it ranks a method. It can only do that where a
`{{Recipe}}` says how much the action consumes and how much experience it pays,
because **the export states neither**: not one of its 2,710 primary challenges
carries a quantity anywhere in `Items`, and its only experience field is a
quest's one-off lump. A method with no recipe row is therefore ranked as though
its inputs were free.

`materials` is the hand-written half. An entry states the two missing numbers
for one task:

```json
{
  "materials": {
    "Forge a rune ~|preform|~ in the Giants' Foundry": {
      "experience": 23000,
      "items": {"Runite bar": 28},
      "source": "wiki:Giants' Foundry"
    }
  }
}
```

The seconds come from the same item walk a recipe's materials go through, so
the cost is this map's — a runite bar is 14s on one cached map and unreachable on a map
without a route to one. An item the walk cannot price at all leaves the method
**uncharged** rather than dropping it.

Worth adding where a method's rate is `exact` and its ingredients are obviously
expensive on a chunk map. The Giants' Foundry is the case it was written for:
its challenges declare family placeholders (`AdamantMats[+]*`) rather than
items, so nothing joined and 276,000 xp/hr was being spent with 28 rune bars
costing nothing.

## Slayer masters

`chunksim estimate skilling` prints every reachable master with a `pts/task`
column: points earned on the tasks you can do, less the 30 you pay cancelling
the ones the master offers but your chunks cannot reach. A **negative** figure
means training there bleeds points however good the XP looks.

Tasks the master will not offer at all — level-gated, quest-gated — cost
nothing and are not counted as skips. Only what you are handed and have to
throw away is.

Point values are the wiki's published figures, raised by the task-streak
milestones (5x every 10th task, 15x every 50th, 25x every 100th, 35x every
250th, 50x every 1,000th — only the highest applicable one is paid). Amortised
that is **1.775x**, so Krystilia's 25 a task is really 44.4 over a streak.
Override the base per master:

```json
{"masters": {"Vannaka": {"points": 8, "skip_cost": 30}}}
```

Worth doing if you have a diary that raises them (Konar 18 → 20 with Kourend
& Kebos elite, Nieve 12 → 15 with Western Provinces elite), which nothing
here detects.

## Extended slayer tasks

`slayer` is keyed by **master first**, because assignment sizes differ by
master — Duradel sends you for 165 abyssal demons, Krystilia for 100.

Each task carries both sizes: `mean_count` is the ordinary assignment and
`extended_count` the one with the *Extended* unlock bought from the slayer
rewards shop. **Extended is off by default**, because it is a paid unlock and
assuming it would silently lengthen every task for someone who has not bought
it. Turn it on per task:

```json
{
  "slayer": {
    "Krystilia": {
      "Abyssal demons": {"extended": true},
      "Ankous": {"extended": true}
    }
  }
}
```

Longer tasks are not automatically better: they shift the time-weighted
average towards whatever you are extending, so a slow task extended can lower
a master's overall XP rate. `chunksim estimate skilling` prints the rate, so
compare before and after.

`extended_count` is `0.0` for tasks that have no extended size, and the flag
is ignored there rather than inventing one.
