#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace chunksim::text {
// Rows as `csv.reader` splits them: `"` quotes a field, doubled inside one, and a blank line is an empty row.
inline std::vector<std::vector<std::string>> csv_rows(std::string_view text) {
  std::vector<std::vector<std::string>> out;
  std::vector<std::string> row;
  std::string cell;
  bool quoted = false, any = false;
  const auto close = [&] {
    row.push_back(std::move(cell));
    cell.clear();
  };
  for (std::size_t at = 0; at < text.size(); ++at) {
    const char c = text[at];
    if (quoted) {
      if (c != '"') cell += c;
      else if (text.substr(at + 1).starts_with('"')) cell += text[++at];
      else quoted = false;
    } else if (c == '"' && cell.empty()) {
      quoted = any = true;
    } else if (c == ',') {
      any = true;
      close();
    } else if (c == '\n' || c == '\r') {
      if (c == '\r' && text.substr(at + 1).starts_with('\n')) ++at;
      if (any) close();
      out.push_back(std::move(row));
      row.clear();
      any = false;
    } else {
      any = true;
      cell += c;
    }
  }
  if (any) {
    close();
    out.push_back(std::move(row));
  }
  return out;
}
}  // namespace chunksim::text
