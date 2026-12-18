export module zx:vec;
import :def;

export namespace zx {

using v128_u8 = u8_c __attribute__((vector_size(16)));
using v128_u16 = u16_c __attribute__((vector_size(16)));
using v128_u32 = u32_c __attribute__((vector_size(16)));
using v128_u64 = u64_c __attribute__((vector_size(16)));
using v128_i8 = i8_c __attribute__((vector_size(16)));
using v128_i16 = i16_c __attribute__((vector_size(16)));
using v128_i32 = i32_c __attribute__((vector_size(16)));
using v128_i64 = i64_c __attribute__((vector_size(16)));
using v128_f32 = f32 __attribute__((vector_size(16)));
using v128_f64 = f64 __attribute__((vector_size(16)));

using v256_u8 = u8_c __attribute__((vector_size(32)));
using v256_u16 = u16_c __attribute__((vector_size(32)));
using v256_u32 = u32_c __attribute__((vector_size(32)));
using v256_u64 = u64_c __attribute__((vector_size(32)));
using v256_i8 = i8_c __attribute__((vector_size(32)));
using v256_i16 = i16_c __attribute__((vector_size(32)));
using v256_i32 = i32_c __attribute__((vector_size(32)));
using v256_i64 = i64_c __attribute__((vector_size(32)));
using v256_f32 = f32 __attribute__((vector_size(32)));
using v256_f64 = f64 __attribute__((vector_size(32)));

using v512_u8 = u8_c __attribute__((vector_size(64)));
using v512_u16 = u16_c __attribute__((vector_size(64)));
using v512_u32 = u32_c __attribute__((vector_size(64)));
using v512_u64 = u64_c __attribute__((vector_size(64)));
using v512_i8 = i8_c __attribute__((vector_size(64)));
using v512_i16 = i16_c __attribute__((vector_size(64)));
using v512_i32 = i32_c __attribute__((vector_size(64)));
using v512_i64 = i64_c __attribute__((vector_size(64)));
using v512_f32 = f32 __attribute__((vector_size(64)));
using v512_f64 = f64 __attribute__((vector_size(64)));

} // namespace zx
