#include "model/pycompat.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace chunksim::py {
namespace {

bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r') || (c >= '\x1c' && c <= '\x1f'); }
bool digit(char c) { return c >= '0' && c <= '9'; }

// Digits with single underscores between them, appended without the
// underscores. False where Python would refuse the grouping.
bool take_digits(std::string_view text, std::size_t& at, std::string& out) {
  if (at >= text.size() || !digit(text[at])) return false;
  while (at < text.size()) {
    if (digit(text[at])) {
      out.push_back(text[at++]);
    } else if (text[at] == '_' && at + 1 < text.size() && digit(text[at + 1])) {
      ++at;
    } else {
      break;
    }
  }
  return true;
}

std::string group(std::string_view digits) {
  std::string out;
  for (std::size_t i = 0; i < digits.size(); ++i) {
    if (i != 0 && (digits.size() - i) % 3 == 0) out.push_back(',');
    out.push_back(digits[i]);
  }
  return out;
}

std::string group_number(const std::string& text) {
  std::size_t start = !text.empty() && text[0] == '-' ? 1 : 0;
  std::size_t end = start;
  while (end < text.size() && digit(text[end])) ++end;
  return text.substr(0, start) + group(std::string_view(text).substr(start, end - start)) +
         text.substr(end);
}

std::string printf_fixed(double value, int digits) {
  const int need = std::snprintf(nullptr, 0, "%.*f", digits, value);
  std::string out(static_cast<std::size_t>(need) + 1, '\0');
  std::snprintf(out.data(), out.size(), "%.*f", digits, value);
  out.pop_back();
  return out;
}

}  // namespace

std::string_view strip(std::string_view text) {
  while (!text.empty() && space(text.front())) text.remove_prefix(1);
  while (!text.empty() && space(text.back())) text.remove_suffix(1);
  return text;
}

std::optional<double> parse_float(std::string_view text) {
  text = strip(text);
  std::size_t at = 0;
  bool negative = false;
  if (at < text.size() && (text[at] == '+' || text[at] == '-')) negative = text[at++] == '-';
  const std::string word = lower(text.substr(at));
  if (word == "inf" || word == "infinity")
    return negative ? -std::numeric_limits<double>::infinity()
                    : std::numeric_limits<double>::infinity();
  if (word == "nan") return std::nan("");
  std::string clean;
  const bool whole = take_digits(text, at, clean);
  bool part = false;
  if (at < text.size() && text[at] == '.') {
    ++at;
    clean.push_back('.');
    part = take_digits(text, at, clean);
  }
  if (!whole && !part) return std::nullopt;
  if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
    ++at;
    clean.push_back('e');
    if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
      if (text[at] == '-') clean.push_back('-');
      ++at;
    }
    if (!take_digits(text, at, clean)) return std::nullopt;
  }
  if (at != text.size()) return std::nullopt;
  if (clean.front() == '.') clean.insert(clean.begin(), '0');
  double value = 0;
  const auto result = std::from_chars(clean.data(), clean.data() + clean.size(), value);
  if (result.ec == std::errc::result_out_of_range) {
    // Python overflows to inf and underflows to zero rather than raising.
    value = std::strtod(clean.c_str(), nullptr);
  } else if (result.ec != std::errc{}) {
    return std::nullopt;
  }
  return negative ? -value : value;
}

std::optional<std::int64_t> parse_int(std::string_view text) {
  text = strip(text);
  std::size_t at = 0;
  std::string clean;
  if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
    if (text[at] == '-') clean.push_back('-');
    ++at;
  }
  if (!take_digits(text, at, clean) || at != text.size()) return std::nullopt;
  std::int64_t value = 0;
  const auto result = std::from_chars(clean.data(), clean.data() + clean.size(), value);
  if (result.ec != std::errc{}) throw std::overflow_error("integer beyond 64 bits: " + clean);
  return value;
}

std::string repr(double value) {
  if (std::isnan(value)) return "nan";
  if (std::isinf(value)) return value < 0 ? "-inf" : "inf";
  char buffer[64];
  const auto end = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::scientific);
  std::string_view text(buffer, static_cast<std::size_t>(end.ptr - buffer));
  std::string out;
  if (text.front() == '-') {
    out.push_back('-');
    text.remove_prefix(1);
  }
  const std::size_t e = text.find('e');
  int exponent = 0;
  const std::size_t digits_at = text[e + 1] == '+' ? e + 2 : e + 1;
  std::from_chars(text.data() + digits_at, text.data() + text.size(), exponent);
  std::string digits(1, text[0]);
  if (e > 1) digits.append(text.substr(2, e - 2));
  if (exponent < -4 || exponent >= 16) {
    out.push_back(digits[0]);
    if (digits.size() > 1) out.append(".").append(digits, 1);
    char tail[16];
    std::snprintf(tail, sizeof tail, "e%c%02d", exponent < 0 ? '-' : '+', std::abs(exponent));
    return out + tail;
  }
  if (exponent < 0) return out + "0." + std::string(static_cast<std::size_t>(-exponent - 1), '0') + digits;
  const auto point = static_cast<std::size_t>(exponent) + 1;
  if (digits.size() <= point) return out + digits + std::string(point - digits.size(), '0') + ".0";
  return out + digits.substr(0, point) + "." + digits.substr(point);
}

