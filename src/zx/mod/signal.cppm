export module zx:signal;
import :def;
import :assert;
import :arith;
import :slice;

export namespace zx {

namespace signal {

// grep -n "sig_atomic_t" /usr/include/bits/types/sig_atomic_t.h
// /usr/include/bits/types.h
using sig_atomic_t = i32_c;

// echo '#define _GNU_SOURCE 1
//   #include <signal.h>' | gcc -E -dM -xc - | grep -i "SA_"
constexpr u64 SA_SIGINFO = 4;
constexpr u64 SA_ONSTACK = 0x08000000__wbu;
constexpr u64 SA_NODEFER = 0x40000000__wbu;
constexpr u64 SA_RESETHAND = 0x80000000__wbu;
constexpr u64 SA_NOCLDSTOP = 1;
constexpr u64 SA_STACK = SA_ONSTACK;
constexpr u64 SA_ONESHOT = SA_RESETHAND;
constexpr u64 SA_RESTART = 0x10000000__wbu;
constexpr u64 SA_INTERRUPT = 0x20000000__wbu;
constexpr u64 SA_NOMASK = SA_NODEFER;
constexpr u64 SA_NOCLDWAIT = 2;

// echo '#include <asm/signal.h>' | gcc -E -dM -xc - 2>/dev/null | grep -i
// 'SA_RESTORER'
constexpr u64 SA_RESTORER = 0x04000000__wbu;

extern "C" {

// echo '#include <asm/signal.h>' | gcc -E -dM -xc - | grep -E '^#define
// SIG[A-Z0-9]+[ \t]' | sort -t' ' -k3 -n
enum class SIG : u32_c {
    HUP = 1,
    INT = 2,
    QUIT = 3,
    ILL = 4,
    TRAP = 5,
    ABRT = 6,
    BUS = 7,
    FPE = 8,
    KILL = 9,
    USR1 = 10,
    SEGV = 11,
    USR2 = 12,
    PIPE = 13,
    ALRM = 14,
    TERM = 15,
    STKFLT = 16,
    CHLD = 17,
    CONT = 18,
    STOP = 19,
    TSTP = 20,
    TTIN = 21,
    TTOU = 22,
    URG = 23,
    XCPU = 24,
    XFSZ = 25,
    VTALRM = 26,
    PROF = 27,
    WINCH = 28,
    IO = 29,
    PWR = 30,
    SYS = 31,
    RTMIN = 32,
    // Dummy values used for bound checking on SigSet,
    MAX_ = 63,
    MIN_ = 1,
};

extern "C" struct SigInfo {
    u32 signo;
    i32 errno;
    i32 code;
    union {
        // Padding to bring the total to 128 bytes
        u8 pad[128 - 4 * sizeof(u32)];

        struct {
            union {
                struct {
                    i32 pid;
                    u32 uid;
                } piduid;

                struct {
                    i32 timerid;
                    i32 overrun;
                } timer;
            } first;

            union {
                union {
                    i32 int_;
                    void *ptr;
                } value;

                struct {
                    i32 status;
                    i64 utime;
                    i64 stime;
                } sigchld;
            } second;
        } common;

        struct {
            void *addr; // faulting address
            i16 addr_lsb;
            union {
                struct {
                    void *lower;
                    void *upper;
                } addr_bnd;
                u32 pkey;
            } first;
        } sigfault;

        struct {
            i64 band;
            i32 fd;
        } sigpoll;

        struct {
            void *call_addr;
            i32 syscall;
            u32 native_arch;
        } sigsys;
    } fields;
};

static_assert(sizeof(SigInfo) == 128);

// echo "#include <signal.h>" | gcc -xc - -E | grep -i "sa_sigaction"
typedef void (*SigHandler)(i32_c sig, SigInfo *info, void *ucontext);

// echo "#include <signal.h>" | gcc -xc - -E | grep -B 5 -i "__sigset_t"
// This is essentially a bitmap and the SIG.. constants are indices into the
// bitmap. We remove or add signals by setting/unsetting the bit that is indexed
// by the signal constant (e.g. SIGSEGV).
struct SigSet {
    static constexpr u8 N_ELEM = 2;

    u32 m_data[N_ELEM];

    static constexpr u8 BITS_PER_WORD = sizeof(u32) * 8;

    // Make sure the largest possible index value is in range;
    static_assert(((u32)SIG::MAX_ / BITS_PER_WORD) < N_ELEM);

    // Make sure this is > 0 as we subtract 1 from it;
    static_assert((u32)SIG::MIN_ > 0);

    inline static SigSet init() {
        SigSet out;
        __builtin_memset(out.m_data, 0, sizeof(out.m_data));
        return out;
    }

    inline void fill() {
        __builtin_memset(this->m_data, u8{0xff__wbu}, sizeof(this->m_data));
    }

    inline void unset(SIG sig) {
        u32 const s = sub_unsafe_u32((u32)sig, 1);
        u32 const pos = s / BITS_PER_WORD;
        u32 const mask = u32{1} << (s % BITS_PER_WORD);
        // Safe because of the static_assert above.
        assert_dev(pos < N_ELEM);
        this->m_data[pos] &= ~mask;
    }

    inline void set(SIG sig) {
        u32 const s = sub_unsafe_u32((u32)sig, 1);
        u32 const pos = s / BITS_PER_WORD;
        u32 const mask = u32{1} << (s % BITS_PER_WORD);
        // Safe because of the static_assert above.
        assert_dev(pos < N_ELEM);
        this->m_data[pos] |= mask;
    }

    inline bool get(SIG sig) const {
        u32 const s = sub_unsafe_u32((u32)sig, 1);
        u32 const pos = s / BITS_PER_WORD;
        u32 const mask = u32{1} << (s % BITS_PER_WORD);
        // Safe because of the static_assert above.
        assert_dev(pos < N_ELEM);
        return (this->m_data[pos] & mask) != 0;
    }
};

// echo '#include <asm/signal.h>' | gcc -E -xc - | grep -A6 'struct sigaction'
struct SigAction_ {
    SigHandler sa_sigaction;
    u64 sa_flags;
    void (*sa_restorer)(void);
    SigSet sa_mask;
};
static_assert(sizeof(SigAction_) == 32);

struct SigAction {
    SigHandler sigaction;
    u64 flags;
    SigSet mask;
};

constexpr i32 SS_ONSTACK = 1;
constexpr i32 SS_DISABLE = 2;
constexpr i32 SS_AUTODISARM = (i32)(1U << 31);

struct Stack {
    void *ss_sp;
    i32 ss_flags;
    u64 ss_size;
};

} // extern C

inline CString signum_to_name(i32 signum) {
    switch (signum) {
    case (i32)SIG::HUP: {
        return CString::init_unsafe("SIGHUP");
    }
    case (i32)SIG::INT: {
        return CString::init_unsafe("SIGINT");
    }
    case (i32)SIG::QUIT: {
        return CString::init_unsafe("SIGQUIT");
    }
    case (i32)SIG::ILL: {
        return CString::init_unsafe("SIGILL");
    }
    case (i32)SIG::TRAP: {
        return CString::init_unsafe("SIGTRAP");
    }
    case (i32)SIG::ABRT: {
        return CString::init_unsafe("SIGABRT");
    }
    case (i32)SIG::BUS: {
        return CString::init_unsafe("SIGBUS");
    }
    case (i32)SIG::FPE: {
        return CString::init_unsafe("SIGFPE");
    }
    case (i32)SIG::KILL: {
        return CString::init_unsafe("SIGKILL");
    }
    case (i32)SIG::USR1: {
        return CString::init_unsafe("SIGUSR1");
    }
    case (i32)SIG::SEGV: {
        return CString::init_unsafe("SIGSEGV");
    }
    case (i32)SIG::USR2: {
        return CString::init_unsafe("SIGUSR2");
    }
    case (i32)SIG::PIPE: {
        return CString::init_unsafe("SIGPIPE");
    }
    case (i32)SIG::ALRM: {
        return CString::init_unsafe("SIGALRM");
    }
    case (i32)SIG::TERM: {
        return CString::init_unsafe("SIGTERM");
    }
    case (i32)SIG::STKFLT: {
        return CString::init_unsafe("SIGSTKFLT");
    }
    case (i32)SIG::CHLD: {
        return CString::init_unsafe("SIGCHLD");
    }
    case (i32)SIG::CONT: {
        return CString::init_unsafe("SIGCONT");
    }
    case (i32)SIG::STOP: {
        return CString::init_unsafe("SIGSTOP");
    }
    case (i32)SIG::TSTP: {
        return CString::init_unsafe("SIGTSTP");
    }
    case (i32)SIG::TTIN: {
        return CString::init_unsafe("SIGTTIN");
    }
    case (i32)SIG::TTOU: {
        return CString::init_unsafe("SIGTTOU");
    }
    case (i32)SIG::URG: {
        return CString::init_unsafe("SIGURG");
    }
    case (i32)SIG::XCPU: {
        return CString::init_unsafe("SIGXCPU");
    }
    case (i32)SIG::XFSZ: {
        return CString::init_unsafe("SIGXFSZ");
    }
    case (i32)SIG::VTALRM: {
        return CString::init_unsafe("SIGVTALRM");
    }
    case (i32)SIG::PROF: {
        return CString::init_unsafe("SIGPROF");
    }
    case (i32)SIG::WINCH: {
        return CString::init_unsafe("SIGWINCH");
    }
    case (i32)SIG::IO: {
        return CString::init_unsafe("SIGIO");
    }
    case (i32)SIG::PWR: {
        return CString::init_unsafe("SIGPWR");
    }
    case (i32)SIG::SYS: {
        return CString::init_unsafe("SIGSYS");
    }
    case (i32)SIG::RTMIN: {
        return CString::init_unsafe("SIGRTMIN");
    }
    default: {
        return CString::init_unsafe("SIGUNKNOWN");
    }
    }
}

} // namespace signal

} // namespace zx
