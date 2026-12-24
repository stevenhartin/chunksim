#include "cli2/argparse.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <regex>
#include <set>

#include "model/pycompat.hpp"

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace chunksim::cli::argparse {
namespace {

std::string env(const char* name) {
  const char* value = std::getenv(name);
  return value != nullptr ? value : "";
}

std::string join(const std::vector<std::string>& parts, std::string_view between) {
  std::string out;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) out += between;
    out += parts[i];
  }
  return out;
}

// `shutil.get_terminal_size().columns`
std::size_t terminal_columns() {
  const std::optional<std::int64_t> named = [] {
    try {
      return py::parse_int(env("COLUMNS"));
    } catch (const std::overflow_error&) {
      return std::optional<std::int64_t>();
    }
  }();
  if (named && *named > 0) return static_cast<std::size_t>(*named);
#ifdef _WIN32
  CONSOLE_SCREEN_BUFFER_INFO info;
  if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
    return static_cast<std::size_t>(info.srWindow.Right - info.srWindow.Left + 1);
#else
  winsize size{};
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) return size.ws_col;
#endif
  return 80;
}

// `_colorize.can_colorize()`, which asks about stdout even for a message bound for stderr.
bool can_colorize() {
  const std::string python = env("PYTHON_COLORS");
  if (python == "0") return false;
  if (python == "1") return true;
  if (!env("NO_COLOR").empty()) return false;
  if (!env("FORCE_COLOR").empty()) return true;
  if (env("TERM") == "dumb") return false;
#ifdef _WIN32
  DWORD mode = 0;
  return _isatty(_fileno(stdout)) && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) &&
         (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
  return isatty(STDOUT_FILENO) != 0;
#endif
}

struct Theme {
  std::string usage, prog, heading, summary_long, summary_short, summary_label, summary_action, long_option, short_option,
      label, action, reset;
  static Theme now() {
    if (!can_colorize()) return {};
    return {"\x1b[1;34m", "\x1b[1;35m", "\x1b[1;34m", "\x1b[36m",   "\x1b[32m",   "\x1b[33m",
            "\x1b[32m",   "\x1b[1;36m", "\x1b[1;32m", "\x1b[1;33m", "\x1b[1;32m", "\x1b[0m"};
  }
};

// How long a string prints, its colours left out.
std::size_t shown_length(std::string_view text) {
  std::string plain;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\x1b') i = text.find('m', i);
    else plain += text[i];
  }
  return py::length(plain);
}

std::string collapsed(std::string_view text) {
  std::string out;
  for (const char c : text) {
    const bool space = c == ' ' || (c >= '\t' && c <= '\r');
    if (!space) out += c;
    else if (!out.empty() && out.back() != ' ') out += ' ';
  }
  while (out.ends_with(' ')) out.pop_back();
  return out;
}

// The classes `textwrap` sorts characters into. A byte of a longer sequence
// counts as a letter, except where it belongs to a dash or quote (U+2000-206F).
bool is_word(std::string_view text, std::size_t at) {
  const auto c = static_cast<unsigned char>(text[at]);
  if (c < 0x80) return std::isalnum(c) != 0 || c == '_';
  std::size_t lead = at;
  while (lead > 0 && (static_cast<unsigned char>(text[lead]) & 0xC0) == 0x80) --lead;
  return !(static_cast<unsigned char>(text[lead]) == 0xE2 && lead + 1 < text.size() &&
           (static_cast<unsigned char>(text[lead + 1]) == 0x80 || static_cast<unsigned char>(text[lead + 1]) == 0x81));
}
bool is_letter(std::string_view text, std::size_t at) {
  return at < text.size() && is_word(text, at) && std::isdigit(static_cast<unsigned char>(text[at])) == 0;
}
bool is_punct_word(std::string_view text, std::size_t at) {
  return is_word(text, at) || std::string_view("!\"'&.,?").contains(text[at]);
}

