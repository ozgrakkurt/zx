import zx;

using namespace zx;

namespace {

constexpr u64 PAGE = 4096;
constexpr u64 GUARDED_CAP = 8192;
constexpr u64 GUARDED_TOTAL = GUARDED_CAP + 2 * PAGE;

struct Buf {
    u8 *ptr;
    u64 len;
};

// Allocates `GUARDED_CAP` usable bytes with a PROT_NONE page on each side. Any
// read or write past the usable range faults instead of touching a neighbour.
static Buf make_guarded(Backtrace *err_bt) {
    u8 *base = nullptr;
    assert_with_trace(page_alloc::AllocStatus::Ok ==
                          page_alloc::alloc_4kb(err_bt, GUARDED_TOTAL, &base),
                      err_bt);
    assert(base != nullptr);

    assert_with_trace(sys::MProtectStatus::Ok ==
                          sys::mprotect(err_bt, base, PAGE, sys::PROT_NONE),
                      err_bt);
    assert_with_trace(sys::MProtectStatus::Ok ==
                          sys::mprotect(err_bt, &base[GUARDED_TOTAL - PAGE],
                                        PAGE, sys::PROT_NONE),
                      err_bt);

    return Buf{.ptr = &base[PAGE], .len = GUARDED_CAP};
}

static u8 nonzero_byte(u64 i) { return (u8)((i % 255) + 1); }

static void fill_nonzero(u8 *ptr, u64 len) {
    for (u64 i = 0; i < len; i++) {
        ptr[i] = nonzero_byte(i);
    }
}

static void test_lengths(Backtrace *err_bt) {
    constexpr u64 BUF_LEN = 192;
    u8 buf[BUF_LEN];
    fill_nonzero(buf, BUF_LEN);

    constexpr u64 STR_LENS[] = {0, 1, 2, 15, 31, 32, 33, 63, 64, 65};
    constexpr u64 MAX_LENS[] = {0,  1,  2,  15, 16, 31,  32,
                                33, 63, 64, 65, 96, 127, 192};

    for (u64 off = 0; off < 40; off++) {
        for (u64 s = 0; s < sizeof(STR_LENS) / sizeof(STR_LENS[0]); s++) {
            u64 const str_len = STR_LENS[s];
            u64 const nul_pos = add_unsafe_u64(off, str_len);
            if (nul_pos >= BUF_LEN) {
                continue;
            }

            buf[nul_pos] = 0;
            for (u64 m = 0; m < sizeof(MAX_LENS) / sizeof(MAX_LENS[0]); m++) {
                u64 const max_len = MAX_LENS[m];
                if (max_len > sub_unsafe_u64(BUF_LEN, off)) {
                    continue;
                }

                u64 got = 12345;
                if (max_len > str_len) {
                    assert_with_trace(
                        CheckedStrlenStatus::Ok ==
                            checked_strlen(err_bt, &buf[off], max_len, &got),
                        err_bt);
                    assert(got == str_len);
                } else {
                    assert_with_trace(
                        CheckedStrlenStatus::NotFound ==
                            checked_strlen(err_bt, &buf[off], max_len, &got),
                        err_bt);
                    assert(got == U64_MAX);
                }
            }
            buf[nul_pos] = nonzero_byte(nul_pos);
        }
    }
}

static void test_nulls(Backtrace *err_bt) {
    u8 const buf[1] = {0};
    u64 len = 42;

    assert_with_trace(CheckedStrlenStatus::Nullptr ==
                          checked_strlen(err_bt, nullptr, 1, &len),
                      err_bt);
    assert(len == 42);
    assert_with_trace(CheckedStrlenStatus::Nullptr ==
                          checked_strlen(err_bt, buf, 1, nullptr),
                      err_bt);
    assert_with_trace(CheckedStrlenStatus::Nullptr ==
                          checked_strlen(err_bt, nullptr, 0, nullptr),
                      err_bt);
    assert_with_trace(CheckedStrlenStatus::Nullptr ==
                          checked_strlen(err_bt, nullptr, 0, &len),
                      err_bt);
    assert(len == 42);
}

static void test_guarded(Backtrace *err_bt) {
    Buf const b = make_guarded(err_bt);
    assert(b.len == GUARDED_CAP);
    fill_nonzero(b.ptr, b.len);

    // End the readable range exactly at the trailing guard page. The function
    // must never load past `max_len`, including with the masked head load.
    for (u64 off = 0; off < 64; off++) {
        u64 const max_len = sub_unsafe_u64(b.len, off);
        u8 const *const str = &b.ptr[off];

        b.ptr[b.len - 1] = 0;
        u64 got = 12345;
        assert_with_trace(CheckedStrlenStatus::Ok ==
                              checked_strlen(err_bt, str, max_len, &got),
                          err_bt);
        assert(got == sub_unsafe_u64(max_len, 1));
        b.ptr[b.len - 1] = nonzero_byte(b.len - 1);

        got = 12345;
        assert_with_trace(CheckedStrlenStatus::NotFound ==
                              checked_strlen(err_bt, str, max_len, &got),
                          err_bt);
        assert(got == U64_MAX);
    }

    constexpr u64 MAX_LENS[] = {1,  2,  15, 16,  17,  31,   32,         33,
                                63, 64, 65, 127, 128, 1024, GUARDED_CAP};
    for (u64 m = 0; m < sizeof(MAX_LENS) / sizeof(MAX_LENS[0]); m++) {
        u64 const max_len = MAX_LENS[m];
        u8 const *const str = &b.ptr[sub_unsafe_u64(b.len, max_len)];

        b.ptr[b.len - 1] = 0;
        u64 got = 12345;
        assert_with_trace(CheckedStrlenStatus::Ok ==
                              checked_strlen(err_bt, str, max_len, &got),
                          err_bt);
        assert(got == sub_unsafe_u64(max_len, 1));
        b.ptr[b.len - 1] = nonzero_byte(b.len - 1);

        got = 12345;
        assert_with_trace(CheckedStrlenStatus::NotFound ==
                              checked_strlen(err_bt, str, max_len, &got),
                          err_bt);
        assert(got == U64_MAX);
    }

    // The byte before the string is in the leading guard page; a zero right at
    // the start must be detected without reading backwards.
    b.ptr[0] = 0;
    u64 got = 12345;
    assert_with_trace(CheckedStrlenStatus::Ok ==
                          checked_strlen(err_bt, b.ptr, b.len, &got),
                      err_bt);
    assert(got == 0);
}

} // namespace

int main() {
    Backtrace err_bt = Backtrace::init();

    test_lengths(&err_bt);
    test_nulls(&err_bt);
    test_guarded(&err_bt);

    return 0;
}