std::string repr_grouped(double value) { return group_number(repr(value)); }

std::string int_grouped(double value) {
  if (!std::isfinite(value)) throw std::overflow_error("cannot convert float to integer");
  const double whole = std::trunc(value);
  return group_number(printf_fixed(whole == 0 ? 0.0 : whole, 0));
}

std::string fixed(double value, int digits, bool grouped) {
  if (std::isnan(value)) return "nan";
  if (std::isinf(value)) return value < 0 ? "-inf" : "inf";
  const std::string text = printf_fixed(value, digits);
  return grouped ? group_number(text) : text;
}

std::string general(double value) {
  char buffer[32];
  std::snprintf(buffer, sizeof buffer, "%g", value);
  return buffer;
}

double round(double value, int digits) {
  if (!std::isfinite(value) || value == 0) return value;
  if (digits > 323) return value;
  if (digits < -308) return std::copysign(0.0, value);
  if (digits < 0) {
    // Exact decimal rounding at a power of ten; glibc's printf is exact.
    char buffer[400];
    std::snprintf(buffer, sizeof buffer, "%.0f", std::fabs(value));
    const double scale = std::pow(10.0, -digits);
    return std::copysign(std::nearbyint(std::fabs(value) / scale) * scale, value);
  }
  return *parse_float(printf_fixed(value, digits));
}

double round(double value) { return std::nearbyint(value); }

double sum(std::span<const double> values) {
  // CPython's `cs_add`, from an exact integer zero.
  double total = 0;
  double carry = 0;
  for (const double x : values) {
    const double next = total + x;
    carry += std::fabs(total) >= std::fabs(x) ? (total - next) + x : (x - next) + total;
    total = next;
  }
  return carry != 0 && std::isfinite(carry) ? total + carry : total;
}

std::string lower(std::string_view text) {
  std::string out(text);
  for (std::size_t i = 0; i < out.size(); ++i) {
    const auto c = static_cast<unsigned char>(out[i]);
    if (c >= 'A' && c <= 'Z') {
      out[i] = static_cast<char>(c + 32);
    } else if (c == 0xC3 && i + 1 < out.size()) {
      const auto next = static_cast<unsigned char>(out[i + 1]);
      if (next >= 0x80 && next <= 0x9E && next != 0x97) out[i + 1] = static_cast<char>(next + 0x20);
      ++i;
    }
  }
  return out;
}

std::string utf8_replace(std::string_view bytes) {
  std::string out;
  for (std::size_t i = 0; i < bytes.size();) {
    const auto at = [&](std::size_t k) { return static_cast<unsigned char>(bytes[k]); };
    const unsigned char lead = at(i);
    if (lead < 0x80) {
      out += bytes[i++];
      continue;
    }
    int more = lead >= 0xC2 && lead <= 0xDF ? 1 : (lead & 0xF0) == 0xE0 ? 2 : lead >= 0xF0 && lead <= 0xF4 ? 3 : 0;
    unsigned char low = 0x80, high = 0xBF;
    if (lead == 0xE0) low = 0xA0;
    if (lead == 0xED) high = 0x9F;
    if (lead == 0xF0) low = 0x90;
    if (lead == 0xF4) high = 0x8F;
    std::size_t end = i + 1;
    bool whole = more > 0;
    for (; more > 0; --more, ++end) {
      if (end >= bytes.size() || at(end) < low || at(end) > high) {
        whole = false;
        break;
      }
      low = 0x80;
      high = 0xBF;
    }
    if (whole) out.append(bytes.substr(i, end - i)); else out += "\xEF\xBF\xBD";
    i = end;
  }
  return out;
}

std::string replace_all(std::string_view text, std::string_view from, std::string_view to) {
  std::string out;
  std::size_t at = 0;
  for (;;) {
    const std::size_t hit = text.find(from, at);
    if (hit == std::string_view::npos) break;
    out.append(text.substr(at, hit - at)).append(to);
    at = hit + from.size();
  }
  return out.append(text.substr(at));
}

