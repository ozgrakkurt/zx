import zx;
using namespace zx;

// Known-answer vectors generated with the Zig reference implementation:
// https://codeberg.org/ziglang/zig/src/branch/master/lib/std/hash/murmur.zig
struct Vec {
    u64 v;
    u64 seed;
    u64 expected;
};

static void known_answer() {
    constexpr Vec vectors[] = {
        {0x0000000000000000__wbu, 0x0000000000000000__wbu,
         0x7208f7fa198a2d81__wbu},
        {0x0000000000000001__wbu, 0x0000000000000000__wbu,
         0x8fbb8d815c9e092e__wbu},
        {0xc6a4a7935bd1e995__wbu, 0x0000000000000000__wbu,
         0x48f2c4d10058e8a9__wbu},
        {0xffffffffffffffff__wbu, 0x0000000000000000__wbu,
         0x3a8e59c4e2c576dd__wbu},
        {0x0123456789abcdef__wbu, 0x0000000000000000__wbu,
         0x109ea7ea977741fd__wbu},
        {0x0000000000000000__wbu, 0x0000000000000001__wbu,
         0x59c974a13cd2ddb9__wbu},
        {0x0000000000000001__wbu, 0x0000000000000001__wbu,
         0x50f43b0c308fb6c2__wbu},
        {0xffffffffffffffff__wbu, 0xffffffffffffffff__wbu,
         0x12484688bce94da8__wbu},
        {0x0123456789abcdef__wbu, 0xfedcba9876543210__wbu,
         0xc6f24147f9e66a0b__wbu},
        {0x000000000000002a__wbu, 0xdeadbeefcafebabe__wbu,
         0x7df65bf4b271238a__wbu},
        {0x8000000000000000__wbu, 0x8000000000000000__wbu,
         0xa6ad9bdcd7ec1a48__wbu},
    };

    for (u64 i = 0; i < sizeof(vectors) / sizeof(*vectors); i++) {
        assert(murmur2_64::hash_uint64_with_seed(
                   vectors[i].v, vectors[i].seed) == vectors[i].expected);
    }
}

static void changing_any_bit_changes_hash() {
    constexpr u64 BASE_V = 0x0123456789abcdef__wbu;
    constexpr u64 BASE_SEED = 0xfedcba9876543210__wbu;
    u64 const base_hash = murmur2_64::hash_uint64_with_seed(BASE_V, BASE_SEED);

    for (u64 i = 0; i < 64; i++) {
        u64 const bit = u64{1} << i;
        assert(murmur2_64::hash_uint64_with_seed(BASE_V ^ bit, BASE_SEED) !=
               base_hash);
    }

    for (u64 i = 0; i < 64; i++) {
        u64 const bit = u64{1} << i;
        assert(murmur2_64::hash_uint64_with_seed(BASE_V, BASE_SEED ^ bit) !=
               base_hash);
    }

    for (u64 i = 0; i < 64; i++) {
        u64 const v_bit = u64{1} << i;
        for (u64 j = 0; j < 64; j++) {
            u64 const seed_bit = u64{1} << j;
            assert(murmur2_64::hash_uint64_with_seed(
                       BASE_V ^ v_bit, BASE_SEED ^ seed_bit) != base_hash);
        }
    }
}

int main(void) {
    known_answer();
    changing_any_bit_changes_hash();
    return 0;
}
