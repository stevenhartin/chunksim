# cli2/

The `chunksim` program: parsing and rendering, one file per subcommand family. The directory keeps the
number it was given while the Python `cli/` it replaced sat beside it.

**No logic lives here.** A handler loads a state, asks the engine, and prints. If something could be asked
by the GUI too, it belongs in `engine/`.

- `app` - the root parser and `run`, which turns an exception into a line on stderr and an exit code. If it
  is about one subcommand it does not belong there.
- `argparse` - the parts of Python's `argparse` the program's interface is defined by: help and its
  wrapping, abbreviated flags, and the wording and exit code of a mistake.
- `common` - what every family needs before it can answer: loading a map, deriving through the cache,
  resolving which map was meant, and writing JSON.
- `render` - shared terminal formatting: how a group of names is capped, indented and counted. *What* to
  show is the family's. `strip_task_markup` is not here, because a task's raw `~|...|~` form is the key
  everywhere and stripping it is a decision about challenges.
- `families.hpp` - each family's `add_arguments`, which sits beside its own handlers. **A flag several
  families carry is declared in each**, so changing one edits one file, and `tests/test_cli_<family>.py` is
  what checks it.

## Conventions that span the families

- **`--export-json PATH`** writes the full result, or prints it when `PATH` is `-`, in which case it
  *replaces* the summary so that piping stays clean. The nine derivation subcommands carry it, and
  `maps list`, whose output is a reduction over the cache and the index a batch analysis walks. The I/O ones
  do not.
- **`--limit`** defaults to everything, so piping to `grep` needs no flag, except for `search`, where it is
  10: the tail of a fuzzy ranking is noise.

## The families

- `fetch` - `fetch`, `chunkinfo`, `heuristics`, `recipes`, `gather-tables`: each a thin shell over
  `engine/remote/`. **`gather-tables` writes into the source tree** and no user runs it; a success curve does
  not move more than once a game update, so making every install read six hundred wiki pages would buy
  nothing. `recipes` takes `--chunkinfo` because it asks the wiki which of upstream's names it has renamed.
- `show` - what `fetch` wrote, and whether the combat calculator is linked, since an estimate with it is a
  materially different number.
- `listing` - `sections`, `sources`, `tasks`. A category of `tasks` renders one of four ways: grouped with
  descriptions for `Diary`/`Quest`/`Other`, `[slot] Obtain ...` lines for `BiS`, active then completed then
  obsolete for a skill, and a flat list for anything else. **Everything sorts on the stripped name**, or every
  marked-up one would file under `~`.
- `search` - the whole export rather than what the map reaches, since the question is usually "where would I
  have to go for this". Markup is stripped per hit type, so a shop with a real tilde in its name survives.
- `unlock` - what one candidate chunk adds. Additions only; `engine/derive/unlock` owns the attribution.
- `diff` - two maps, **both directions**, which `unlock` deliberately does not report: adding a chunk is
  nearly monotone and two arbitrary maps are not.
- `neighbours` - what can be unlocked next, numbered as source-chunk's canvas numbers it, because that is
  what somebody is reading off the screen.
- `estimate` - hours, **and the caveats that have to travel with them**: with no scrape the total is
  thousands of hours light, and with the calculator it is a different number again.
- `pricing` - the assembly `estimate` and `training` share.
- `training` - three questions, told apart by the arguments. **Without `--map` it is about the project**: what
  the export's methods are priced by, on a ceiling of every rollable chunk. That ceiling borrows a real
  map's rules, since a rule is a player's choice and the defaults refuse most gates (4,932 valid challenges
  against 10,111). **It does not borrow the map's closures**: a section one player sealed by hand once read as
  29 methods nobody could ever do.
- `simulate` - rolls. **`--jobs` defaults to every core** and must never change a result; `--runs` without
  `--cache-map` is an error, since there would be nowhere to put the others.
- `maps` - what is cached, and removing it. Nested because two of its three verbs destroy something. A run
  somebody stopped says so here and is an ordinary map in every other respect.
- `derived` - what cached derivations cost. An entry is never *wrong*, only unreachable once its inputs
  move, so `clean` is about disk.
