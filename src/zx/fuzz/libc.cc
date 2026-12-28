import zx;

using namespace zx;

constexpr u8 LENGTHS[] = {0,  1,  2,  3,  7,  8,  15,  16,  31,  32,  33, 47,
                          48, 63, 64, 65, 95, 96, 127, 128, 129, 192, 255};
constexpr u8 N_LENGTHS = (u8)(sizeof(LENGTHS) / sizeof(LENGTHS[0]));
constexpr u8 BYTE_VALUES[] = {0,    1,    2,    0x55, 0x7f,
                              0x80, 0xaa, 0xfe, 0xff, 0x0f};
constexpr u8 N_BYTE_VALUES = (u8)(sizeof(BYTE_VALUES) / sizeof(BYTE_VALUES[0]));

struct UserContext {
    alignas(32) u8 m_buf_a[512];
    alignas(32) u8 m_buf_b[512];
    alignas(32) u8 m_str_buf[512];
    u8 m_op;
    u8 m_length_idx;
    u8 m_offset_a;
    u8 m_offset_b;
    u8 m_byte;
    u8 m_seed;
    u8 m_diff_mode;
    u8 m_diff_sel;
};

static u8 pattern(u8 seed, u64 i) {
    return (u8)((u32)seed * 37__wbu + (u32)i * 29__wbu + 11__wbu);
}

static void make_input(void *usr_ctx, fuzz::Input *input) {
    UserContext *ctx = (UserContext *)usr_ctx;
    ctx->m_op = input->next(4);
    ctx->m_length_idx = input->next(N_LENGTHS);
    ctx->m_offset_a = input->next(32);
    ctx->m_offset_b = input->next(32);
    ctx->m_byte = BYTE_VALUES[input->next(N_BYTE_VALUES)];
    ctx->m_seed = input->next(16);
    ctx->m_diff_mode = input->next(2);
    ctx->m_diff_sel = input->next(255);
}

static void test_memcpy(UserContext *ctx, u64 len) {
    u64 const a_off = ctx->m_offset_a;
    u64 const b_off = ctx->m_offset_b;
    assert(a_off + len <= sizeof(ctx->m_buf_a));
    assert(b_off + len <= sizeof(ctx->m_buf_b));

    for (u64 i = 0; i < sizeof(ctx->m_buf_b); i++) {
        ctx->m_buf_b[i] = (u8)(i * 7 + 3);
    }
    for (u64 i = 0; i < len; i++) {
        ctx->m_buf_a[a_off + i] = pattern(ctx->m_seed, i);
    }

    void *const dest = &ctx->m_buf_b[b_off];
    assert(zx::memcpy(dest, &ctx->m_buf_a[a_off], len) == dest);

    for (u64 i = 0; i < len; i++) {
        assert(ctx->m_buf_b[b_off + i] == pattern(ctx->m_seed, i));
        assert(ctx->m_buf_a[a_off + i] == pattern(ctx->m_seed, i));
    }
    for (u64 i = 0; i < b_off; i++) {
        assert(ctx->m_buf_b[i] == (u8)(i * 7 + 3));
    }
    for (u64 i = b_off + len; i < sizeof(ctx->m_buf_b); i++) {
        assert(ctx->m_buf_b[i] == (u8)(i * 7 + 3));
    }
}

static void test_memset(UserContext *ctx, u64 len) {
    u64 const off = ctx->m_offset_a;
    assert(off + len <= sizeof(ctx->m_buf_a));

    for (u64 i = 0; i < sizeof(ctx->m_buf_a); i++) {
        ctx->m_buf_a[i] = (u8)(i * 11 + 5);
    }

    void *const dest = &ctx->m_buf_a[off];
    assert(zx::memset(dest, ctx->m_byte, len) == dest);

    for (u64 i = 0; i < len; i++) {
        assert(ctx->m_buf_a[off + i] == ctx->m_byte);
    }
    for (u64 i = 0; i < off; i++) {
        assert(ctx->m_buf_a[i] == (u8)(i * 11 + 5));
    }
    for (u64 i = off + len; i < sizeof(ctx->m_buf_a); i++) {
        assert(ctx->m_buf_a[i] == (u8)(i * 11 + 5));
    }
}