// `TextWrapper.wordsep_re.split`: runs of space, words broken after a hyphen, and dashes.
std::vector<std::string> split_words(std::string_view text) {
  std::vector<std::string> out;
  const auto dash_run = [&](std::size_t at) {  // two or more hyphens and then a word: their end, or 0
    std::size_t end = at;
    while (end < text.size() && text[end] == '-') ++end;
    return end - at >= 2 && end < text.size() && is_word(text, end) ? end : 0;
  };
  for (std::size_t at = 0; at < text.size();) {
    std::size_t end = at;
    if (text[at] == ' ') {
      while (end < text.size() && text[end] == ' ') ++end;
    } else if (at > 0 && is_punct_word(text, at - 1) && dash_run(at) != 0) {
      end = dash_run(at);
    } else {
      for (end = at + 1;; ++end) {
        if (end == text.size() || text[end] == ' ') break;
        // After a hyphen: two letters before it, or a letter, a hyphen and a letter; and letters after.
        const std::size_t hyphen = end - 1;
        if (hyphen > at && text[hyphen] == '-') {
          const bool before = (hyphen >= 2 && is_letter(text, hyphen - 1) && is_letter(text, hyphen - 2)) ||
                              (hyphen >= 3 && is_letter(text, hyphen - 1) && text[hyphen - 2] == '-' && is_letter(text, hyphen - 3));
          const bool after = is_letter(text, end) &&
                             (is_letter(text, end + 1) || (end + 1 < text.size() && text[end + 1] == '-' && is_letter(text, end + 2)));
          if (before && after) break;
        }
        if (is_punct_word(text, end - 1) && dash_run(end) != 0) break;
      }
    }
    out.emplace_back(text.substr(at, end - at));
    at = end;
  }
  return out;
}

std::string shown(const Value& value) {
  struct {
    std::string operator()(std::monostate) const { return "None"; }
    std::string operator()(bool v) const { return v ? "True" : "False"; }
    std::string operator()(std::int64_t v) const { return std::to_string(v); }
    std::string operator()(double v) const { return py::repr(v); }
    std::string operator()(const std::string& v) const { return v; }
    std::string operator()(const std::vector<std::string>&) const { return "[]"; }
  } text;
  return std::visit(text, value);
}

// What an `Argument` calls its value in help: `METAVAR`, `{a,b}`, or a name of its own.
std::string metavar_of(const Argument& argument) {
  if (!argument.metavar.empty()) return argument.metavar;
  if (argument.kind == Kind::Commands) {
    std::vector<std::string> names;
    for (const auto& [name, _] : argument.commands) names.push_back(name);
    return "{" + join(names, ",") + "}";
  }
  if (!argument.choices.empty()) return "{" + join(argument.choices, ",") + "}";
  if (argument.names.empty()) return argument.dest;
  std::string upper = argument.dest;
  for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return upper;
}

std::string args_of(const Argument& argument) {
  const std::string metavar = metavar_of(argument);
  switch (argument.count) {
    case Count::Optional: return "[" + metavar + "]";
    case Count::OneOrMore: return metavar + " [" + metavar + " ...]";
    case Count::Command: return metavar + " ...";
    case Count::None: return "";
    case Count::One: break;
  }
  return metavar;
}

struct ArgumentError {
  std::string message;
};
[[noreturn]] void refuse(const Argument& argument, const std::string& message) {
  std::string name = !argument.names.empty()     ? join(argument.names, "/")
                     : !argument.metavar.empty() ? argument.metavar
                                                 : argument.dest;
  throw ArgumentError{"argument " + name + ": " + message};
}

Value converted(const Argument& argument, const std::string& given) {
  if (argument.type == Type::Text) return given;
  try {
    if (argument.type == Type::Int) {
      if (const auto value = py::parse_int(given)) return *value;
    } else if (const auto value = py::parse_float(given)) {
      return *value;
    }
  } catch (const std::overflow_error&) {
  }
  refuse(argument, std::string("invalid ") + (argument.type == Type::Int ? "int" : "float") + " value: " +
                       py::repr(std::string_view(given)));
}

void check_choice(const Argument& argument, const std::string& given) {
  std::vector<std::string> allowed = argument.choices;
  for (const auto& [name, _] : argument.commands) allowed.push_back(name);
  if (allowed.empty() || std::ranges::contains(allowed, given)) return;
  for (std::string& name : allowed) name = py::repr(std::string_view(name));
  refuse(argument, "invalid choice: " + py::repr(std::string_view(given)) + " (choose from " + join(allowed, ", ") + ")");
}

