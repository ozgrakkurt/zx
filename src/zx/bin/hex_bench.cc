// Benchmark for zx::hex::encode.
//
// Reports input bytes per second; the encoded output is twice that. Each point
// re-encodes the same buffers, so the sizes below cover L1 (1KiB/8KiB), L2
// (64KiB) and memory-resident (1MiB/16MiB) input. The alignment sweep runs on
// the smallest sizes where the encoder is not memory bound.
//
//   zxbs --opt-level=2 --no-dev-mode run zx:hex_bench

import zx;

using namespace zx;

namespace {

constexpr u64 KIB = 1024;
constexpr u64 MIB = 1024 * KIB;
constexpr u64 MAX_INPUT = 16 * MIB;
constexpr u64 SLACK = 64;

constexpr u64 TARGET_BYTES = 512 * MIB;
constexpr u64 MAX_ITERS = 1 << 20;

struct SizeCase {
    u64 m_bytes;
    char const *m_name;
};

struct AlignCase {
    u64 m_in;
    u64 m_out;
};

constexpr SizeCase SIZE_CASES[] = {
    {1 * KIB, "1KiB"},         {1 * KIB + 1, "1KiB+1"},
    {1 * KIB + 31, "1KiB+31"}, {8 * KIB, "8KiB"},
    {8 * KIB + 1, "8KiB+1"},   {64 * KIB, "64KiB"},
    {64 * KIB + 1, "64KiB+1"}, {1 * MIB, "1MiB"},
    {1 * MIB + 1, "1MiB+1"},   {16 * MIB, "16MiB"},
};

constexpr u64 N_SIZE_CASES = sizeof(SIZE_CASES) / sizeof(SIZE_CASES[0]);

constexpr SizeCase ALIGN_SIZE_CASES[] = {
    {1 * KIB, "1KiB"},
    {8 * KIB, "8KiB"},
};

constexpr u64 N_ALIGN_SIZE_CASES =
    sizeof(ALIGN_SIZE_CASES) / sizeof(ALIGN_SIZE_CASES[0]);

constexpr AlignCase ALIGN_CASES[] = {
    {0, 0}, {1, 0}, {0, 1}, {1, 1}, {32, 0}, {0, 32},
};

constexpr u64 N_ALIGN_CASES = sizeof(ALIGN_CASES) / sizeof(ALIGN_CASES[0]);

void print_bytes(Backtrace *err_bt, Slice<u8> bytes) {
    u64 offset = 0;
    while (offset < bytes.len()) {
        u64 n_written = 0;
        assert_with_trace(
            sys::WriteStatus::Ok ==
                sys::write(err_bt, sys::STDOUT, bytes.ptr() + offset,
                           sub_unsafe_u64(bytes.len(), offset), &n_written),
            err_bt);
        assert_with_trace(n_written > 0, err_bt);
        offset = add_unsafe_u64(offset, n_written);
    }
}

void print_line(Backtrace *err_bt, Fmt *fmt) {
    print_bytes(err_bt, fmt->written());
    fmt->reset();
}

void push_spaces(Fmt *fmt, u64 count, bool *fail) {
    constexpr char SPACES[] = "                                ";
    constexpr u64 N_SPACES = sizeof(SPACES) - 1;

    while (count > 0) {
        u64 const n = min_u64(count, N_SPACES);
        fmt->push_str(Slice<u8>::init_unsafe((u8 const *)SPACES, n), fail);
        count = sub_unsafe_u64(count, n);
    }
}

void push_padded_str(Fmt *fmt, char const *str, u64 width, bool *fail) {
    u64 const len = __builtin_strlen(str);
    fmt->push_cstr_unsafe(str, fail);
    if (width > len) {
        push_spaces(fmt, sub_unsafe_u64(width, len), fail);
    }
}

void push_padded_u64(Fmt *fmt, u64 val, u64 width, bool *fail) {
    Fmt probe = *fmt;
    bool probe_fail = false;
    probe.push_u64(val, &probe_fail);
    u64 const digits = probe.written().len();

    if (width > digits) {
        push_spaces(fmt, sub_unsafe_u64(width, digits), fail);
    }
    fmt->push_u64(val, fail);
}

// Pushes a fixed point number with two fractional digits.
void push_padded_fixed2(Fmt *fmt, u64 val_x100, u64 width, bool *fail) {
    Fmt probe = *fmt;
    bool probe_fail = false;
    probe.push_u64(val_x100 / 100, &probe_fail);
    u64 const digits = add_unsafe_u64(probe.written().len(), 3);

    if (width > digits) {
        push_spaces(fmt, sub_unsafe_u64(width, digits), fail);
    }
    fmt->push_u64(val_x100 / 100, fail);
    fmt->push_char((u8)'.', fail);

    u64 const frac = val_x100 % 100;
    if (frac < 10) {
        fmt->push_char((u8)'0', fail);
    }
    fmt->push_u64(frac, fail);
}

void push_header(Backtrace *err_bt, Fmt *fmt) {
    bool fail = false;
    push_padded_str(fmt, "size", 8, &fail);
    fmt->push_char(' ', &fail);
    push_padded_str(fmt, "in", 3, &fail);
    fmt->push_char(' ', &fail);
    push_padded_str(fmt, "out", 4, &fail);
    fmt->push_char(' ', &fail);
    push_padded_str(fmt, "iters", 9, &fail);
    fmt->push_char(' ', &fail);
    push_padded_str(fmt, "input GB/s", 11, &fail);
    fmt->push_char(' ', &fail);
    push_padded_str(fmt, "output GB/s", 12, &fail);
    fmt->push_cstr_unsafe("\n", &fail);
    assert_with_trace(!fail, err_bt);
    print_line(err_bt, fmt);
}

u64 gbps_x100(u64 bytes, u64 nanos) {
    if (nanos == 0) {
        return 0;
    }
    return mul_unsafe_u64(bytes, 100) / nanos;
}

u64 iteration_count(u64 len) {
    u64 iters = TARGET_BYTES / len;
    if (iters == 0) {
        iters = 1;
    }
    return min_u64(iters, MAX_ITERS);
}

// Encodes the same input into the same output `iters` times and returns the
// elapsed nanoseconds.
u64 measure(Backtrace *err_bt, Timer *timer, Slice<u8> in, SliceMut<u8> out,
            u64 iters) {
    (void)timer->lap();

    hex::EncodeStatus status = hex::EncodeStatus::Ok;
    for (u64 i = 0; i < iters; i++) {
        u64 offset = 0;
        status = hex::encode(err_bt, in, out, &offset);
    }

    u64 const ns = timer->lap();
    assert_with_trace(status == hex::EncodeStatus::Ok, err_bt);
    return ns;
}

void reference_encode(Slice<u8> in, SliceMut<u8> out) {
    u8 const *digits = (u8 const *)"0123456789abcdef";
    for (u64 i = 0; i < in.len(); i++) {
        u8 const byte = in.ptr()[i];
        out.ptr()[mul_unsafe_u64(i, 2)] = digits[byte >> 4];
        out.ptr()[add_unsafe_u64(mul_unsafe_u64(i, 2), 1)] = digits[byte & 0xf];
    }
}

void verify(Backtrace *err_bt, Slice<u8> in, SliceMut<u8> out,
            SliceMut<u8> scratch) {
    u64 offset = 0;
    assert_with_trace(
        hex::EncodeStatus::Ok == hex::encode(err_bt, in, out, &offset), err_bt);
    assert(offset == mul_unsafe_u64(in.len(), 2));

    SliceMut<u8> expected = scratch.slice_unsafe(0, offset);
    reference_encode(in, expected);
    assert(expected.as_const().memcmp_unsafe(
               out.slice_unsafe(0, offset).as_const()) == 0);
}

// Decodes the same text into the same output `iters` times and returns the
// elapsed nanoseconds.
u64 measure_decode(Backtrace *err_bt, Timer *timer, Slice<u8> in,
                   SliceMut<u8> out, u64 iters) {
    (void)timer->lap();

    hex::DecodeStatus status = hex::DecodeStatus::Ok;
    for (u64 i = 0; i < iters; i++) {
        u64 offset = 0;
        status = hex::decode(err_bt, in, out, &offset);
    }

    u64 const ns = timer->lap();
    assert_with_trace(status == hex::DecodeStatus::Ok, err_bt);
    return ns;
}

void verify_decode(Backtrace *err_bt, Slice<u8> text, Slice<u8> expected,
                   SliceMut<u8> out) {
    u64 offset = 0;
    assert_with_trace(hex::DecodeStatus::Ok ==
                          hex::decode(err_bt, text, out, &offset),
                      err_bt);
    assert(offset == expected.len());
    assert(out.slice_unsafe(0, expected.len())
               .as_const()
               .memcmp_unsafe(expected) == 0);
}

} // namespace

