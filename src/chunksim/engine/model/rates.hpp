// The drop-rate vocabulary: how upstream's JavaScript reads and writes one.
// Port of `model/rates.py`, whose `Infinity`/`NaN` behaviour is deliberate.
#pragma once
#include <string>
#include <string_view>

#include "model/value.hpp"

namespace chunksim::rates {

double parse_ratio(std::string_view raw);
bool looks_non_numeric(std::string_view raw);
double build_rare_drop_num(std::string_view amount);
double build_clue_complete_num(const Value* amount);
double build_secondary_primary_num(std::string_view amount);
long long secondary_primary_denominator(std::string_view amount);
std::string js_multiply(std::string_view left, std::string_view right);
std::string find_fraction(double value, bool rounded_denominator = false);
// Python's `str(value)` for the scalars a rule can hold.
std::string py_str(const Value& value);

}  // namespace chunksim::rates
