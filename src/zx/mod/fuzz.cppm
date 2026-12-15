export module zx:fuzz;
import :io;
import :def;
import :slice;
import :arith;
import :assert;
import :rapidhash_v3;
import :fmt;

// This being set to `nullptr` will make the panic_handler just not write a
// crash input file.
extern "C" zx::u8 const *_Nullable ZX_FUZZ_INPUT_;
extern "C" zx::u8 const *_Nullable ZX_FUZZ_PATH_;

export namespace zx {

namespace fuzz {

struct Input {
    Slice<u8> m_knobs;
    SliceMut<u8> m_limits;
    u64 m_offset;
    bool is_crash_input;

    // Should only be used by the fuzz engine
    static inline Input init_(Slice<u8> knobs, SliceMut<u8> limits,
                              bool is_crash_input) {
        assert(knobs.len() == limits.len());

        return Input{
            .m_knobs = knobs,
            .m_limits = limits,
            .m_offset = 0,
            .is_crash_input = is_crash_input,
        };
    }

    // Should only be used by the fuzz engine
    inline Slice<u8> limits_() const { return this->m_limits.as_const(); }

    // Should only be used by the fuzz engine
    inline u64 n_read_() const { return this->m_offset; }

    // Used by the fuzz target to get its input.
    inline u8 next(u8 limit) {
        // Limit is exclusive so passing limit=0 is invalid.
        assert(limit > 0);

        // Fuzz target read too much input, it should be re-designed so it
        // doesn't read so much.
        u64 const offset = this->m_offset;
        assert(offset < this->m_knobs.len());
        u8 const out = this->m_knobs.read_unsafe(offset);
        this->m_limits.write_unsafe(offset, limit);

        this->m_offset = add_unsafe_u64(offset, 1);

        if (out >= limit) {
            if (this->is_crash_input) {
                // We do this to not crash when re-running previously
                // crashing inputs.
                //
                // Specifically, we want to handle a case where we have some
                // value >= limit here because the code for the fuzz target
                // changed which cause the limit to be lower than what it was
                // before when this saved crash input happened.
                //
                // This will just run the fuzz target and exit because the
                // target is expected to always accept 0 knob values. If the
                // target crashes anyway, then we coincidentally found a bug in
                // the fuzz target.
                return 0;
            } else {
                // This should never happen. It indicates a bug in the fuzz
                // engine.
                panic();
            }
        }

        return out;
    }
};

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called once before fuzzing starts.
//
// The pointer it returns will be passed as `usr_ctx` to the `target`
// function.
//
// Should always produce the same result.
// Meaning it should be deterministic and idempotent.
void *target_setup(Backtrace *_Nullable err_bt);

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called before each call to `target` to construct a user-defined input based
// on the given `Input`.
//
// The returned pointer will be passed as `usr_input` to the `target` function.
//
// The reason we want to have a seperate function for this is so we can avoid
// coverage pollution cause by input
//  construction operations.
//
// This function is expected to be idempotent and deterministic, meaning we
// expect it to generate the same exact output given the same Input.
void *target_make_input(Backtrace *_Nullable err_bt, void *usr_ctx,
                        Input *input);

// Expected to be defined by the specific fuzz target in
// src/<entry>/fuzz/<fuzz_target_name>.cc
//
// Called repeatedly with different outputs to run the fuzz test.
//
// Should always produce the same result given the same input.
// Meaning it should be deterministic and idempotent.
void target(Backtrace *_Nullable err_bt, void *usr_ctx, void *usr_input);

constexpr u64 INPUT_SIZE_ = u64{1} << 12;

inline void compiler_barrier_() { __asm__ volatile("" ::: "memory"); }

// Used by panic_handler to save a crashing input to disk so it can be retried
// on next fuzz runs.
inline void save_crashing_input_() {
    // Gotta be paranoid about reading these because they are mutable global
    // variables.
    compiler_barrier_();
    u8 const *fuzz_input_ptr =
        __atomic_load_n(&ZX_FUZZ_INPUT_, __ATOMIC_ACQUIRE);
    u8 const *fuzz_path_ptr = __atomic_load_n(&ZX_FUZZ_PATH_, __ATOMIC_ACQUIRE);
    compiler_barrier_();

    if (fuzz_input_ptr == nullptr) {
        return;
    }

    assert(fuzz_path_ptr != nullptr);

    Backtrace err_bt = Backtrace::init();

    u8 fmt_buf[4096];
    __builtin_memset(fmt_buf, 0, sizeof(fmt_buf));

    Fmt path_builder =
        Fmt::init(SliceMut<u8>::init_unsafe(fmt_buf, sizeof(fmt_buf)));

    bool path_overflow = false;

    Slice<u8> fuzz_path =
        CString::init_unsafe((char const *)fuzz_path_ptr).as_slice();

    path_builder.push_str(fuzz_path, &path_overflow);

    assert(fuzz_path.len() > 0);
    // Has to be an absolute path.
    assert(fuzz_path.read_unsafe(0) == '/');
    u8 const last = fuzz_path.read_last_unsafe();
    if (last != '/') {
        path_builder.push_char('/', &path_overflow);
    }

    path_builder.push_cstr_unsafe("crash/", &path_overflow);

    Slice<u8> const fuzz_input =
        Slice<u8>::init_unsafe(fuzz_input_ptr, INPUT_SIZE_);
    u64 const hash = rapidhash_v3::hash(fuzz_input, 0);
    path_builder.push_u64_hex(hash, &path_overflow);

    path_builder.push_char('\0', &path_overflow);

    assert(!path_overflow);

    CString const path =
        CString::init_unsafe((char const *)path_builder.written().ptr());
    assert(add_unsafe_u64(path.len(), 1) == path_builder.n_written());

    assert_with_trace(io::WriteFileStatus::Ok ==
                          io::write_file(&err_bt, path, fuzz_input),
                      &err_bt);
}

// Used by the fuzz engine impl to load previous crashing inputs and re-run
// them.
inline Slice<Slice<u8>> load_crashing_inputs_() {
    // TODO:
    panic();
}

} // namespace fuzz

} // namespace zx
