import zx;

using namespace zx;

constexpr u64 ARENA_SIZE = 2048;
constexpr u64 MAX_OPS = 12;
constexpr u64 MAX_KEYS = 16;

constexpr u32 CAPACITIES[] = {0, 1, 4, 8, 16};
constexpr u8 N_CAPACITIES = (u8)(sizeof(CAPACITIES) / sizeof(CAPACITIES[0]));

struct KeyVal {
    u64 key;
    u64 val;
};

static bool key_eq(void const *ctx, KeyVal const *a, KeyVal const *b) {
    (void)ctx;
    return a->key == b->key;
}

using HTable = Hashtable<KeyVal, void const *, key_eq>;

struct Op {
    u8 m_kind;
    u8 m_key;
    u8 m_val;
};

struct UserContext {
    u8 m_arena[ARENA_SIZE];
    u32 m_capacity;
    u8 m_n_ops;
    Op m_ops[MAX_OPS];
};

static void make_input(void *usr_ctx, fuzz::Input *input) {
    UserContext *ctx = (UserContext *)usr_ctx;
    ctx->m_capacity = CAPACITIES[input->next(N_CAPACITIES)];
    ctx->m_n_ops = (u8)(input->next((u8)MAX_OPS) + 1);
    for (u64 i = 0; i < ctx->m_n_ops; i++) {
        ctx->m_ops[i] = Op{
            .m_kind = input->next(4),
            .m_key = input->next((u8)MAX_KEYS),
            .m_val = input->next(16),
        };
    }
}

static u64 hash_key(u64 key) { return murmur2_64::hash_u64_with_seed(key, 0); }

static void run_target(void *usr_ctx) {
    UserContext *ctx = (UserContext *)usr_ctx;
    Alloc alloc = Alloc::init(
        SliceMut<u8>::init_unsafe(ctx->m_arena, sizeof(ctx->m_arena)));

    HTable table;
    assert(HashtableInitStatus::Ok ==
           HTable::init(nullptr, &alloc, ctx->m_capacity, &table));
    assert(table.capacity_left() == ctx->m_capacity);

    bool present[MAX_KEYS] = {};
    u64 values[MAX_KEYS] = {};
    u32 n_entries = 0;

    for (u64 i = 0; i < ctx->m_n_ops; i++) {
        Op const *op = &ctx->m_ops[i];
        u64 const key = op->m_key;
        u64 const hash = hash_key(key);
        KeyVal probe = {
            .key = key,
            .val = op->m_val,
        };
        switch (op->m_kind) {
        case 0: {
            HashtableInsertStatus const status =
                table.insert(hash, &probe, nullptr);
            if (present[key]) {
                assert(status == HashtableInsertStatus::ModifiedExistingEntry);
                values[key] = probe.val;
            } else if (n_entries < ctx->m_capacity) {
                assert(status == HashtableInsertStatus::CreatedNewEntry);
                present[key] = true;
                values[key] = probe.val;
                n_entries = add_unsafe_u32(n_entries, 1);
            } else {
                assert(status == HashtableInsertStatus::OutOfCapacity);
            }
            assert(table.capacity_left() == ctx->m_capacity - n_entries);
            break;
        }
        case 1: {
            KeyVal const *found = nullptr;
            HashtableGetStatus const status =
                table.get(hash, &probe, nullptr, &found);
            if (present[key]) {
                assert(status == HashtableGetStatus::Found);
                assert(found != nullptr);
                assert(found->key == key);
                assert(found->val == values[key]);
            } else {
                assert(status == HashtableGetStatus::NotFound);
                assert(found == nullptr);
            }
            break;
        }
        case 2: {
            KeyVal const *found = nullptr;
            HashtableGetOrInsertStatus const status =
                table.get_or_insert(hash, &probe, nullptr, &found);
            if (present[key]) {
                assert(status ==
                       HashtableGetOrInsertStatus::FoundExistingEntry);
                assert(found != nullptr);
                assert(found->key == key);
                assert(found->val == values[key]);
            } else if (n_entries < ctx->m_capacity) {
                assert(status == HashtableGetOrInsertStatus::CreatedNewEntry);
                assert(found != nullptr);
                assert(found->key == key);
                assert(found->val == probe.val);
                present[key] = true;
                values[key] = probe.val;
                n_entries = add_unsafe_u32(n_entries, 1);
            } else {
                assert(status == HashtableGetOrInsertStatus::OutOfCapacity);
                assert(found == nullptr);
            }
            assert(table.capacity_left() == ctx->m_capacity - n_entries);
            break;
        }
        case 3: {
            table.reset();
            __builtin_memset(present, 0, sizeof(present));
            __builtin_memset(values, 0, sizeof(values));
            n_entries = 0;
            assert(table.capacity_left() == ctx->m_capacity);
            for (u64 k = 0; k < MAX_KEYS; k++) {
                KeyVal const query = {
                    .key = k,
                    .val = 0,
                };
                KeyVal const *found = nullptr;
                assert(HashtableGetStatus::NotFound ==
                       table.get(hash_key(k), &query, nullptr, &found));
                assert(found == nullptr);
            }
            break;
        }
        default: {
            panic();
        }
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
