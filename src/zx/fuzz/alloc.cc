import zx;

using namespace zx;

constexpr u64 ARENA_SIZE = 2048;
constexpr u64 MAX_OPS = 8;
constexpr u64 MAX_TRACKED = 16;

constexpr u8 SIZES[] = {0, 1, 2, 3, 4, 7, 8, 15, 16, 31, 32, 63, 64, 128, 255};
constexpr u8 N_SIZES = (u8)(sizeof(SIZES) / sizeof(SIZES[0]));

constexpr u8 COUNTS[] = {0, 1, 2, 3, 4, 7, 8, 16, 32};
constexpr u8 N_COUNTS = (u8)(sizeof(COUNTS) / sizeof(COUNTS[0]));

struct Op {
    u8 m_kind;
    u8 m_size_idx;
    u8 m_align_sel;
    u8 m_count_idx;
    u8 m_val;
    u8 m_offset_sel;
};

struct UserContext {
    u8 m_arena[ARENA_SIZE];
    u8 m_n_ops;
    Op m_ops[MAX_OPS];
};

static void make_input(void *usr_ctx, fuzz::Input *input) {
    UserContext *ctx = (UserContext *)usr_ctx;
    ctx->m_n_ops = (u8)(input->next((u8)MAX_OPS) + 1);
    for (u64 i = 0; i < ctx->m_n_ops; i++) {
        ctx->m_ops[i] = Op{
            .m_kind = input->next(7),
            .m_size_idx = input->next(N_SIZES),
            .m_align_sel = input->next(8),
            .m_count_idx = input->next(N_COUNTS),
            .m_val = input->next(16),
            .m_offset_sel = input->next(10),
        };
    }
}

struct Tracked {
    u8 *m_ptr;
    u64 m_len;
    u8 m_seed;
    bool m_active;
};

static void fill_pattern(u8 *ptr, u64 len, u8 seed) {
    for (u64 i = 0; i < len; i++) {
        ptr[i] = (u8)((u32)seed * 31__wbu + (u32)i * 17__wbu + 5__wbu);
    }
}

static void check_pattern(u8 const *ptr, u64 len, u8 seed) {
    for (u64 i = 0; i < len; i++) {
        assert(ptr[i] == (u8)((u32)seed * 31__wbu + (u32)i * 17__wbu + 5__wbu));
    }
}

static void track_alloc(Tracked *tracked, u64 *n_tracked, SliceMut<u8> slice,
                        u8 seed) {
    if (slice.len() == 0) {
        return;
    }
    assert(*n_tracked < MAX_TRACKED);
    fill_pattern(slice.ptr(), slice.len(), seed);
    tracked[*n_tracked] = Tracked{
        .m_ptr = slice.ptr(),
        .m_len = slice.len(),
        .m_seed = seed,
        .m_active = true,
    };
    *n_tracked = add_unsafe_u64(*n_tracked, 1);
}

static void verify_tracked(Tracked const *tracked, u64 n_tracked) {
    for (u64 i = 0; i < n_tracked; i++) {
        if (tracked[i].m_active) {
            check_pattern(tracked[i].m_ptr, tracked[i].m_len,
                          tracked[i].m_seed);
        }
    }
}

static void deactivate_after_offset(Tracked *tracked, u64 n_tracked, u8 *base,
                                    u64 new_offset) {
    u8 *const limit = base + new_offset;
    for (u64 i = 0; i < n_tracked; i++) {
        if (!tracked[i].m_active) {
            continue;
        }
        if (tracked[i].m_ptr + tracked[i].m_len > limit) {
            tracked[i].m_active = false;
        }
    }
}

static void deactivate_all(Tracked *tracked, u64 n_tracked) {
    for (u64 i = 0; i < n_tracked; i++) {
        tracked[i].m_active = false;
    }
}

static void check_ok_slice(SliceMut<u8> slice, u8 *base, u16 align) {
    assert(slice.ptr() != nullptr);
    assert(__builtin_is_aligned(slice.ptr(), align));
    assert(slice.ptr() >= base);
    assert(slice.ptr() + slice.len() <= base + ARENA_SIZE);
}

