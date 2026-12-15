import zx;

using namespace zx;

static Slice<u8> cstr_(char const *str) {
    return CString::init_unsafe(str).as_slice();
}

static void test_u64_ok(Backtrace *err_bt, char const *str, u64 expected) {
    u64 out = U64_MAX;
    assert_with_trace(parse_int::Status::Ok ==
                          parse_int::parse_u64(err_bt, cstr_(str), &out),
                      err_bt);
    assert(out == expected);
}

static void test_u64_err(Backtrace *err_bt, char const *str,
                         parse_int::Status expected) {
    u64 out = 0;
    assert(expected == parse_int::parse_u64(err_bt, cstr_(str), &out));
}

static void test_i64_ok(Backtrace *err_bt, char const *str, i64 expected) {
    i64 out = I64_MAX;
    assert_with_trace(parse_int::Status::Ok ==
                          parse_int::parse_i64(err_bt, cstr_(str), &out),
                      err_bt);
    assert(out == expected);
}

static void test_i64_err(Backtrace *err_bt, char const *str,
                         parse_int::Status expected) {
    i64 out = 0;
    assert(expected == parse_int::parse_i64(err_bt, cstr_(str), &out));
}

static void test_u64(Backtrace *err_bt) {
    test_u64_ok(err_bt, "0", 0);
    test_u64_ok(err_bt, "1", 1);
    test_u64_ok(err_bt, "42", 42);
    test_u64_ok(err_bt, "18446744073709551615", U64_MAX);

    test_u64_err(err_bt, "", parse_int::Status::Empty);
    test_u64_err(err_bt, "00", parse_int::Status::ZeroPrefix);
    test_u64_err(err_bt, "01", parse_int::Status::ZeroPrefix);
    test_u64_err(err_bt, "000000000000000000000000000000000000000123",
                 parse_int::Status::ZeroPrefix);
    test_u64_err(err_bt, "0a", parse_int::Status::ZeroPrefix);
    test_u64_err(err_bt, "a", parse_int::Status::InvalidDigit);
    test_u64_err(err_bt, "1a", parse_int::Status::InvalidDigit);
    test_u64_err(err_bt, " 1", parse_int::Status::InvalidDigit);
    test_u64_err(err_bt, "1 ", parse_int::Status::InvalidDigit);
    test_u64_err(err_bt, "-1", parse_int::Status::InvalidDigit);
    test_u64_err(err_bt, "+1", parse_int::Status::InvalidDigit);
    test_u64_err(err_bt, "18446744073709551616",
                 parse_int::Status::IntegerOverflow);
    test_u64_err(err_bt, "99999999999999999999",
                 parse_int::Status::IntegerOverflow);
}

static void test_i64(Backtrace *err_bt) {
    test_i64_ok(err_bt, "0", 0);
    test_i64_ok(err_bt, "1", 1);
    test_i64_ok(err_bt, "+1", 1);
    test_i64_ok(err_bt, "-1", -1);
    test_i64_ok(err_bt, "-0", 0);
    test_i64_ok(err_bt, "9223372036854775807", I64_MAX);
    test_i64_ok(err_bt, "-9223372036854775808", I64_MIN);
    test_i64_ok(err_bt, "+9223372036854775807", I64_MAX);

    test_i64_err(err_bt, "", parse_int::Status::Empty);
    test_i64_err(err_bt, "-", parse_int::Status::InvalidDigit);
    test_i64_err(err_bt, "+", parse_int::Status::InvalidDigit);
    test_i64_err(err_bt, "00", parse_int::Status::ZeroPrefix);
    test_i64_err(err_bt, "00042", parse_int::Status::ZeroPrefix);
    test_i64_err(err_bt, "-00042", parse_int::Status::ZeroPrefix);
    test_i64_err(err_bt, "-00", parse_int::Status::ZeroPrefix);
    test_i64_err(err_bt, "+01", parse_int::Status::ZeroPrefix);
    test_i64_err(err_bt, "a", parse_int::Status::InvalidDigit);
    test_i64_err(err_bt, "-a", parse_int::Status::InvalidDigit);
    test_i64_err(err_bt, "1-", parse_int::Status::InvalidDigit);
    test_i64_err(err_bt, "--1", parse_int::Status::InvalidDigit);
    test_i64_err(err_bt, "9223372036854775808",
                 parse_int::Status::IntegerOverflow);
    test_i64_err(err_bt, "-9223372036854775809",
                 parse_int::Status::IntegerOverflow);
    test_i64_err(err_bt, "18446744073709551615",
                 parse_int::Status::IntegerOverflow);
    test_i64_err(err_bt, "-18446744073709551616",
                 parse_int::Status::IntegerOverflow);
}

static void test_nullptr(Backtrace *err_bt) {
    assert(parse_int::Status::Nullptr ==
           parse_int::parse_u64(err_bt, cstr_("1"), nullptr));
    assert(parse_int::Status::Nullptr ==
           parse_int::parse_i64(err_bt, cstr_("1"), nullptr));
}

int main(void) {
    Backtrace err_bt = Backtrace::init();

    test_u64(&err_bt);
    test_i64(&err_bt);
    test_nullptr(&err_bt);

    return 0;
}
