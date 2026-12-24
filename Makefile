# The development loop: everything that runs anything builds the C++ engine first.
#
# **An extension behind its sources answers silently**, with the old code, so
# every target here depends on `engine` and `tests/conftest.py` refuses to
# collect at all while the built one is older than any source. That guard is what
# makes a bare `.venv/bin/pytest` on one file safe; do not remove it.
#
# mypy is the system's and pytest the venv's. These run from the repo root.

VENV := .venv/bin

.PHONY: all engine compile test oracles slow check clean help

## check: the commit gate - build, typecheck, run the suite
check: engine
	mypy
	$(VENV)/pytest

## engine: build the C++ - the `chunksim` program and the GUI's binding (incremental)
#   Needs CMake, Ninja, a C++23 compiler, zstd, libcurl, PCRE2 and the `dev`
#   extra's nanobind. Links the combat calculator where a checkout of `osrs-dps`
#   sits beside this one. The program is copied over the installed one, so the
#   `chunksim` in the venv is always the one just built.
#   Also builds `tests/engine/`'s extension, the engine's private names bound for
#   the tests: that one needs GCC 16 and takes minutes the first time.
#   The touch is not cosmetic: a source whose mtime moved without its bytes
#   changing may relink nothing, and the staleness guard would then refuse for
#   ever.
engine:
	@cmake -S . -B build/engine -G Ninja -DPython_EXECUTABLE=$(CURDIR)/$(VENV)/python > /dev/null
	cmake --build build/engine
	@touch src/chunksim/_engine*.so tests/engine/_reflected*.so
	@install -m 755 build/engine/chunksim $(VENV)/chunksim

compile: engine

## test: the ordinary suite
test: engine
	$(VENV)/pytest

## oracles: the opt-in correctness signal - needs a populated cache/
oracles: engine
	CHUNKSIM_CHUNKINFO=cache/reference/chunkinfo.json CHUNKSIM_MAP_CACHE=1 \
		$(VENV)/pytest

## slow: the oracles including the ones that take minutes
slow: engine
	CHUNKSIM_CHUNKINFO=cache/reference/chunkinfo.json CHUNKSIM_MAP_CACHE=1 \
		CHUNKSIM_SLOW_ORACLES=1 $(VENV)/pytest

## clean: remove everything built
clean:
	rm -f src/chunksim/_engine*.so tests/engine/_reflected*.so
	rm -rf build/

## help: list these targets
help:
	@grep -E '^## ' $(MAKEFILE_LIST) | sed 's/^## //'

all: check
