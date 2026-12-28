import compression;
import zx;

using namespace zx;

namespace noz = compression::noz;

constexpr u16 LENGTHS[] = {0,   1,   2,   3,   7,   8,   15, 16,  31,
                           32,  33,  63,  64,  65,  95,  96, 127, 128,
                           129, 192, 255, 256, 320, 384, 512};
constexpr u8 N_LENGTHS = (u8)(sizeof(LENGTHS) / sizeof(LENGTHS[0]));
constexpr u8 N_PATTERNS = 6;

struct UserContext {
    u8 m_input[512];
    u8 m_compressed[1024];
    u8 m_output[512];
    u8 m_mode;
    u8 m_len_idx;
    u8 m_out_len_idx;
    u8 m_pattern;
    u8 m_seed;
};

static void make_input(void *usr_ctx, fuzz::Input *input) {
    UserContext *ctx = (UserContext *)usr_ctx;
    ctx->m_mode = input->next(3);
    ctx->m_len_idx = input->next(N_LENGTHS);
    ctx->m_out_len_idx = input->next(N_LENGTHS);
    ctx->m_pattern = input->next(N_PATTERNS);
    ctx->m_seed = input->next(16);
}

static u8 pattern_byte(u8 pattern, u8 seed, u64 i) {
    switch (pattern) {
    case 0: {
        return 0;
    }
    case 1: {
        return seed;
    }
    case 2: {
        return (u8)((u32)i + 1__wbu);
    }
    case 3: {
        return (u8)(((u32)seed + 1__wbu) * ((u32)i + 3__wbu) * 37__wbu);
    }
    case 4: {
        return ((i % 4) == 0) ? (u8)(seed + 1__wbu) : (u8)0;
    }
    case 5: {
        return ((i & 1) == 0) ? (u8)0xff : (u8)0;
    }
    default: {
        panic();
    }
    }
}

static void fill_pattern(u8 *dst, u64 len, u8 pattern, u8 seed) {
    for (u64 i = 0; i < len; i++) {
        dst[i] = pattern_byte(pattern, seed, i);
    }
}

static void check_untouched(u8 const *buf, u64 len, u64 start, u8 fill) {
    for (u64 i = start; i < len; i++) {
        assert(buf[i] == fill);
    }
}

static void test_roundtrip(UserContext *ctx, u64 len) {
    fill_pattern(ctx->m_input, len, ctx->m_pattern, ctx->m_seed);

    u64 bound = U64_MAX;
    assert(noz::CompressBoundStatus::Ok ==
           noz::compress_bound(nullptr, len, &bound));
    assert(bound <= sizeof(ctx->m_compressed));

    u64 n_written = U64_MAX;
    noz::CompressStatus const compress_status = noz::compress(
        nullptr, Slice<u8>::init_unsafe(ctx->m_input, len),
        SliceMut<u8>::init_unsafe(ctx->m_compressed, bound), &n_written);
    assert(compress_status == noz::CompressStatus::Ok);
    assert(n_written <= bound);

    for (u64 i = 0; i < sizeof(ctx->m_output); i++) {
        ctx->m_output[i] = 0x5a;
    }
    u64 n_read = U64_MAX;
    noz::DecompressStatus const decompress_status = noz::decompress(
        nullptr, Slice<u8>::init_unsafe(ctx->m_compressed, n_written),
        SliceMut<u8>::init_unsafe(ctx->m_output, len), &n_read);
    assert(decompress_status == noz::DecompressStatus::Ok);
    assert(n_read == n_written);
    assert(Slice<u8>::init_unsafe(ctx->m_input, len)
               .memcmp_unsafe(Slice<u8>::init_unsafe(ctx->m_output, len)) == 0);
    check_untouched(ctx->m_output, sizeof(ctx->m_output), len, 0x5a);
}

static void test_output_too_short(UserContext *ctx, u64 len) {
    u64 bound = U64_MAX;
    assert(noz::CompressBoundStatus::Ok ==
           noz::compress_bound(nullptr, len, &bound));
    if (bound == 0) {
        u64 n_written = 1;
        assert(noz::CompressStatus::Ok ==
               noz::compress(nullptr, Slice<u8>::init_unsafe(ctx->m_input, len),
                             SliceMut<u8>::init_unsafe(ctx->m_compressed, 0),
                             &n_written));
        assert(n_written == 0);
        return;
    }
    for (u64 i = 0; i < sizeof(ctx->m_compressed); i++) {
        ctx->m_compressed[i] = 0xa5;
    }
    u64 n_written = U64_MAX;
    assert(
        noz::CompressStatus::OutputTooShort ==
        noz::compress(nullptr, Slice<u8>::init_unsafe(ctx->m_input, len),
                      SliceMut<u8>::init_unsafe(ctx->m_compressed, bound - 1),
                      &n_written));
    check_untouched(ctx->m_compressed, sizeof(ctx->m_compressed), 0, 0xa5);
}

static void test_raw_decompress(UserContext *ctx, u64 in_len, u64 out_len) {
    fill_pattern(ctx->m_compressed, in_len, ctx->m_pattern, ctx->m_seed);
    for (u64 i = 0; i < sizeof(ctx->m_output); i++) {
        ctx->m_output[i] = 0x3c;
    }

    u64 n_read = U64_MAX;
    noz::DecompressStatus const status = noz::decompress(
        nullptr, Slice<u8>::init_unsafe(ctx->m_compressed, in_len),
        SliceMut<u8>::init_unsafe(ctx->m_output, out_len), &n_read);
    assert(status == noz::DecompressStatus::Ok ||
           status == noz::DecompressStatus::InputTooShort);
    if (status == noz::DecompressStatus::Ok) {
        assert(n_read <= in_len);
        if (out_len == 0) {
            assert(n_read == 0);
        }
    }
    check_untouched(ctx->m_output, sizeof(ctx->m_output), out_len, 0x3c);
}

static void run_target(void *usr_ctx) {
    UserContext *ctx = (UserContext *)usr_ctx;
    u64 const len = LENGTHS[ctx->m_len_idx];
    switch (ctx->m_mode) {
    case 0: {
        test_roundtrip(ctx, len);
        break;
    }
    case 1: {
        test_output_too_short(ctx, len);
        break;
    }
    case 2: {
        test_raw_decompress(ctx, len, LENGTHS[ctx->m_out_len_idx]);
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
