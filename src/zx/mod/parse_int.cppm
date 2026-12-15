export module zx:parse_int;
import :def;
import :arith;
import :slice;
import :backtrace;

export namespace zx {

namespace parse_int {

constexpr u64 DECIMAL_BASE = 10;
constexpr u8 DIGIT_ZERO = (u8)'0';
constexpr u8 DIGIT_NINE = (u8)'9';

enum class [[nodiscard]] Status : u8_c {
    Ok = 0,
    Nullptr,
    Empty,
    InvalidDigit,
    IntegerOverflow,
    ZeroPrefix,
};

// Parses a non-empty sequence of ASCII decimal digits. No sign or whitespace is
// accepted. Zero prefix isn't allowed e.g. "0123" NOT allowed.
inline Status parse_u64(Backtrace *_Nullable err_bt, Slice<u8> input,
                        u64 *out) {
    if (out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Nullptr;
    }

    if (input.len() == 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Empty;
    }

    if (input.len() > 1 && input.read_unsafe(0) == DIGIT_ZERO) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::ZeroPrefix;
    }

    u64 value = 0;
    for (u64 i = 0; i < input.len(); i++) {
        u8 const ch = input.read_unsafe(i);
        if (ch < DIGIT_ZERO || ch > DIGIT_NINE) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::InvalidDigit;
        }

        bool overflow = false;
        value = mul_u64(value, DECIMAL_BASE, &overflow);
        value = add_u64(value, (u64)(ch - DIGIT_ZERO), &overflow);
        if (overflow) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }
    }

    *out = value;
    return Status::Ok;
}

// Parses an optional '+' or '-' followed by a non-empty sequence of ASCII
// decimal digits. Zero prefix isn't allowed e.g. "0123"/"-0123" NOT allowed.
inline Status parse_i64(Backtrace *_Nullable err_bt, Slice<u8> input,
                        i64 *out) {
    if (out == nullptr) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Nullptr;
    }

    if (input.len() == 0) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::Empty;
    }

    u8 const first = input.read_unsafe(0);
    bool const negative = first == (u8)'-';
    bool const has_sign = negative || first == (u8)'+';
    u64 const digits_offset = has_sign ? 1 : 0;

    if (digits_offset == input.len()) [[unlikely]] {
        Backtrace::collect(err_bt);
        return Status::InvalidDigit;
    }

    u64 magnitude = 0;
    Status const digits_status = parse_u64(
        err_bt,
        input.slice_unsafe(digits_offset,
                           sub_unsafe_u64(input.len(), digits_offset)),
        &magnitude);
    if (digits_status != Status::Ok) [[unlikely]] {
        return digits_status;
    }

    // I64_MIN has no positive counterpart, so it is checked as a magnitude.
    constexpr u64 I64_MIN_MAGNITUDE = u64{1} << 63;
    if (negative) {
        if (magnitude > I64_MIN_MAGNITUDE) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }
        *out = (magnitude == I64_MIN_MAGNITUDE) ? I64_MIN : -(i64)magnitude;
    } else {
        if (magnitude > (u64)I64_MAX) [[unlikely]] {
            Backtrace::collect(err_bt);
            return Status::IntegerOverflow;
        }
        *out = (i64)magnitude;
    }

    return Status::Ok;
}

} // namespace parse_int

} // namespace zx
