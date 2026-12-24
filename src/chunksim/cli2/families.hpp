#pragma once
#include "cli2/common.hpp"

// One line per subcommand family. Each adds its own parsers and handlers, so a
// flag change edits one file.
namespace chunksim::cli {

void add_fetch(Parser& root);
void add_show(Parser& root);
void add_reference(Parser& root);     // chunkinfo, heuristics, recipes, gather-tables
void add_estimate(Parser& root);
void add_training(Parser& root);
void add_listing(Parser& root);       // sections, sources, tasks
void add_unlock(Parser& root);
void add_diff(Parser& root);
void add_neighbours(Parser& root);
void add_simulate(Parser& root);
void add_maps(Parser& root);
void add_derived(Parser& root);
void add_search(Parser& root);

}  // namespace chunksim::cli