// How many of the arguments ahead one argument may take, over a string of `A`
// (a value), `O` (an option) and `-` (the `--` between them).
const char* pattern_of(const Argument& argument) {
  const bool option = !argument.names.empty();
  switch (argument.count) {
    case Count::One: return option ? "([A])" : "(-*A-*)";
    case Count::Optional: return option ? "(A?)" : "(-*A?-*)";
    case Count::OneOrMore: return option ? "(A+)" : "(-*A[A-]*)";
    case Count::Command: return "(-*A[-AO]*)";
    case Count::None: break;
  }
  return "()";
}

std::size_t match_one(const Argument& argument, const std::string& pattern) {
  std::smatch found;
  if (std::regex_search(pattern, found, std::regex(pattern_of(argument)), std::regex_constants::match_continuous))
    return static_cast<std::size_t>(found[1].length());
  refuse(argument, argument.count == Count::One         ? "expected one argument"
                   : argument.count == Count::OneOrMore ? "expected at least one argument"
                                                        : "expected at most one argument");
}

// Several positionals at once, as many of them as fit.
std::vector<std::size_t> match_partial(const std::vector<const Argument*>& arguments, const std::string& pattern) {
  for (std::size_t held = arguments.size(); held > 0; --held) {
    std::string whole;
    for (std::size_t i = 0; i < held; ++i) whole += pattern_of(*arguments[i]);
    std::smatch found;
    if (!std::regex_search(pattern, found, std::regex(whole), std::regex_constants::match_continuous)) continue;
    std::vector<std::size_t> out;
    for (std::size_t i = 1; i < found.size(); ++i) out.push_back(static_cast<std::size_t>(found[i].length()));
    const auto end = static_cast<std::size_t>(found[0].length());
    if (end < pattern.size() && pattern[end] == 'O')
      while (!out.empty() && out.back() == 0) out.pop_back();
    return out;
  }
  return {};
}

}  // namespace

bool Namespace::flag(std::string_view name) const {
  const auto at = values.find(name);
  return at != values.end() && std::holds_alternative<bool>(at->second) && std::get<bool>(at->second);
}
std::optional<std::string> Namespace::text(std::string_view name) const {
  const auto at = values.find(name);
  if (at == values.end() || !std::holds_alternative<std::string>(at->second)) return std::nullopt;
  return std::get<std::string>(at->second);
}
std::optional<std::int64_t> Namespace::integer(std::string_view name) const {
  const auto at = values.find(name);
  if (at == values.end() || !std::holds_alternative<std::int64_t>(at->second)) return std::nullopt;
  return std::get<std::int64_t>(at->second);
}
double Namespace::number(std::string_view name) const {
  const Value& held = values.find(name)->second;
  return std::holds_alternative<double>(held) ? std::get<double>(held) : static_cast<double>(std::get<std::int64_t>(held));
}
std::vector<std::string> Namespace::list(std::string_view name) const {
  const auto at = values.find(name);
  if (at == values.end() || !std::holds_alternative<std::vector<std::string>>(at->second)) return {};
  return std::get<std::vector<std::string>>(at->second);
}

std::vector<std::string> wrap(std::string_view text, std::size_t width) {
  std::vector<std::string> chunks = split_words(text), lines;
  std::ranges::reverse(chunks);
  while (!chunks.empty()) {
    std::vector<std::string> line;
    std::size_t length = 0;
    if (chunks.back() == " " && !lines.empty()) chunks.pop_back();
    while (!chunks.empty() && length + py::length(chunks.back()) <= width) {
      length += py::length(chunks.back());
      line.push_back(std::move(chunks.back()));
      chunks.pop_back();
    }
    if (!chunks.empty() && py::length(chunks.back()) > width) {
      // Too long for any line: cut, after a hyphen where there is one.
      const std::size_t space = std::max<std::size_t>(width - length, 1);
      std::string& chunk = chunks.back();
      std::size_t end = 0;
      for (std::size_t seen = 0; end < chunk.size(); ++end)
        if ((static_cast<unsigned char>(chunk[end]) & 0xC0) != 0x80 && seen++ == space) break;
      if (length < width) {
        const std::size_t hyphen = std::string_view(chunk).substr(0, end).rfind('-');
        if (hyphen != std::string::npos && hyphen > 0 && chunk.find_first_not_of('-') < hyphen) end = hyphen + 1;
        line.push_back(chunk.substr(0, end));
        chunk.erase(0, end);
      } else if (line.empty()) {
        line.push_back(std::move(chunk));
        chunks.pop_back();
      }
    }
    if (!line.empty() && line.back().find_first_not_of(' ') == std::string::npos) line.pop_back();
    if (!line.empty()) lines.push_back(join(line, ""));
  }
  return lines;
}

