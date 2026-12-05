import zx;

using namespace zx;

static constexpr u64 BUF_LEN = 64;

// Independent decimal parsers that use a different overflow check than the
// implementation under test.
static parse_int::Status ref_parse_u64(Slice<u8> input, u64 *out) {
    if (input.len() == 0) {
        return parse_int::Status::Empty;
    }

    u64 value = 0;
    for (u64 i = 0; i < input.len(); i++) {
        u8 const ch = input.read_unsafe(i);
        if (ch < (u8)'0' || ch > (u8)'9') {
            return parse_int::Status::InvalidDigit;
        }

        u64 const digit = (u64)(ch - (u8)'0');
        if (value > div_unsafe_u64(sub_unsafe_u64(U64_MAX, digit), 10)) {
            return parse_int::Status::IntegerOverflow;
        }
        value = add_unsafe_u64(mul_unsafe_u64(value, 10), digit);
    }

    *out = value;
    return parse_int::Status::Ok;
}

static parse_int::Status ref_parse_i64(Slice<u8> input, i64 *out) {
    if (input.len() == 0) {
        return parse_int::Status::Empty;
    }

    u64 offset = 0;
    u8 const first = input.read_unsafe(0);
    bool const negative = first == (u8)'-';
    if (negative || first == (u8)'+') {
        offset = 1;
        if (offset == input.len()) {
            return parse_int::Status::InvalidDigit;
        }
    }

    u64 const limit = negative ? (u64{1} << 63) : (u64)I64_MAX;
    u64 value = 0;
    for (u64 i = offset; i < input.len(); i++) {
        u8 const ch = input.read_unsafe(i);
        if (ch < (u8)'0' || ch > (u8)'9') {
            return parse_int::Status::InvalidDigit;
        }

        u64 const digit = (u64)(ch - (u8)'0');
        if (value > div_unsafe_u64(sub_unsafe_u64(limit, digit), 10)) {
            return parse_int::Status::IntegerOverflow;
        }
        value = add_unsafe_u64(mul_unsafe_u64(value, 10), digit);
    }

    if (negative) {
        *out = (value == (u64{1} << 63)) ? I64_MIN : -(i64)value;
    } else {
        *out = (i64)value;
    }
    return parse_int::Status::Ok;
}

static void fuzz_one(void *usr_ctx, FuzzInput *fuzz_input) {
    (void)usr_ctx;
    assert(fuzz_input != nullptr);

    u8 buf[BUF_LEN];
    SliceMut<u8> const mem = SliceMut<u8>::init_unsafe(buf, BUF_LEN);

    u64 const u = fuzz_input->next();
    Fmt u_fmt = Fmt::init(mem);
    bool u_fmt_overflow = false;
    u_fmt.push_u64(u, &u_fmt_overflow);
    assert(!u_fmt_overflow);

    u64 parsed_u = 0;
    assert(parse_int::Status::Ok ==
           parse_int::parse_u64(nullptr, u_fmt.written(), &parsed_u));
    assert(parsed_u == u);

    i64 const i = (i64)fuzz_input->next();
    Fmt i_fmt = Fmt::init(mem);
    bool i_fmt_overflow = false;
    i_fmt.push_i64(i, &i_fmt_overflow);
    assert(!i_fmt_overflow);

    i64 parsed_i = 0;
    assert(parse_int::Status::Ok ==
           parse_int::parse_i64(nullptr, i_fmt.written(), &parsed_i));
    assert(parsed_i == i);

    u64 const n_bytes = mod_unsafe_u64(fuzz_input->next(), BUF_LEN + 1);
    u64 n_filled = 0;
    while (n_filled < n_bytes) {
        u64 const bits = fuzz_input->next();
        for (u64 j = 0; j < 8 && n_filled < n_bytes; j++) {
            buf[n_filled] = (u8)(bits >> (8 * j));
            n_filled++;
        }
    }

    Slice<u8> const raw = Slice<u8>::init_unsafe(buf, n_bytes);

    u64 ref_u = 0;
    parse_int::Status const ref_u_status = ref_parse_u64(raw, &ref_u);
    u64 const untouched_u = 12345;
    u64 got_u = untouched_u;
    parse_int::Status const got_u_status =
        parse_int::parse_u64(nullptr, raw, &got_u);
    assert(got_u_status == ref_u_status);
    if (got_u_status == parse_int::Status::Ok) {
        assert(got_u == ref_u);
    } else {
        assert(got_u == untouched_u);
    }

    i64 ref_i = 0;
    parse_int::Status const ref_i_status = ref_parse_i64(raw, &ref_i);
    i64 const untouched_i = -12345;
    i64 got_i = untouched_i;
    parse_int::Status const got_i_status =
        parse_int::parse_i64(nullptr, raw, &got_i);
    assert(got_i_status == ref_i_status);
    if (got_i_status == parse_int::Status::Ok) {
        assert(got_i == ref_i);
    } else {
        assert(got_i == untouched_i);
    }
}

static Alloc make_alloc(Backtrace *err_bt, u64 size) {
    u8 *mem = nullptr;
    assert_with_trace(page_alloc::AllocStatus::Ok ==
                          page_alloc::alloc_4kb(err_bt, size, &mem),
                      err_bt);

    return Alloc::init(SliceMut<u8>::init_unsafe(mem, size));
}

int main(void) {
    Backtrace err_bt = Backtrace::init();

    Alloc alloc = make_alloc(&err_bt, FUZZ_MEM_CAP);
    fuzz(FuzzParams{
        .alloc = &alloc,
        .usr_ctx = nullptr,
        .fuzz_one = fuzz_one,
    });
    return 0;
}
