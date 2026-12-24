// The places where Python's answer is not the obvious C++ one.
//
// Each of these is a silent wrong number otherwise, so they live together and
// `tests/test_engine_pycompat.py` fuzzes every one against the interpreter.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace chunksim::py {

// `float(text)`, or nothing where Python raises `ValueError`. ASCII only.
std::optional<double> parse_float(std::string_view text);
// `int(text)` in base 10, or nothing.
std::optional<std::int64_t> parse_int(std::string_view text);
// `repr(value)`.
std::string repr(double value);
// `f"{value:,}"` for a float: `repr` with thousands separators.
std::string repr_grouped(double value);
// `f"{int(value):,}"`, exact at any magnitude. Throws where `int()` raises.
std::string int_grouped(double value);
// `f"{value:.{digits}f}"`, and the same with `,`.
std::string fixed(double value, int digits, bool grouped = false);
// `round(value, digits)`: correctly rounded, ties to even.
double round(double value, int digits);
// `f"{value:g}"`.
std::string general(double value);
// `round(value)`.
double round(double value);
// `sum(values)` over floats, **compensated since 3.12**. A plain loop gives
// `sum([0.1] * 10) == 0.9999999999999999` where Python says `1.0`.
double sum(std::span<const double> values);
// `text.lower()` for ASCII and Latin-1, which is all the export holds.
std::string lower(std::string_view text);
// `bytes.decode("utf-8", "replace")`.
std::string utf8_replace(std::string_view bytes);
// `len(text)`, and `f"{text:<width}"` and `f"{text:>width}"`: by code point, not by byte.
std::size_t length(std::string_view text);
std::string ljust(std::string text, std::size_t width);
std::string rjust(std::string text, std::size_t width);
// `repr(text)` for a `str`.
std::string repr(std::string_view text);
std::string_view strip(std::string_view text);
std::string replace_all(std::string_view text, std::string_view from, std::string_view to);

// `random.Random(seed)`: the same MT19937, the same seeding, and the same
// rejection sampling, because the roll sequence *is* the simulation.
class Random {
 public:
  explicit Random(std::uint64_t seed);
  explicit Random(const std::array<std::uint32_t, 625>& state) : state_(state) {}
  std::uint64_t getrandbits(int bits);
  std::uint64_t randbelow(std::uint64_t n);
  double random();
  // `getstate()[1]`: 624 words and the position.
  const std::array<std::uint32_t, 625>& state() const { return state_; }

 private:
  std::uint32_t next();
  std::array<std::uint32_t, 625> state_{};
};

}  // namespace chunksim::py
