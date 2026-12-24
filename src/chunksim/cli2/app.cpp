#include <cstdio>
#include <cstring>

#include "cli2/families.hpp"
#include "derive/pipeline.hpp"
#include "derive/sources.hpp"
#include "store/build_info.hpp"

#ifdef __GLIBC__
#include <malloc.h>
#endif
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
// After it, and named: WIN32_LEAN_AND_MEAN leaves out `CommandLineToArgvW`.
#include <shellapi.h>
#endif

// `chunksim`: the parser and nothing else.
//
// Exit codes are part of the interface: 0 for an answer, 1 for a request that
// could not be met, 2 for one that made no sense. Everything a user has to read
// goes to stderr when it is not the answer, so `--export-json -` stays JSON.
namespace chunksim::cli {
namespace {

int run(const std::vector<std::string>& given) {
  Parser root("chunksim", "Offline tooling for source-chunk map state.");
  root.subcommands("command", true);
  add_fetch(root);
  add_show(root);
  add_reference(root);
  add_estimate(root);
  add_training(root);
  add_listing(root);
  add_unlock(root);
  add_diff(root);
  add_neighbours(root);
  add_simulate(root);
  add_maps(root);
  add_search(root);

  Namespace args = root.parse(given);
  build_info::print_watermark("chunksim");
  try {
    if (args.infer_map && args.has("map_id") && !args.text("map_id")) args.values["map_id"] = resolve_map();
    return args.func(args);
  } catch (const std::exception& failed) {
    return error(failed.what());
  }
}

}  // namespace
}  // namespace chunksim::cli

int main(int count, char** given) {
#ifdef __GLIBC__
  // A roll frees tens of megabytes and the next one wants them back, so memory
  // is kept rather than handed to the kernel in between: 5% of a batch.
  mallopt(M_TRIM_THRESHOLD, 512 << 20);
  mallopt(M_MMAP_THRESHOLD, 32 << 20);
  mallopt(M_TOP_PAD, 16 << 20);
#endif
  std::vector<std::string> args(given + 1, given + count);
#ifdef _WIN32
  // UTF-8 in and out, whatever the console's code page, and no `\r` in JSON read by another program.
  SetConsoleOutputCP(CP_UTF8);
  int wide_count = 0;
  if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &wide_count)) {
    args.clear();
    for (int i = 1; i < wide_count; ++i) {
      const std::u8string text = std::filesystem::path(wide[i]).u8string();
      args.emplace_back(text.begin(), text.end());
    }
    LocalFree(wide);
  }
#endif
  int code = 1;
  try {
    code = chunksim::cli::run(args);
  } catch (const chunksim::cli::argparse::Exit& done) {
    code = done.code;
  }
  if (std::fflush(stdout) != 0 && code == 0) code = 1;
  // Nothing here owns anything the system does not take back faster.
  std::_Exit(code);
}
