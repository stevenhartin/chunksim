"""Per package, where a test's spelling and the engine's differ. Importing it registers all of it."""

from __future__ import annotations

from engine.adapt import activities, cli, costing, coverage, derive, fights, model, remote, runs, store

__all__ = ["activities", "cli", "costing", "coverage", "derive", "fights", "model", "remote", "runs", "store"]
