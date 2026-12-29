// Ported from Zig's std.hash.Murmur2_64.hashUint64WithSeed:
// https://codeberg.org/ziglang/zig/src/branch/master/lib/std/hash/murmur.zig
//
// The original code is licensed under the MIT License (Expat):
//
// Copyright (c) Zig contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

export module zx:murmur2_64;
import :def;

export namespace zx {

namespace murmur2_64 {

inline u64 hash_u64_with_seed(u64 v, u64 seed) {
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
