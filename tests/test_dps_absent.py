"""`costing/dps_bridge.cpp` built without the combat calculator.

`osrs-dps` is linked where CMake finds it and left out where it does not, and a build
of either kind must work: the estimator prices fights from the scrape instead. These
run only in the build without it - `cmake -DCHUNKSIM_WITH_DPS=OFF` - and
`tests/test_dps_bridge.py` only in the other.
"""

from __future__ import annotations

import pytest

from engine.costing import dps_bridge

pytestmark = pytest.mark.skipif(dps_bridge.AVAILABLE, reason="this build has the calculator in it")


def test_there_is_nothing_to_load() -> None:
    """**The one promise this makes**: asking is safe. `Reference` asks on every
    load, and reads `None` as "price combat from the scrape alone"."""
    assert dps_bridge.load_index() is None
    assert dps_bridge.library_version() == ""


def test_pricing_a_fight_refuses() -> None:
    """Loading being safe must not make *using* it quietly answer nothing.

    A fight cannot be asked for at all, since a `Session` wants the `Index` there is
    none of; what stands behind every one of its methods here is this."""
    with pytest.raises(dps_bridge.DpsUnavailableError):
        dps_bridge.refuse()
