# Recorded answers

What the Python implementation this engine was ported from answered, for the tests that used to ask it
live. It is gone, so **these cannot be regenerated**: a deliberate change of behaviour edits the case that
moved, by hand, and says why in the commit.

One JSON array per file and one line per case, so a diff names the case. `test_engine_*.py` reads them
through `recorded.read`, which turns the tagged objects back: `!record` a dataclass's fields, `!set`,
`!tuple`, and `!dict` for one with keys that are not text.