static void run_target(void *usr_ctx) {
    UserContext *ctx = (UserContext *)usr_ctx;
    u8 *const base = ctx->m_arena;
    Alloc alloc = Alloc::init(SliceMut<u8>::init_unsafe(base, ARENA_SIZE));

    Tracked tracked[MAX_TRACKED];
    __builtin_memset(tracked, 0, sizeof(tracked));
    u64 n_tracked = 0;

    for (u64 i = 0; i < ctx->m_n_ops; i++) {
        Op const *op = &ctx->m_ops[i];
        u64 const offset_before = alloc.offset();
        switch (op->m_kind) {
        case 0: {
            u64 const len = SIZES[op->m_size_idx];
            SliceMut<u8> out = SliceMut<u8>::init_dangling();
            AllocStatus const status = alloc.alloc<u8>(nullptr, len, &out);
            assert(status == AllocStatus::Ok ||
                   status == AllocStatus::OutOfMemory);
            if (status == AllocStatus::Ok) {
                assert(out.len() == len);
                if (len > 0) {
                    check_ok_slice(out, base, 1);
                }
                track_alloc(tracked, &n_tracked, out, op->m_val);
            } else {
                assert(alloc.offset() == offset_before);
            }
            break;
        }
        case 1: {
            u16 const align = (u16)(1__wbu << op->m_align_sel);
            u64 const count = COUNTS[op->m_count_idx];
            SliceMut<u64> out = SliceMut<u64>::init_dangling();
            AllocStatus const status =
                alloc.aligned_alloc<u64>(nullptr, align, count, &out);
            if (align < alignof(u64)) {
                assert(status == AllocStatus::InvalidAlign);
            } else {
                assert(status == AllocStatus::Ok ||
                       status == AllocStatus::OutOfMemory);
            }
            if (status == AllocStatus::Ok) {
                assert(out.len() == count);
                if (count > 0) {
                    check_ok_slice(out.cast_unsafe<u8>(), base, align);
                }
                track_alloc(tracked, &n_tracked, out.cast_unsafe<u8>(),
                            op->m_val);
            } else if (status == AllocStatus::OutOfMemory) {
                assert(alloc.offset() == offset_before);
            }
            break;
        }
        case 2: {
            u64 const len = SIZES[op->m_size_idx];
            SliceMut<u64> out = SliceMut<u64>::init_dangling();
            AllocStatus const status = alloc.alloc<u64>(nullptr, len, &out);
            assert(status == AllocStatus::Ok ||
                   status == AllocStatus::OutOfMemory);
            if (status == AllocStatus::Ok) {
                assert(out.len() == len);
                if (len > 0) {
                    check_ok_slice(out.cast_unsafe<u8>(), base,
                                   (u16)alignof(u64));
                }
                track_alloc(tracked, &n_tracked, out.cast_unsafe<u8>(),
                            op->m_val);
            } else {
                assert(alloc.offset() == offset_before);
            }
            break;
        }
        case 3: {
            u64 *ptr = nullptr;
            AllocStatus const status = alloc.create<u64>(nullptr, &ptr);
            assert(status == AllocStatus::Ok ||
                   status == AllocStatus::OutOfMemory);
            if (status == AllocStatus::Ok) {
                assert(ptr != nullptr);
                assert(__builtin_is_aligned(ptr, alignof(u64)));
                assert((u8 *)ptr >= base);
                assert((u8 *)ptr + sizeof(u64) <= base + ARENA_SIZE);
                track_alloc(tracked, &n_tracked,
                            SliceMut<u8>::init_unsafe((u8 *)ptr, sizeof(u64)),
                            op->m_val);
            } else {
                assert(alloc.offset() == offset_before);
            }
            break;
        }
        case 4: {
            u64 const len = SIZES[op->m_size_idx];
            u8 src[256];
            for (u64 j = 0; j < len; j++) {
                src[j] = (u8)((u32)op->m_val * 23__wbu + (u32)j * 7__wbu);
            }
            SliceMut<u8> out = SliceMut<u8>::init_dangling();
            AllocStatus const status = alloc.copy_from(
                nullptr, Slice<u8>::init_unsafe(src, len), &out);
            assert(status == AllocStatus::Ok ||
                   status == AllocStatus::OutOfMemory);
            if (status == AllocStatus::Ok) {
                assert(out.len() == len);
                if (len > 0) {
                    check_ok_slice(out, base, 1);
                    assert(out.as_const().memcmp_unsafe(
                               Slice<u8>::init_unsafe(src, len)) == 0);
                }
            } else {
                assert(alloc.offset() == offset_before);
            }
            break;
        }
        case 5: {
            u64 const new_offset =
                mul_unsafe_u64((u64)op->m_offset_sel, u64{256});
            AllocResizeStatus const status = alloc.resize(nullptr, new_offset);
            if (new_offset > ARENA_SIZE) {
                assert(status == AllocResizeStatus::OutOfBounds);
                assert(alloc.offset() == offset_before);
            } else {
                assert(status == AllocResizeStatus::Ok);
                assert(alloc.offset() == new_offset);
                deactivate_after_offset(tracked, n_tracked, base, new_offset);
            }
            break;
        }
        case 6: {
            alloc.reset();
            assert(alloc.offset() == 0);
            deactivate_all(tracked, n_tracked);
            n_tracked = 0;
            break;
        }
        default: {
            panic();
        }
        }
        verify_tracked(tracked, n_tracked);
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
