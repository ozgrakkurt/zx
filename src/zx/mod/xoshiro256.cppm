// this file implements Xoshiro256++ algorithm for random number generation.
//
// Ported from code at:
// https://xoshiro.di.unimi.it/xoshiro256plusplus.c
//
// Original License:
// Written in 2019 by David Blackman and Sebastiano Vigna (vigna@acm.org)
//
// To the extent possible under law, the author has dedicated all copyright
// and related and neighboring rights to this software to the public domain
// worldwide.
//
// Permission to use, copy, modify, and/or distribute this software for any
// purpose with or without fee is hereby granted.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR
// IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.

export module zx:xoshiro256;
import :def;
import :panic;
import :arith;
import :slice;
import :sys;
import :backtrace;

export namespace zx {

struct Xoshiro256 {
    u64 s[4];

    enum class [[nodiscard]] InitFromSysStatus : u8_c {
        Ok = 0,
        Nullptr,
        GetRandomErr,
        UnexpectedErr,
    };

    inline static InitFromSysStatus init_from_sys(Backtrace *_Nullable err_bt,
                                                  Xoshiro256 *out) {
        if (out == nullptr) [[unlikely]] {
            Backtrace::collect(err_bt);
            return InitFromSysStatus::Nullptr;
        }

        u64 seed = 0;
        u64 offset = 0;
        constexpr u64 SEED_SIZE = sizeof(seed);
        while (offset < SEED_SIZE) {
            u64 const remaining = sub_unsafe_u64(SEED_SIZE, offset);
            u64 n_read = 0;
            sys::GetRandomStatus const status = sys::getrandom(
                nullptr, (u8 *)&seed + offset, remaining, 0, &n_read);
            if (status == sys::GetRandomStatus::EIntr) [[unlikely]] {
                continue;
            }
            if (status != sys::GetRandomStatus::Ok) [[unlikely]] {
                Backtrace::collect(err_bt);
                return InitFromSysStatus::GetRandomErr;
            }
            if (n_read == 0 || n_read > remaining) [[unlikely]] {
                Backtrace::collect(err_bt);
                return InitFromSysStatus::UnexpectedErr;
            }
            offset = add_unsafe_u64(offset, n_read);
        }

        *out = Xoshiro256::init(seed);
        return InitFromSysStatus::Ok;
    }

    inline static Xoshiro256 init(u64 seed) {
        constexpr u64 PHI = 0x9e3779b97f4a7c15;

        u64 state = seed;
        Xoshiro256 rand;

        for (u8 i = 0; i < 4; i++) {
            state += PHI;
            u64 z = state;
            z = (z ^ (z >> 30)) * (u64){0xbf58476d1ce4e5b9};
            z = (z ^ (z >> 27)) * (u64){0x94d049bb133111eb};
            z = z ^ (z >> 31);
            rand.s[i] = z;
        }

#ifdef ZX_DEV
        {
            bool all_zero = true;
            for (u8 i = 0; i < 4; i++) {
                all_zero &= rand.s[i] == 0;
            }
            if (all_zero) {
                panic();
            }
        }
#endif

        return rand;
    }

    inline u64 next() {
        u64 const r =
            __builtin_rotateleft64(this->s[0] + this->s[3], 23) + this->s[0];
        u64 const t = this->s[1] << 17;

        this->s[2] ^= this->s[0];
        this->s[3] ^= this->s[1];
        this->s[1] ^= this->s[2];
        this->s[0] ^= this->s[3];

        this->s[2] ^= t;
        this->s[3] = __builtin_rotateleft64(this->s[3], 45);

        return r;
    }

    inline void fill(SliceMut<u8> out) {
        if (out.len() == 0) {
            return;
        }

        u64 const n_blocks = out.len() / sizeof(u64);

        for (u64 i = 0; i < n_blocks; i++) {
            u64 const offset = mul_unsafe_u64(i, sizeof(u64));
            out.write_unaligned_unsafe<u64>(offset, this->next());
        }

        u64 const blocks_end = sizeof(u64) * n_blocks;
        if (blocks_end < out.len()) {
            u64 const cp_size = sub_unsafe_u64(out.len(), blocks_end);
            u64 const next = this->next();
            Slice<u8> const ws =
                Slice<u8>::init_unsafe((u8 const *)&next, cp_size);
            SliceMut<u8> const os = out.slice_unsafe(blocks_end, cp_size);
            os.memcpy_from_unsafe(ws);
        }
    }

    template <typename T> inline T random() {
        T out;
        this->fill(SliceMut<u8>::init_from_ptr_unsafe(&out));
        return out;
    }
};

} // namespace zx