Parser::Parser(std::string prog, std::string description) : prog_(std::move(prog)), description_(std::move(description)) {
  Argument& help = option("--help", "show this help message and exit", Kind::Help);
  help.names = {"-h", "--help"};
}

Argument& Parser::option(std::string name, std::string help, Kind kind) {
  Argument& out = *arguments_.emplace_back(std::make_unique<Argument>());
  out.dest = name.substr(name.find_first_not_of('-'));
  std::ranges::replace(out.dest, '-', '_');
  out.names = {name};
  if (kind == Kind::OnOff) out.names.push_back("--no-" + name.substr(2));
  out.kind = kind, out.help = std::move(help);
  if (kind != Kind::Store && kind != Kind::Append) out.count = Count::None;
  if (kind == Kind::StoreTrue) out.default_ = false;
  return out;
}
Argument& Parser::positional(std::string name, std::string help, Count count) {
  Argument& out = *arguments_.emplace_back(std::make_unique<Argument>());
  out.dest = std::move(name), out.help = std::move(help), out.count = count;
  out.required = count != Count::Optional;
  return out;
}
Argument& Parser::subcommands(std::string dest, bool required) {
  Argument& out = *arguments_.emplace_back(std::make_unique<Argument>());
  out.dest = std::move(dest), out.kind = Kind::Commands, out.count = Count::Command, out.required = required;
  return out;
}
Parser& Parser::command(std::string name, std::string help, std::string description) {
  Argument& group = *arguments_.back();
  group.parsers.push_back(std::make_unique<Parser>(prog_ + " " + name, std::move(description)));
  group.commands.emplace_back(std::move(name), std::move(help));
  return *group.parsers.back();
}

std::string Parser::format_usage() const {
  const Theme t = Theme::now();
  const std::size_t text_width = terminal_columns() - 2;
  std::vector<std::string> options, positionals;
  for (const auto& argument : arguments_) {
    if (argument->names.empty()) {
      positionals.push_back(t.summary_action + args_of(*argument) + t.reset);
      continue;
    }
    const std::string& color = argument->names.front().size() > 2 ? t.summary_long : t.summary_short;
    std::string part = argument->count == Count::None
                           ? color + (argument->kind == Kind::OnOff ? join(argument->names, " | ") : argument->names.front()) + t.reset
                           : color + argument->names.front() + " " + t.summary_label + args_of(*argument) + t.reset;
    options.push_back(argument->required ? part : "[" + part + "]");
  }
  constexpr std::string_view kPrefix = "usage: ";
  std::vector<std::string> all{prog_};
  all.insert(all.end(), options.begin(), options.end());
  all.insert(all.end(), positionals.begin(), positionals.end());
  std::string usage = join(all, " ");
  if (kPrefix.size() + shown_length(usage) > text_width) {
    const auto fold = [&](const std::vector<std::string>& parts, const std::string& indent, bool after_prefix, std::vector<std::string>& lines) {
      const std::size_t first = lines.size();
      std::vector<std::string> line;
      std::size_t length = (after_prefix ? kPrefix.size() : indent.size()) - 1;
      for (const std::string& part : parts) {
        if (length + 1 + shown_length(part) > text_width && !line.empty()) {
          lines.push_back(indent + join(line, " "));
          line.clear();
          length = indent.size() - 1;
        }
        line.push_back(part);
        length += shown_length(part) + 1;
      }
      if (!line.empty()) lines.push_back(indent + join(line, " "));
      if (after_prefix) lines[first].erase(0, indent.size());
    };
    std::vector<std::string> lines;
    if (static_cast<double>(kPrefix.size() + prog_.size()) <= 0.75 * static_cast<double>(text_width)) {
      const std::string indent(kPrefix.size() + prog_.size() + 1, ' ');
      std::vector<std::string> head{prog_};
      head.insert(head.end(), options.begin(), options.end());  // `-h` is always one
      fold(head, indent, true, lines);
      fold(positionals, indent, false, lines);
    } else {
      const std::string indent(kPrefix.size(), ' ');
      std::vector<std::string> parts = options;
      parts.insert(parts.end(), positionals.begin(), positionals.end());
      fold(parts, indent, false, lines);
      if (lines.size() > 1) {
        lines.clear();
        fold(options, indent, false, lines);
        fold(positionals, indent, false, lines);
      }
      lines.insert(lines.begin(), prog_);
    }
    usage = join(lines, "\n");
  }
  return t.usage + std::string(kPrefix) + t.reset + t.prog + prog_ + t.reset + usage.substr(prog_.size()) + "\n";
}

