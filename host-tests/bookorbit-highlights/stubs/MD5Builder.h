#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

class MD5Builder {
 public:
  void begin() { data.clear(); }
  void add(const uint8_t* bytes, size_t size) { data.append(reinterpret_cast<const char*>(bytes), size); }
  void calculate() {
    static constexpr int SHIFTS[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    const uint64_t bits = data.size() * 8;
    data += '\x80';
    while (data.size() % 64 != 56) data += '\0';
    data.append(reinterpret_cast<const char*>(&bits), 8);
    state = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    for (size_t block = 0; block < data.size(); block += 64) {
      uint32_t words[16];
      std::memcpy(words, data.data() + block, 64);
      auto [a, b, c, d] = state;
      for (int i = 0; i < 64; ++i) {
        const int round = i / 16;
        const uint32_t mixed = round == 0   ? (b & c) | (~b & d)
                               : round == 1 ? (d & b) | (~d & c)
                               : round == 2 ? b ^ c ^ d
                                            : c ^ (b | ~d);
        const int word = round == 0 ? i : round == 1 ? (5 * i + 1) % 16 : round == 2 ? (3 * i + 5) % 16 : 7 * i % 16;
        const auto constant = static_cast<uint32_t>(std::floor(std::fabs(std::sin(i + 1.0)) * 4294967296.0));
        const uint32_t sum = a + mixed + constant + words[word];
        a = d;
        d = c;
        c = b;
        b += std::rotl(sum, SHIFTS[round][i % 4]);
      }
      state[0] += a;
      state[1] += b;
      state[2] += c;
      state[3] += d;
    }
  }
  void getBytes(uint8_t* out) const { std::memcpy(out, state.data(), 16); }

 private:
  std::string data;
  std::array<uint32_t, 4> state{};
};
