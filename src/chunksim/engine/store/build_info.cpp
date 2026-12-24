#include "store/build_info.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

#include "model/pycompat.hpp"
#include "model/summary.hpp"
#include "store/cache.hpp"

namespace chunksim::build_info {
namespace {

namespace fs = std::filesystem;

// The directories a Python installation holding this binary keeps packages in.
std::vector<fs::path> package_homes() {
  std::vector<fs::path> out;
  std::error_code failed;
  const fs::path bin = cache::executable().parent_path(), prefix = bin.parent_path();
  for (const fs::path& lib : {prefix / "lib", prefix / "lib64"})
    for (const auto& entry : fs::directory_iterator(lib, failed))
      if (entry.path().filename().string().starts_with("python")) out.push_back(entry.path() / "site-packages");
  for (const fs::path& flat : {prefix / "Lib" / "site-packages", bin / "Lib" / "site-packages", bin / "app", bin})
    if (fs::is_directory(flat, failed)) out.push_back(flat);
  return out;
}

fs::path dist_info_in(const fs::path& home) {
  std::error_code failed;
  for (const auto& entry : fs::directory_iterator(home, failed)) {
    const std::string name = entry.path().filename().string();
    if (name.starts_with("chunksim-") && name.ends_with(".dist-info")) return entry.path();
  }
  return {};
}

std::string version_in(const fs::path& metadata) {
  std::ifstream file(metadata);
  for (std::string line; std::getline(file, line) && !line.empty();)
    if (line.starts_with("Version:")) return std::string(py::strip(std::string_view(line).substr(8)));
  return "unknown";
}

std::string installed_at(const fs::path& dist_info) {
  std::error_code failed;
  if (!fs::is_regular_file(dist_info / "METADATA", failed)) return {};
  const auto written = fs::last_write_time(dist_info, failed);
  if (failed) return {};
  const auto when = std::chrono::clock_cast<std::chrono::system_clock>(written);
  return stamp_of(std::chrono::floor<std::chrono::microseconds>(when.time_since_epoch()).count());
}

// `direct_url.json` is PEP 610's record of where an install came from, and pip
// sets `dir_info.editable` for `-e`. Absent for a wheel from an index.
bool is_editable(const fs::path& dist_info, fs::path* checkout) {
  try {
    const cache::Document record = cache::read_json_object(dist_info / "direct_url.json");
    const Value* flag = get(mapping(*record, "dir_info"), "editable");
    if (flag == nullptr || !flag->truthy()) return false;
    const Value* url = get(*record, "url");
    constexpr std::string_view kScheme = "file://";
    if (checkout != nullptr && url != nullptr && url->is_str() && std::string_view(str(url->s)).starts_with(kScheme))
      *checkout = std::string(str(url->s)).substr(kScheme.size());
    return true;
  } catch (const cache::Miss&) {
    return false;
  }
}

}  // namespace

Build describe(const fs::path& dist_info, const fs::path& package) {
  return {version_in(dist_info / "METADATA"), installed_at(dist_info), is_editable(dist_info, nullptr) ? "editable" : "wheel", package};
}

Build read_build() {
  std::error_code failed;
  for (const fs::path& home : package_homes()) {
    const fs::path dist_info = dist_info_in(home);
    if (dist_info.empty()) continue;
    fs::path checkout;
    is_editable(dist_info, &checkout);
    return describe(dist_info, checkout.empty() ? home / "chunksim" : checkout / "src" / "chunksim");
  }
  // Nothing installed it: a build tree. The version is genuinely unknown, and
  // inventing one would be worse than saying so.
  return {"unknown", {}, "source", fs::weakly_canonical(fs::path(CHUNKSIM_PACKAGE_DIR), failed)};
}

std::string watermark(const std::string& app, const Build& build) {
  if (build.kind == "editable") return app + " " + build.version + " · editable install, linked " + format_age(build.installed_at);
  if (build.kind == "source") return app + " " + build.version + " · uninstalled source at " + cache::text_of(build.package);
  return app + " " + build.version + " · installed " + format_age(build.installed_at);
}

void print_watermark(const std::string& app) {
  const char* quiet = std::getenv(kNoWatermarkEnv);
  if (quiet != nullptr && *quiet != '\0') return;
  std::fprintf(stderr, "%s\n", watermark(app, read_build()).c_str());
}

}  // namespace chunksim::build_info
