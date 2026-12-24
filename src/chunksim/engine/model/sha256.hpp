// SHA-256, which every cache key and file stamp is made of.
//
// Written here rather than linked: it is the only thing wanted from a crypto
// library, and the export alone is 10MB a command, so where the processor has
// the instructions for it they are used.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace chunksim {

class Sha256 {
 public:
  void update(std::string_view bytes);
  std::string hexdigest();  // call once

 private:
  std::array<std::uint32_t, 8> state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::array<unsigned char, 64> tail_{};
  std::uint64_t length_ = 0;
};

std::string sha256(std::string_view bytes);

}  // namespace chunksim
