export module zx:def;

export namespace zx {

using u8_c = unsigned char;
static_assert(sizeof(u8_c) == 1);
static_assert(alignof(u8_c) == 1);

using u16_c = unsigned short;
static_assert(sizeof(u16_c) == 2);
static_assert(alignof(u16_c) == 2);

using u32_c = unsigned int;
static_assert(sizeof(u32_c) == 4);
static_assert(alignof(u32_c) == 4);

using u64_c = unsigned long;
static_assert(sizeof(u64_c) == 8);
static_assert(alignof(u64_c) == 8);

using i8_c = char;
static_assert(sizeof(i8_c) == 1);
static_assert(alignof(i8_c) == 1);

using i16_c = short;
static_assert(sizeof(i16_c) == 2);
static_assert(alignof(i16_c) == 2);

using i32_c = int;
static_assert(sizeof(i32_c) == 4);
static_assert(alignof(i32_c) == 4);

using i64_c = long;
static_assert(sizeof(i64_c) == 8);
static_assert(alignof(i64_c) == 8);

using u8 = unsigned _BitInt(8);
using u16 = unsigned _BitInt(16);
using u32 = unsigned _BitInt(32);
using u64 = unsigned _BitInt(64);
using u128 = unsigned _BitInt(128);
using u256 = unsigned _BitInt(256);
using i8 = _BitInt(8);
using i16 = _BitInt(16);
using i32 = _BitInt(32);
using i64 = _BitInt(64);
using i128 = _BitInt(128);
using i256 = _BitInt(256);

constexpr u8 U8_MAX = ~(u8){0};
constexpr u16 U16_MAX = ~(u16){0};
constexpr u32 U32_MAX = ~(u32){0};
constexpr u64 U64_MAX = ~(u64){0};
constexpr u128 U128_MAX = ~(u128){0};
constexpr u256 U256_MAX = ~(u256){0};

constexpr i8 I8_MAX = (i8)(U8_MAX >> 1);
constexpr i16 I16_MAX = (i16)(U16_MAX >> 1);
constexpr i32 I32_MAX = (i32)(U32_MAX >> 1);
constexpr i64 I64_MAX = (i64)(U64_MAX >> 1);
constexpr i128 I128_MAX = (i128)(U128_MAX >> 1);
constexpr i256 I256_MAX = (i256)(U256_MAX >> 1);
constexpr i8 I8_MIN = ~I8_MAX;
constexpr i16 I16_MIN = ~I16_MAX;
constexpr i32 I32_MIN = ~I32_MAX;
constexpr i64 I64_MIN = ~I64_MAX;
constexpr i128 I128_MIN = ~I128_MAX;
constexpr i256 I256_MIN = ~I256_MAX;

using f16 = _Float16;
static_assert(sizeof(f16) == 2);
static_assert(alignof(f16) == 2);

using f32 = float;
static_assert(sizeof(f32) == 4);
static_assert(alignof(f32) == 4);

using f64 = double;
static_assert(sizeof(f64) == 8);
static_assert(alignof(f64) == 8);

} // namespace zx