static void test_memcmp(UserContext *ctx, u64 len) {
    u64 const a_off = ctx->m_offset_a;
    u64 const b_off = ctx->m_offset_b;
    assert(a_off + len <= sizeof(ctx->m_buf_a));
    assert(b_off + len <= sizeof(ctx->m_buf_b));

    for (u64 i = 0; i < sizeof(ctx->m_buf_a); i++) {
        ctx->m_buf_a[i] = (u8)(i * 13 + 7);
    }
    for (u64 i = 0; i < sizeof(ctx->m_buf_b); i++) {
        ctx->m_buf_b[i] = (u8)(i * 17 + 9);
    }
    for (u64 i = 0; i < len; i++) {
        u8 const v = pattern(ctx->m_seed, i);
        ctx->m_buf_a[a_off + i] = v;
        ctx->m_buf_b[b_off + i] = v;
    }

    bool differs = false;
    u64 diff_at = 0;
    u8 left_byte = 0;
    u8 right_byte = 0;
    if (ctx->m_diff_mode != 0 && len > 0) {
        differs = true;
        diff_at = (u64)ctx->m_diff_sel % len;
        right_byte = ctx->m_buf_b[b_off + diff_at];
        left_byte = (u8)(right_byte ^ 0xff);
        ctx->m_buf_a[a_off + diff_at] = left_byte;
    } else if (len > 0) {
        diff_at = len;
    }

    i32 const got = zx::memcmp(&ctx->m_buf_a[a_off], &ctx->m_buf_b[b_off], len);
    if (!differs) {
        assert(got == 0);
    } else if (left_byte > right_byte) {
        assert(got > 0);
    } else {
        assert(got < 0);
    }

    // memcmp must not modify either input.
    for (u64 i = 0; i < len; i++) {
        u8 expected_a = pattern(ctx->m_seed, i);
        if (differs && i == diff_at) {
            expected_a = left_byte;
        }
        assert(ctx->m_buf_a[a_off + i] == expected_a);
        assert(ctx->m_buf_b[b_off + i] == pattern(ctx->m_seed, i));
    }
}

static void test_strlen(UserContext *ctx, u64 len) {
    u64 const off = ctx->m_offset_a;
    assert(off + len + 1 <= sizeof(ctx->m_str_buf));

    for (u64 i = 0; i < sizeof(ctx->m_str_buf); i++) {
        ctx->m_str_buf[i] = (u8)(i * 3 + 7);
    }
    for (u64 i = 0; i < len; i++) {
        u8 v = (u8)(ctx->m_seed + (u8)(i * 5 + 1));
        if (v == 0) {
            v = 1;
        }
        ctx->m_str_buf[off + i] = v;
    }
    ctx->m_str_buf[off + len] = 0;

    u8 before[512];
    __builtin_memcpy(before, ctx->m_str_buf, sizeof(before));

    u64 const got = zx::strlen((char const *)&ctx->m_str_buf[off]);
    assert(got == len);
    for (u64 i = 0; i < sizeof(ctx->m_str_buf); i++) {
        assert(ctx->m_str_buf[i] == before[i]);
    }
}

static void run_target(void *usr_ctx) {
    UserContext *ctx = (UserContext *)usr_ctx;
    u64 const len = LENGTHS[ctx->m_length_idx];
    switch (ctx->m_op) {
    case 0: {
        test_memcpy(ctx, len);
        break;
    }
    case 1: {
        test_memset(ctx, len);
        break;
    }
    case 2: {
        test_memcmp(ctx, len);
        break;
    }
    case 3: {
        test_strlen(ctx, len);
        break;
    }
    default: {
        panic();
    }
    }
}

i32_c main(i32_c argc, i8_c **argv, i8_c **envp) {
    UserContext ctx = {};
    fuzz::Params const params = {
        .argc = argc,
        .argv = argv,
        .envp = envp,
        .usr_ctx = &ctx,
        .make_input = make_input,
        .target = run_target,
    };
    fuzz::entry(params);
    return 1;
}