std::string Parser::format_help() const {
  const Theme t = Theme::now();
  const std::size_t width = terminal_columns() - 2;
  constexpr std::size_t kIndent = 2;
  const std::size_t widest_help = std::min<std::size_t>(24, width > 24 ? width - 20 : 4);

  const auto invocation = [&](const Argument& argument) {
    if (argument.names.empty()) return t.action + metavar_of(argument) + t.reset;
    std::vector<std::string> names;
    for (const std::string& name : argument.names) names.push_back((name.size() > 2 ? t.long_option : t.short_option) + name + t.reset);
    const std::string listed = join(names, ", ");
    return argument.count == Count::None ? listed : listed + " " + t.label + args_of(argument) + t.reset;
  };
  std::size_t longest = 0;
  for (const auto& argument : arguments_) {
    longest = std::max(longest, shown_length(invocation(*argument)) + kIndent);
    for (const auto& [name, _] : argument->commands) longest = std::max(longest, py::length(name) + 2 * kIndent);
  }
  const std::size_t help_at = std::min(longest + 2, widest_help);
  const std::size_t help_width = std::max<std::size_t>(width > help_at ? width - help_at : 0, 11);

  const auto entry = [&](const std::string& head, const std::string& help, std::size_t indent) {
    std::string out = std::string(indent, ' ') + head;
    if (help.empty()) return out + "\n";
    const std::size_t room = help_at > indent + 2 ? help_at - indent - 2 : 0, length = shown_length(head);
    std::size_t first = 0;
    if (length <= room) out += std::string(room - length + 2, ' ');
    else out += "\n", first = help_at;
    for (const std::string& line : wrap(collapsed(help), help_width)) {
      out += std::string(first, ' ') + line + "\n";
      first = help_at;
    }
    return out;
  };
  const auto group = [&](const char* title, bool options) {
    std::string held;
    for (const auto& argument : arguments_) {
      if (argument->names.empty() == options) continue;
      held += entry(invocation(*argument), py::replace_all(argument->help, "%(default)s", shown(argument->default_)), kIndent);
      for (const auto& [name, help] : argument->commands) held += entry(t.action + name + t.reset, help, 2 * kIndent);
    }
    return held.empty() ? held : "\n" + t.heading + title + ":" + t.reset + "\n" + held;
  };
  std::string out = format_usage();
  if (!description_.empty()) out += "\n" + join(wrap(collapsed(description_), std::max<std::size_t>(width, 11)), "\n") + "\n";
  return out + group("positional arguments", false) + group("options", true);
}

void Parser::error(const std::string& message) const {
  std::fputs((format_usage() + prog_ + ": error: " + message + "\n").c_str(), stderr);
  throw Exit{2};
}

// One pass over a command line, `_parse_known_args`.
struct Parser::Run {
  struct Candidate {
    const Argument* argument;  // null for something shaped like an option that is not one
    std::string name;
    bool separated = false;  // by `=`
    std::optional<std::string> value;
  };

  const Parser& parser;
  const std::vector<std::string>& given;
  std::vector<std::string>& extras;
  Namespace& out;
  std::map<std::size_t, std::vector<Candidate>> options;
  std::string pattern;
  std::set<const Argument*> seen;
  std::vector<const Argument*> positionals;

  std::vector<std::pair<std::string, const Argument*>> names() const {
    std::vector<std::pair<std::string, const Argument*>> all;
    for (const auto& argument : parser.arguments_)
      for (const std::string& name : argument->names) all.emplace_back(name, argument.get());
    return all;
  }

