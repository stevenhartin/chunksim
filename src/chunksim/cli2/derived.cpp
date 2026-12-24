#include <cmath>

#include "cli2/families.hpp"
#include "cli2/render.hpp"
#include "model/summary.hpp"

// `chunksim derived`: what the derivation cache holds, and dropping what is not read.
//
// **Fourteen days unread is the default**, by when an entry was last *read*: a
// derivation still in use is worth keeping however old it is.
namespace chunksim::cli {
namespace {

constexpr std::int64_t kMaxAgeDays = 14;

std::string age_of(double seconds) { return format_age(stamp_of(std::llround(seconds * 1e6))); }

int list(Namespace& args) {
  const auto entries = cache::list_derived();
  if (entries.empty()) return say("no cached derivations"), 0;
  std::uintmax_t total = 0;
  for (const auto& entry : entries) total += entry.size;
  say("entries      " + std::to_string(entries.size()));
  say("size         " + py::fixed(static_cast<double>(total) / 1048576, 1) + " MiB");
  say("oldest read  " + age_of(entries.front().accessed_at));
  say("newest read  " + age_of(entries.back().accessed_at));
  if (args.flag("verbose"))
    for (const auto& entry : entries)
      say("  " + entry.key + "  " + py::rjust(py::fixed(static_cast<double>(entry.size) / 1024, 0), 8) + " KiB  read " +
          age_of(entry.accessed_at));
  return 0;
}

int clean(Namespace& args) {
  const bool all = args.flag("all");
  const double older_than = args.number("older_than");
  const auto removed = cache::prune_derived({}, all ? std::nullopt : std::optional(older_than));
  if (removed.empty()) return say("nothing to clean"), 0;
  std::uintmax_t freed = 0;
  for (const auto& entry : removed) freed += entry.size;
  say("removed " + std::to_string(removed.size()) + " cached derivations (" +
      (all ? "all" : "unread for " + py::general(older_than) + " days") + "), freeing " +
      py::fixed(static_cast<double>(freed) / 1048576, 1) + " MiB");
  return 0;
}

}  // namespace

void add_derived(Parser& root) {
  Parser& derived = root.command("derived", "inspect or clean the cached derivations");
  derived.func = list;
  derived.defaults["verbose"] = false;
  derived.subcommands("derived_command", false);
  Parser& listed = derived.command("list", "summarise the cache (the default)");
  listed.option("--verbose", "list every entry, not just the totals", argparse::Kind::StoreTrue);
  listed.func = list;
  Parser& cleaned = derived.command("clean", "drop entries that haven't been read");
  cleaned.option("--older-than", "drop entries not read for this many days (default: %(default)s)")
      .of(argparse::Type::Float).or_else(kMaxAgeDays).shown("DAYS");
  cleaned.option("--all", "drop every entry, whenever it was last read", argparse::Kind::StoreTrue);
  cleaned.func = clean;
}

}  // namespace chunksim::cli