Random::Random(std::uint64_t seed) {
  // `init_by_array` over the seed's 32-bit limbs, which is what CPython does
  // for an integer seed however small.
  std::vector<std::uint32_t> key{static_cast<std::uint32_t>(seed)};
  if (seed >> 32) key.push_back(static_cast<std::uint32_t>(seed >> 32));
  auto& mt = state_;
  mt[0] = 19650218u;
  for (std::uint32_t i = 1; i < 624; ++i) mt[i] = 1812433253u * (mt[i - 1] ^ (mt[i - 1] >> 30)) + i;
  std::uint32_t i = 1, j = 0;
  for (std::size_t k = std::max<std::size_t>(624, key.size()); k; --k) {
    mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1664525u)) + key[j] + j;
    if (++i >= 624) { mt[0] = mt[623]; i = 1; }
    if (++j >= key.size()) j = 0;
  }
  for (std::size_t k = 623; k; --k) {
    mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1566083941u)) - i;
    if (++i >= 624) { mt[0] = mt[623]; i = 1; }
  }
  mt[0] = 0x80000000u;
  mt[624] = 624;
}

std::uint32_t Random::next() {
  auto& mt = state_;
  if (mt[624] >= 624) {
    for (std::size_t k = 0; k < 624; ++k) {
      const std::uint32_t y = (mt[k] & 0x80000000u) | (mt[(k + 1) % 624] & 0x7fffffffu);
      mt[k] = mt[(k + 397) % 624] ^ (y >> 1) ^ ((y & 1u) ? 0x9908b0dfu : 0u);
    }
    mt[624] = 0;
  }
  std::uint32_t y = mt[mt[624]++];
  y ^= y >> 11;
  y ^= (y << 7) & 0x9d2c5680u;
  y ^= (y << 15) & 0xefc60000u;
  return y ^ (y >> 18);
}

std::uint64_t Random::getrandbits(int bits) {
  if (bits <= 0) return 0;
  if (bits <= 32) return next() >> (32 - bits);
  const std::uint64_t low = next();
  return low | (static_cast<std::uint64_t>(next() >> (64 - bits)) << 32);
}

std::uint64_t Random::randbelow(std::uint64_t n) {
  if (n == 0) throw std::invalid_argument("randbelow(0)");
  const int bits = std::bit_width(n);
  std::uint64_t r = getrandbits(bits);
  while (r >= n) r = getrandbits(bits);
  return r;
}

double Random::random() {
  const std::uint32_t a = next() >> 5, b = next() >> 6;
  return (a * 67108864.0 + b) * (1.0 / 9007199254740992.0);
}

namespace {
// The control, format, separator and private-use characters. Python also escapes
// code points Unicode has not assigned; those are printed as they are here.
constexpr std::uint32_t kUnprintable[][2] = {
    {0x80, 0xA0},       {0xAD, 0xAD},       {0x600, 0x605},     {0x61C, 0x61C},     {0x6DD, 0x6DD},     {0x70F, 0x70F},
    {0x890, 0x891},     {0x8E2, 0x8E2},     {0x1680, 0x1680},   {0x180E, 0x180E},   {0x2000, 0x200F},   {0x2028, 0x202F},
    {0x205F, 0x2064},   {0x2066, 0x206F},   {0x3000, 0x3000},   {0xD800, 0xF8FF},   {0xFEFF, 0xFEFF},   {0xFFF9, 0xFFFB},
    {0x110BD, 0x110BD}, {0x110CD, 0x110CD}, {0x13430, 0x1343F}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0001, 0xE0001},
    {0xE0020, 0xE007F}, {0xF0000, 0xFFFFD}, {0x100000, 0x10FFFD}};
}  // namespace

std::size_t length(std::string_view text) {
  return static_cast<std::size_t>(std::ranges::count_if(text, [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}
std::string ljust(std::string text, std::size_t width) {
  const std::size_t held = length(text);
  return held < width ? std::move(text) + std::string(width - held, ' ') : text;
}
std::string rjust(std::string text, std::size_t width) {
  const std::size_t held = length(text);
  return held < width ? std::string(width - held, ' ') + text : text;
}

std::string repr(std::string_view text) {
  static constexpr char kHex[] = "0123456789abcdef";
  const char quote = text.contains('\'') && !text.contains('"') ? '"' : '\'';
  std::string out(1, quote);
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (c == static_cast<unsigned char>(quote) || c == '\\') out += '\\', out += text[i];
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if (c < 0x20 || c == 0x7f) out += "\\x", out += kHex[c >> 4], out += kHex[c & 15];
    else if (c < 0xC0) out += text[i];
    else {
      // A sequence: whole, or escaped where Python calls the character unprintable.
      const std::size_t size = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
      std::uint32_t point = c & (0xFFu >> (size + 1));
      for (std::size_t k = 1; k < size && i + k < text.size(); ++k) point = point << 6 | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
      if (std::ranges::any_of(kUnprintable, [&](const auto& range) { return range[0] <= point && point <= range[1]; })) {
        const int digits = point <= 0xFF ? 2 : point <= 0xFFFF ? 4 : 8;
        out += digits == 2 ? "\\x" : digits == 4 ? "\\u" : "\\U";
        for (int shift = 4 * (digits - 1); shift >= 0; shift -= 4) out += kHex[point >> shift & 15];
      } else {
        out += text.substr(i, size);
      }
      i += size - 1;
    }
  }
  return out += quote;
}

}  // namespace chunksim::py
