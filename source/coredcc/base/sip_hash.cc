#include "coredcc/base/sip_hash.h"

#include <bit>

namespace coredcc {

namespace {

struct SipState {
  uint64_t v0, v1, v2, v3;

  void round()
  {
    v0 += v1;
    v1 = std::rotl(v1, 13) ^ v0;
    v0 = std::rotl(v0, 32);
    v2 += v3;
    v3 = std::rotl(v3, 16) ^ v2;
    v0 += v3;
    v3 = std::rotl(v3, 21) ^ v0;
    v2 += v1;
    v1 = std::rotl(v1, 17) ^ v2;
    v2 = std::rotl(v2, 32);
  }
  void rounds(int n)
  {
    for (int i = 0; i < n; i++) {
      round();
    }
  }
  void word(uint64_t m)
  {
    v3 ^= m;
    rounds(2);
    v0 ^= m;
  }
  uint64_t fold() const
  {
    return v0 ^ v1 ^ v2 ^ v3;
  }
};

uint64_t littleEndian(const uint8_t *p, size_t n)
{
  uint64_t v = 0;
  for (size_t i = 0; i < n; i++) {
    v |= uint64_t(p[i]) << (8 * i);
  }
  return v;
}

} // namespace

Hash128 sipHash128(const LocalId &key, std::span<const uint8_t> bytes)
{
  SipState s{key.lo ^ 0x736f6d6570736575ull,
             key.hi ^ 0x646f72616e646f6dull ^ 0xee,
             key.lo ^ 0x6c7967656e657261ull,
             key.hi ^ 0x7465646279746573ull};
  const size_t n = bytes.size();
  const size_t whole = n & ~size_t(7);
  for (size_t i = 0; i < whole; i += 8) {
    s.word(littleEndian(bytes.data() + i, 8));
  }
  s.word((uint64_t(n) << 56) | littleEndian(bytes.data() + whole, n - whole));
  s.v2 ^= 0xee;
  s.rounds(4);
  Hash128 h;
  h.lo = s.fold();
  s.v1 ^= 0xdd;
  s.rounds(4);
  h.hi = s.fold();
  return h;
}

} // namespace coredcc