  std::optional<std::vector<Candidate>> as_option(const std::string& text) const {
    if (text.empty() || text[0] != '-') return std::nullopt;
    const auto all = names();
    const auto exact = [&](std::string_view name) {
      const auto at = std::ranges::find(all, name, [](const auto& entry) { return std::string_view(entry.first); });
      return at == all.end() ? nullptr : at->second;
    };
    if (const Argument* found = exact(text)) return std::vector{Candidate{found, text, false, std::nullopt}};
    if (text.size() == 1) return std::nullopt;
    const std::size_t equals = text.find('=');
    const std::string name = text.substr(0, equals);
    const std::optional<std::string> value = equals == std::string::npos ? std::nullopt : std::optional(text.substr(equals + 1));
    if (value)
      if (const Argument* found = exact(name)) return std::vector{Candidate{found, name, true, value}};
    std::vector<Candidate> found;
    for (const auto& [option, argument] : all) {
      if (text[1] != '-' && option == text.substr(0, 2)) found.push_back({argument, option, false, text.substr(2)});
      else if (option.starts_with(name)) found.push_back({argument, option, value.has_value(), value});
    }
    if (!found.empty()) return found;
    const std::size_t digit = text[1] == '.' ? 2 : 1;
    if (digit < text.size() && std::isdigit(static_cast<unsigned char>(text[digit])) != 0) return std::nullopt;
    if (text.contains(' ')) return std::nullopt;
    return std::vector{Candidate{nullptr, text, false, std::nullopt}};
  }

  void take(const Argument& argument, const std::vector<std::string>& values, const std::string& name) {
    seen.insert(&argument);
    const auto one = [&](const std::string& text) {
      Value value = converted(argument, text);
      check_choice(argument, text);
      return value;
    };
    switch (argument.kind) {
      case Kind::Help:
        std::fputs(parser.format_help().c_str(), stdout);
        throw Exit{0};
      case Kind::StoreTrue: out.values[argument.dest] = true; return;
      case Kind::OnOff: out.values[argument.dest] = !name.starts_with("--no-"); return;
      case Kind::Append: {
        std::vector<std::string> held = out.list(argument.dest);
        one(values.front());
        held.push_back(values.front());
        out.values[argument.dest] = std::move(held);
        return;
      }
      case Kind::Commands: {
        check_choice(argument, values.front());
        out.values[argument.dest] = values.front();
        const auto at = std::ranges::find(argument.commands, values.front(), &std::pair<std::string, std::string>::first);
        Namespace inner = argument.parsers[static_cast<std::size_t>(at - argument.commands.begin())]->parse_known(
            {values.begin() + 1, values.end()}, extras_of_command);
        for (auto& [key, value] : inner.values) out.values[key] = std::move(value);
        if (inner.func != nullptr) out.func = inner.func, out.infer_map = inner.infer_map;
        return;
      }
      case Kind::Store: break;
    }
    if (argument.count == Count::OneOrMore) {
      for (const std::string& value : values) one(value);
      out.values[argument.dest] = values;
    } else if (!values.empty()) {
      out.values[argument.dest] = one(values.front());
    } else {
      out.values[argument.dest] = argument.default_;
    }
  }
  std::vector<std::string> extras_of_command;

  std::size_t consume_option(std::size_t start) {
    const std::vector<Candidate>& candidates = options.at(start);
    if (candidates.size() > 1) {
      std::vector<std::string> matches;
      for (const Candidate& candidate : candidates) matches.push_back(candidate.name);
      throw ArgumentError{"ambiguous option: " + given[start] + " could match " + join(matches, ", ")};
    }
    Candidate now = candidates.front();
    struct Taken {
      const Argument* argument;
      std::vector<std::string> values;
      std::string name;
    };
    std::vector<Taken> taken;
    std::size_t stop = start + 1;
    while (true) {
      if (now.argument == nullptr) {
        extras.push_back(given[start]);
        return start + 1;
      }
      if (!now.value) {
        const std::size_t count = match_one(*now.argument, pattern.substr(start + 1));
        stop = start + 1 + count;
        taken.push_back({now.argument, {given.begin() + static_cast<std::ptrdiff_t>(start) + 1, given.begin() + static_cast<std::ptrdiff_t>(stop)}, now.name});
        break;
      }
      const std::size_t count = match_one(*now.argument, "A");
      if (count == 1) {
        taken.push_back({now.argument, {*now.value}, now.name});
        break;
      }
      // A flag that takes nothing, with something stuck to it: `-hx` is `-h -x`.
      if (now.name[1] == '-' || now.value->empty() || now.separated || now.value->front() == '-')
        refuse(*now.argument, "ignored explicit argument " + py::repr(std::string_view(*now.value)));
      taken.push_back({now.argument, {}, now.name});
      const std::string next = std::string("-") + now.value->front();
      const auto all = names();
      const auto at = std::ranges::find(all, next, &std::pair<std::string, const Argument*>::first);
      if (at == all.end()) {
        extras.push_back("-" + *now.value);
        break;
      }
      std::string rest = now.value->substr(1);
      const bool equals = rest.starts_with('=');
      now = {at->second, next, equals, rest.empty() ? std::nullopt : std::optional(equals ? rest.substr(1) : rest)};
    }
    for (const Taken& each : taken) take(*each.argument, each.values, each.name);
    return stop;
  }

