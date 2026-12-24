# store/

Everything that touches the disk.

`cache` owns `cache/` - the purpose-sorted layout, the provenance envelope,
the atomic writes and the cross-kind name claim. `build_info` reads this
installation's own metadata, which is disk of a different kind and the same
exception `gui/server` makes for its packaged resources.

**The mirror of `remote/`**: "only `cache` touches disk" becomes "only
`store/` touches disk", one directory to audit rather than a rule to remember.

**Nothing computed is stored here but a run's own hours.** Deriving a map again
takes about as long as reading the answer back did, so there is no cache of
derivations to key, prune or distrust.

The modules, and what each owns:

- `cache` - the disk. **`overrides_path` is where a correction is *written*
  and `overrides_source` is the file actually *read***; they differ on an
  installed build that has never had a knob edited, and anything dating an
  answer by "which corrections were these" wants the second. Both resolve the same way
  however `root` arrived, or the two apps price one map two ways. Also
  **`data_root`**, where everything hangs off - `CHUNKSIM_CACHE`, else the
  checkout, else the user's own data directory - and the envelope, the
  `--chunkinfo`/`CHUNKSIM_CHUNKINFO` override, `--map` resolution across kinds,
  the atomic writes, the cross-kind name claim, `migrate_layout`, and both
  override files. **The two sidecars keyed by map id rather than stored beside
  the map** - `cache/overrides/` and `cache/players/` - travel with it:
  `copy_player` gives a map made from another one its account, `player_source`
  is the single place a run's read falls back to its batch's file, and
  `_remove_sidecars` takes both away with the map, since a name is
  reclaimable.
- `build_info` - which install is running and when it was made. Never raises
  and never guesses a date. Also `parse_version`/`is_newer`, a **strict**
  reading of `X.Y.Z` that returns `None` rather than guess, since there is no
  PEP 440 parser in the stdlib and no dependency to add one.