int main(void) {
    Backtrace err_bt = Backtrace::init();
    Backtrace *const err_btp = &err_bt;

    TimeInfo time_info;
    assert_with_trace(TimeInfo::InitStatus::Ok ==
                          TimeInfo::init(err_btp, &time_info),
                      err_btp);
    Timer timer = Timer::init(time_info);

    u8 *input_mem = nullptr;
    u8 *output_mem = nullptr;
    u8 *scratch_mem = nullptr;
    u8 *text_mem = nullptr;
    u8 *decoded_mem = nullptr;

    u64 const input_len = MAX_INPUT + SLACK;
    u64 const output_len = mul_unsafe_u64(MAX_INPUT, 2) + SLACK;
    u64 const scratch_len = mul_unsafe_u64(MAX_INPUT, 2) + SLACK;

    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_btp, nullptr, input_len,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &input_mem),
                      err_btp);
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_btp, nullptr, output_len,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &output_mem),
                      err_btp);
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_btp, nullptr, scratch_len,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &scratch_mem),
                      err_btp);

    u64 const text_len = mul_unsafe_u64(MAX_INPUT, 2) + SLACK;
    u64 const decoded_len = MAX_INPUT + SLACK;

    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_btp, nullptr, text_len,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &text_mem),
                      err_btp);
    assert_with_trace(sys::MMapStatus::Ok ==
                          sys::mmap(err_btp, nullptr, decoded_len,
                                    sys::PROT_READ | sys::PROT_WRITE,
                                    sys::MAP_PRIVATE | sys::MAP_ANONYMOUS, -1,
                                    0, &decoded_mem),
                      err_btp);

    SliceMut<u8> input = SliceMut<u8>::init_unsafe(input_mem, input_len);
    SliceMut<u8> output = SliceMut<u8>::init_unsafe(output_mem, output_len);
    SliceMut<u8> scratch = SliceMut<u8>::init_unsafe(scratch_mem, scratch_len);
    SliceMut<u8> text = SliceMut<u8>::init_unsafe(text_mem, text_len);
    SliceMut<u8> decoded = SliceMut<u8>::init_unsafe(decoded_mem, decoded_len);

    Xoshiro256 rand = Xoshiro256::init(0x68657862);
    rand.fill(input);

    // The decode benchmark consumes the hex form of the whole input arena.
    u64 arena_text_len = 0;
    assert_with_trace(
        hex::EncodeStatus::Ok ==
            hex::encode(err_btp, input.slice_unsafe(0, MAX_INPUT).as_const(),
                        text, &arena_text_len),
        err_btp);
    assert(arena_text_len == mul_unsafe_u64(MAX_INPUT, 2));

    u8 line_buf[256];

    {
        Fmt fmt =
            Fmt::init(SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
        bool fail = false;
        fmt.push_cstr_unsafe("hex encode benchmark, ", &fail);
        fmt.push_u64(MAX_INPUT, &fail);
        fmt.push_cstr_unsafe(" byte input arena\n", &fail);
        assert_with_trace(!fail, err_btp);
        print_line(err_btp, &fmt);
    }

    for (u64 s = 0; s < N_SIZE_CASES; s++) {
        SizeCase const size_case = SIZE_CASES[s];
        u64 const len = size_case.m_bytes;

        Slice<u8> const in = input.slice_unsafe(0, len).as_const();
        SliceMut<u8> const out = output.slice_unsafe(0, mul_unsafe_u64(len, 2));

        verify(err_btp, in, out, scratch);

        u64 const iters = iteration_count(len);
        u64 const ns = measure(err_btp, &timer, in, out, iters);
        u64 const bytes = mul_unsafe_u64(len, iters);

        if (s == 0) {
            Fmt fmt = Fmt::init(
                SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
            push_header(err_btp, &fmt);
        }

        Fmt fmt =
            Fmt::init(SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
        bool fail = false;
        push_padded_str(&fmt, size_case.m_name, 8, &fail);
        fmt.push_char(' ', &fail);
        push_padded_u64(&fmt, 0, 3, &fail);
        fmt.push_char(' ', &fail);
        push_padded_u64(&fmt, 0, 4, &fail);
        fmt.push_char(' ', &fail);
        push_padded_u64(&fmt, iters, 9, &fail);
        fmt.push_char(' ', &fail);
        push_padded_fixed2(&fmt, gbps_x100(bytes, ns), 11, &fail);
        fmt.push_char(' ', &fail);
        push_padded_fixed2(&fmt, gbps_x100(mul_unsafe_u64(bytes, 2), ns), 12,
                           &fail);
        fmt.push_cstr_unsafe("\n", &fail);
        assert_with_trace(!fail, err_btp);
        print_line(err_btp, &fmt);
    }

    for (u64 s = 0; s < N_ALIGN_SIZE_CASES; s++) {
        SizeCase const size_case = ALIGN_SIZE_CASES[s];
        u64 const len = size_case.m_bytes;

        for (u64 a = 0; a < N_ALIGN_CASES; a++) {
            AlignCase const align_case = ALIGN_CASES[a];

            Slice<u8> const in =
                input.slice_unsafe(align_case.m_in, len).as_const();
            SliceMut<u8> const out =
                output.slice_unsafe(align_case.m_out, mul_unsafe_u64(len, 2));

            verify(err_btp, in, out, scratch);

            u64 const iters = iteration_count(len);
            u64 const ns = measure(err_btp, &timer, in, out, iters);
            u64 const bytes = mul_unsafe_u64(len, iters);

            if (a == 0) {
                Fmt fmt = Fmt::init(
                    SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
                push_header(err_btp, &fmt);
            }

            Fmt fmt = Fmt::init(
                SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
            bool fail = false;
            push_padded_str(&fmt, size_case.m_name, 8, &fail);
            fmt.push_char(' ', &fail);
            push_padded_u64(&fmt, align_case.m_in, 3, &fail);
            fmt.push_char(' ', &fail);
            push_padded_u64(&fmt, align_case.m_out, 4, &fail);
            fmt.push_char(' ', &fail);
            push_padded_u64(&fmt, iters, 9, &fail);
            fmt.push_char(' ', &fail);
            push_padded_fixed2(&fmt, gbps_x100(bytes, ns), 11, &fail);
            fmt.push_char(' ', &fail);
            push_padded_fixed2(&fmt, gbps_x100(mul_unsafe_u64(bytes, 2), ns),
                               12, &fail);
            fmt.push_cstr_unsafe("\n", &fail);
            assert_with_trace(!fail, err_btp);
            print_line(err_btp, &fmt);
        }
    }

    {
        Fmt fmt =
            Fmt::init(SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
        bool fail = false;
        fmt.push_cstr_unsafe("decode, hot cache\n", &fail);
        assert_with_trace(!fail, err_btp);
        print_line(err_btp, &fmt);
    }

    for (u64 s = 0; s < N_SIZE_CASES; s++) {
        SizeCase const size_case = SIZE_CASES[s];
        u64 const len = size_case.m_bytes;

        Slice<u8> const expected = input.slice_unsafe(0, len).as_const();
        Slice<u8> const hex_text =
            text.slice_unsafe(0, mul_unsafe_u64(len, 2)).as_const();
        SliceMut<u8> const out = decoded.slice_unsafe(0, len);

        verify_decode(err_btp, hex_text, expected, out);

        u64 const iters = iteration_count(len);
        u64 const ns = measure_decode(err_btp, &timer, hex_text, out, iters);
        u64 const bytes = mul_unsafe_u64(len, iters);

        if (s == 0) {
            Fmt fmt = Fmt::init(
                SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
            push_header(err_btp, &fmt);
        }

        Fmt fmt =
            Fmt::init(SliceMut<u8>::init_unsafe(line_buf, sizeof(line_buf)));
        bool fail = false;
        push_padded_str(&fmt, size_case.m_name, 8, &fail);
        fmt.push_char(' ', &fail);
        push_padded_u64(&fmt, 0, 3, &fail);
        fmt.push_char(' ', &fail);
        push_padded_u64(&fmt, 0, 4, &fail);
        fmt.push_char(' ', &fail);
        push_padded_u64(&fmt, iters, 9, &fail);
        fmt.push_char(' ', &fail);
        push_padded_fixed2(&fmt, gbps_x100(mul_unsafe_u64(bytes, 2), ns), 11,
                           &fail);
        fmt.push_char(' ', &fail);
        push_padded_fixed2(&fmt, gbps_x100(bytes, ns), 12, &fail);
        fmt.push_cstr_unsafe("\n", &fail);
        assert_with_trace(!fail, err_btp);
        print_line(err_btp, &fmt);
    }

    return 0;
}