  std::size_t consume_positionals(std::size_t start) {
    const std::vector<std::size_t> counts = match_partial(positionals, pattern.substr(start));
    for (std::size_t i = 0; i < counts.size(); ++i) {
      const Argument& argument = *positionals[i];
      std::vector<std::string> values(given.begin() + static_cast<std::ptrdiff_t>(start),
                                      given.begin() + static_cast<std::ptrdiff_t>(start + counts[i]));
      const std::string_view covered = std::string_view(pattern).substr(start, counts[i]);
      if (argument.count == Count::Command ? covered.starts_with('-') : covered.contains('-'))
        values.erase(std::ranges::find(values, std::string("--")));
      start += counts[i];
      take(argument, values, {});
    }
    positionals.erase(positionals.begin(), positionals.begin() + static_cast<std::ptrdiff_t>(counts.size()));
    return start;
  }

  void go() {
    for (const auto& argument : parser.arguments_)
      if (argument->names.empty()) positionals.push_back(argument.get());
    for (std::size_t i = 0; i < given.size(); ++i) {
      if (given[i] == "--") {
        pattern += '-';
        pattern.append(given.size() - i - 1, 'A');
        break;
      }
      if (auto found = as_option(given[i])) options[i] = std::move(*found), pattern += 'O';
      else pattern += 'A';
    }
    std::size_t start = 0;
    while (!options.empty() && start <= options.rbegin()->first) {
      const std::size_t next = options.lower_bound(start)->first;
      if (start != next) {
        const std::size_t end = consume_positionals(start);
        if (end > start) {
          start = end;
          continue;
        }
      }
      if (!options.contains(start)) {
        extras.insert(extras.end(), given.begin() + static_cast<std::ptrdiff_t>(start), given.begin() + static_cast<std::ptrdiff_t>(next));
        start = next;
      }
      start = consume_option(start);
    }
    const std::size_t stop = consume_positionals(start);
    extras.insert(extras.end(), given.begin() + static_cast<std::ptrdiff_t>(stop), given.end());
    std::vector<std::string> missing;
    for (const auto& argument : parser.arguments_)
      if (argument->required && !seen.contains(argument.get()))
        missing.push_back(!argument->names.empty() ? join(argument->names, "/") : !argument->metavar.empty() ? argument->metavar : argument->dest);
    if (!missing.empty()) throw ArgumentError{"the following arguments are required: " + join(missing, ", ")};
    extras.insert(extras.end(), extras_of_command.begin(), extras_of_command.end());
  }
};

Namespace Parser::parse_known(const std::vector<std::string>& given, std::vector<std::string>& extras) const {
  Namespace out;
  out.func = func, out.infer_map = infer_map;
  for (const auto& argument : arguments_)
    if (argument->kind != Kind::Help) out.values[argument->dest] = argument->default_;
  for (const auto& [name, value] : defaults) out.values.try_emplace(name, value);
  try {
    Run{*this, given, extras, out, {}, {}, {}, {}, {}}.go();
  } catch (const ArgumentError& refused) {
    error(refused.message);
  }
  return out;
}

Namespace Parser::parse(const std::vector<std::string>& given) const {
  std::vector<std::string> extras;
  Namespace out = parse_known(given, extras);
  if (!extras.empty()) error("unrecognized arguments: " + join(extras, " "));
  return out;
}

}  // namespace chunksim::cli::argparse
