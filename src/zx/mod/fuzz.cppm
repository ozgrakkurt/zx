export module zx:fuzz;
import :io;
import :def;
import :slice;
import :arith;
import :assert;
import :rapidhash_v3;
import :fmt;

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

typedef void *setup_fn();
typedef void *make_input_fn(void *usr_ctx, Input *input);
typedef void target_fn(void *usr_ctx, void *usr_input);

struct Params {
    // From main()
    i32_c argc;
    i8_c **argv;
    i8_c **envp;
    // Functions that implement the fuzz target:
    //
    // Called once at startup
    setup_fn setup;
    // Called on each iteration to construct the user defined input based on the
    // fuzz::Input
    make_input_fn make_input;
    // Called on each iteration to run the code that is being tested. Code
    // coverage is only collected while this function is running.
    target_fn target;
};

[[noreturn]] void entry(Params params);

// Used by panic_handler to save the crashing fuzz input.
void save_crashing_input_();

} // namespace fuzz

} // namespace zx
