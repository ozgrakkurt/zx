// Ported from Zig's std.hash.Murmur2_64.hashUint64WithSeed:
// https://codeberg.org/ziglang/zig/src/branch/master/lib/std/hash/murmur.zig
//
// Original code is licensed under MIT. See LICENSE in the repository root.

export module zx:murmur2_64;
import :def;

export namespace zx {

namespace murmur2_64 {

inline u64 hash_uint64_with_seed(u64 v, u64 seed) {
    constexpr u64 M = 0xc6a4a7935bd1e995;
    constexpr u64 LEN = 8;

    u64 h1 = seed ^ (LEN * M);
    u64 k1 = v * M;
    k1 ^= k1 >> 47;
    k1 *= M;
    h1 ^= k1;
    h1 *= M;
    h1 ^= h1 >> 47;
    h1 *= M;
    h1 ^= h1 >> 47;
    return h1;
}

} // namespace murmur2_64

} // namespace zx
