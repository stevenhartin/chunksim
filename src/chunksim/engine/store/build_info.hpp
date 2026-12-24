#pragma once
#include <filesystem>
#include <optional>
#include <string>

// When the code being run was installed, so a stale install is visible.
//
// **The failure this exists for.** `pipx install` on an already-installed package
// whose version has not moved is a silent no-op, so the `chunksim` on `PATH` can be
// last week's while the checkout is today's, and every manual check made against
// it is a check of the wrong code. Forgetting `--force` has no symptom, which is
// what makes a printed stamp worth its line.
//
// **The timestamp is the installer's own `*.dist-info` directory, not a build
// stamp**: pip writes that directory fresh, so its mtime answers "when did this
// code land here". Baking a stamp in would answer when the binary was built.
//
// **An editable install dates the `pip install -e`, not the code**, so the kind is
// reported beside the date everywhere the date is shown.
//
// The binary finds that metadata relative to itself (`bin/chunksim` beside
// `lib/python3.*/site-packages`, or a Windows payload's own layout). One run
// straight out of a build tree has none, and says where it is instead. Nothing
// here raises: a watermark that could kill `chunksim tasks` would be a bad trade
// for a line of provenance.
namespace chunksim::build_info {

struct Build {
  std::string version;
  std::string installed_at;  // ISO 8601, empty where nothing says
  std::string kind;          // `wheel`, `editable` or `source`
  std::filesystem::path package;  // the package directory this binary belongs to
};

// What an installation metadata directory says about itself. Apart from
// `read_build` so it can be tested against one made for the purpose.
Build describe(const std::filesystem::path& dist_info, const std::filesystem::path& package);

// This process's own. Never raises and never guesses a date.
Build read_build();

// Set it to anything to silence the line.
inline constexpr const char* kNoWatermarkEnv = "CHUNKSIM_NO_WATERMARK";

// **The wording changes with the kind, because the date means different things**:
// a wheel's is the age of the code, an editable install's the age of the link.
std::string watermark(const std::string& app, const Build& build);

// To stderr, and that is not a detail: nine subcommands can write their whole
// answer to stdout, and a line in front of it turns valid JSON into a parse error.
void print_watermark(const std::string& app);

}  // namespace chunksim::build_info
