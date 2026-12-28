import zx;

using namespace zx;

// `!` is included so the target string below is reachable.
constexpr char CHARS[] =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ01!";
constexpr u8 N_CHARS = (u8)(sizeof(CHARS) - 1);
constexpr u64 INPUT_LEN = 4;

struct UserContext {
    u8 m_bytes[INPUT_LEN];
    Slice<u8> m_input;
};

static void make_dummy_input(void *usr_ctx, fuzz::Input *input) {
    UserContext *ctx = (UserContext *)usr_ctx;
    for (u64 i = 0; i < INPUT_LEN; i++) {
        u8 const ch_idx = mod_unsafe_u8(input->next(), N_CHARS);
        ctx->m_bytes[i] = (u8)CHARS[ch_idx];
    }
    ctx->m_input = Slice<u8>::init_unsafe(ctx->m_bytes, INPUT_LEN);
}

static void run_dummy_target(void *usr_ctx) {
    UserContext *ctx = (UserContext *)usr_ctx;
    CString const bad = CString::init_unsafe("bad!");
    assert(ctx->m_input.memcmp_unsafe(bad.as_slice()) != 0);
}

i32_c main(i32_c argc, i8_c **argv, i8_c **envp) {
    UserContext dummy = {
        .m_bytes = {},
        .m_input = Slice<u8>::init_dangling(),
    };
    fuzz::Params const params = {
        .argc = argc,
        .argv = argv,
        .envp = envp,
        .usr_ctx = &dummy,
        .make_input = make_dummy_input,
        .target = run_dummy_target,
    };
    fuzz::entry(params);
    return 1;
}
