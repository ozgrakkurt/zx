export module zx:backtrace;
import :def;

export namespace zx {

struct Backtrace {
    struct CollectFrom {
        u64 frame_pointer;
        u64 program_counter;
    };

    static constexpr u8 LEN = 32;

    u64 program_counters[LEN];
    bool truncated;

    inline static Backtrace init() {
        Backtrace bt;
        __builtin_memset(&bt, 0, sizeof(Backtrace));
        return bt;
    }

#ifdef ZX_DEBUG_INFO

    __attribute__((always_inline)) static inline u64 get_pc_() {
        u64_c pc;
        __asm__ volatile("leaq 0(%%rip), %[pc]\n\t" : [pc] "=r"(pc) : :);
        return pc;
    }

    __attribute__((always_inline)) static inline u64 get_fp_() {
        u64_c fp;
        __asm__ volatile("movq %%rbp, %[fp]\n\t" : [fp] "=r"(fp)::);
        return fp;
    }

    static inline void collect_from(Backtrace *_Nullable bt,
                                    CollectFrom params) {
        if (bt == nullptr) {
            return;
        }

        __builtin_memset(bt, 0, sizeof(Backtrace));

        u64 *pc_out = bt->program_counters;
        u64 fp = params.frame_pointer;

        pc_out[0] = params.program_counter;
        u64 n_written = 1;

        while (fp != 0) {
            if (n_written == LEN) {
                bt->truncated = true;
                break;
            }
            u64 *frame_ptr = (u64 *)fp;
            fp = frame_ptr[0];
            pc_out[n_written] =
                __builtin_elementwise_sub_sat(frame_ptr[1], u64{1});
            n_written++;
        }
    }

    static inline void collect(Backtrace *_Nullable bt) {
        if (bt == nullptr) {
            return;
        }

        collect_from(bt, CollectFrom{.frame_pointer = get_fp_(),
                                     .program_counter = get_pc_()});
    }

#else // ifdef ZX_DEBUG_INFO

    static inline void collect_from(Backtrace *_Nullable bt,
                                    CollectFrom params) {
        (void)params;

        if (bt == nullptr) {
            return;
        }

        __builtin_memset(bt, 0, sizeof(Backtrace));
    }

    static inline void collect(Backtrace *_Nullable bt) {
        if (bt == nullptr) {
            return;
        }

        __builtin_memset(bt, 0, sizeof(Backtrace));
    }

#endif // ifdef ZX_DEBUG_INFO
};

} // namespace zx
