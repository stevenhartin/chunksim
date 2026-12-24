#include "model/rates.hpp"

#include <cmath>
#include <limits>

#include "model/pycompat.hpp"

namespace chunksim::rates {
namespace {
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

std::string format_js_number(double value) {
  if (value == std::trunc(value)) return py::int_grouped(value);
  return py::repr_grouped(value);
}
double js_number(std::string_view text) {
  text = py::strip(text);
  if (text.empty()) return 0.0;
  return py::parse_float(text).value_or(kNan);
}
}  // namespace

double parse_ratio(std::string_view raw) {
  const std::string cleaned = py::replace_all(raw, "~", "");
  const std::size_t slash = cleaned.find('/');
  if (slash == std::string::npos) return kNan;
  const auto numerator = py::parse_float(std::string_view(cleaned).substr(0, slash));
  const auto denominator = py::parse_float(std::string_view(cleaned).substr(slash + 1));
  if (!numerator || !denominator) return kNan;
  if (*denominator == 0) {
    if (*numerator == 0) return kNan;
    return *numerator > 0 ? kInf : -kInf;
  }
  return *numerator / *denominator;
}

bool looks_non_numeric(std::string_view raw) {
  return !py::parse_float(py::replace_all(py::replace_all(raw, "/", ""), "@", ""));
}

double build_rare_drop_num(std::string_view amount) {
  if (amount == "0") return parse_ratio("1/999999999999999");
  return parse_ratio("1/" + std::string(amount));
}

double build_clue_complete_num(const Value* amount) {
  if (amount == nullptr) return kNan;
  if (amount->is_bool()) return 100.0;
  return py::parse_float(py_str(*amount)).value_or(kNan);
}

double build_secondary_primary_num(std::string_view amount) {
  return parse_ratio("1/" + std::string(amount));
}

long long secondary_primary_denominator(std::string_view amount) {
  return py::parse_int(amount).value_or(0);
}

std::string js_multiply(std::string_view left, std::string_view right) {
  const double product = js_number(left) * js_number(right);
  return std::isnan(product) ? "NaN" : format_js_number(product);
}

std::string find_fraction(double value, bool rounded_denominator) {
  if (std::isnan(value) || value == 0) return "NaN";
  double ratio = std::floor((1 / value) * 100.0 + 0.5) / 100.0;
  if (rounded_denominator) ratio = std::floor(ratio);
  return "1/" + format_js_number(ratio);
}

std::string py_str(const Value& value) {
  switch (value.type) {
    case Value::Type::Bool: return value.b ? "True" : "False";
    case Value::Type::Int: return std::to_string(value.i);
    case Value::Type::Float: return py::repr(value.f);
    case Value::Type::Str: return str(value.s);
    case Value::Type::Null: return "None";
    default: return "";
  }
}

}  // namespace chunksim::rates
