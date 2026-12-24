#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// A command line read the way Python 3.14's `argparse` reads it.
//
// **The parser is part of the interface.** Scripts and muscle memory both lean on
// what `argparse` does without being asked: `--rec` for `--recompute`,
// `--limit=5`, an option before or after its positional, exit code 2, and a help
// page folded to the terminal and coloured only on one. So this is a port of the
// parts of it `chunksim` uses - the same matching over an `A`/`O` pattern string,
// the same usage folding, the same `textwrap` - rather than a parser that
// accepts roughly the same flags. Mutually exclusive groups, argument files,
// `REMAINDER` and custom actions are not here, because nothing asks for them.
//
// The one departure: an integer too large for 64 bits is refused as invalid,
// where Python would carry it.
namespace chunksim::cli::argparse {

struct Exit {  // `SystemExit`, with everything already printed
  int code;
};

using Value = std::variant<std::monostate, bool, std::int64_t, double, std::string, std::vector<std::string>>;

struct Namespace;
using Handler = int (*)(Namespace&);

struct Namespace {
  std::map<std::string, Value, std::less<>> values;
  Handler func = nullptr;
  bool infer_map = true;

  bool has(std::string_view name) const { return values.contains(name); }
  bool flag(std::string_view name) const;
  std::optional<std::string> text(std::string_view name) const;
  std::string required(std::string_view name) const { return *text(name); }
  std::optional<std::int64_t> integer(std::string_view name) const;
  double number(std::string_view name) const;
  std::vector<std::string> list(std::string_view name) const;
};

enum class Type { Text, Int, Float };
enum class Kind { Store, StoreTrue, Append, OnOff, Help, Commands };
enum class Count { One, Optional, OneOrMore, None, Command };

class Parser;

struct Argument {
  std::vector<std::string> names;  // options; a positional has none
  std::string dest;
  Kind kind = Kind::Store;
  Count count = Count::One;
  Type type = Type::Text;
  Value default_;
  std::vector<std::string> choices;
  bool required = false;
  std::string metavar, help;
  std::vector<std::pair<std::string, std::string>> commands;  // name, help
  std::vector<std::unique_ptr<Parser>> parsers;

  // The knobs `add_argument` takes by keyword, chained.
  Argument& to(std::string name) { dest = std::move(name); return *this; }
  Argument& shown(std::string name) { metavar = std::move(name); return *this; }
  Argument& of(Type value) { type = value; return *this; }
  Argument& among(std::vector<std::string> allowed) { choices = std::move(allowed); return *this; }
  Argument& or_else(Value value) { default_ = std::move(value); return *this; }
  Argument& must() { required = true; return *this; }
};

class Parser {
 public:
  explicit Parser(std::string prog, std::string description = {});

  Argument& option(std::string name, std::string help, Kind kind = Kind::Store);
  Argument& positional(std::string name, std::string help, Count count = Count::Optional);
  Argument& subcommands(std::string dest, bool required);
  // Under the last `subcommands`.
  Parser& command(std::string name, std::string help, std::string description = {});

  Handler func = nullptr;
  bool infer_map = true;
  std::map<std::string, Value> defaults;

  // Prints and throws `Exit` for `--help` and for anything it will not accept.
  Namespace parse(const std::vector<std::string>& given) const;

  std::string format_usage() const;
  std::string format_help() const;

 private:
  struct Run;
  Namespace parse_known(const std::vector<std::string>& given, std::vector<std::string>& extras) const;
  [[noreturn]] void error(const std::string& message) const;

  std::string prog_, description_;
  std::vector<std::unique_ptr<Argument>> arguments_;
};

// `textwrap.wrap`, over text whose whitespace is already single spaces.
std::vector<std::string> wrap(std::string_view text, std::size_t width);

}  // namespace chunksim::cli::argparse
