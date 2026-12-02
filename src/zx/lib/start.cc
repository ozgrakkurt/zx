import zx;

using namespace zx;

typedef void (*init_fn_t)(void);

extern init_fn_t __init_array_start[] __attribute__((weak));
extern init_fn_t __init_array_end[] __attribute__((weak));

// We do this to just get the global coverage hook functions to run for fuzz.cc.
// We shouldn't need it otherwise since we don't use any global variables and we
// don't use C++ constructors or destructors.
//
// Using assert before registering the signal handler is not ideal, but it is ok
// since it will just abort the process and developer can debug using a debugger
// like gdb and they will get a trace there.
static void run_init_array_() {
    init_fn_t const *start = __init_array_start;
    init_fn_t const *end = __init_array_end;

    if (start == nullptr) {
        assert(end == nullptr);
        return;
    } else {
        assert(end != nullptr);
    }

    assert(start <= end);

    for (init_fn_t const *p = start; p < end; ++p) {
        if (*p != nullptr)
            (*p)();
    }
}

#ifdef ZX_DEBUG_INFO

static void print_lossy_(char const *message) {
    assert(message != nullptr);

    u64 const len = __builtin_strlen(message);
    u64 n_written = 0;
    (void)sys::write(nullptr, sys::STDERR, (u8 const *)message, len,
                     &n_written);
    (void)n_written;
}

// Holds the tid of the thread that is currently printing a stack trace. A
// zero value means that no thread is handling a signal yet.
static i32_c signal_handler_owner_tid_ = 0;

static void signal_handler(i32_c signum, signal::SigInfo *info,
                           void *ucontext) {
    (void)info;

    i32 const exit_code = (i32)wrapping_add_u64(128, (u64)signum);

    // Only one thread should print a stack trace. The other threads that panic
    // at the same time have to wait for this thread to finish and terminate the
    // process, otherwise they could interrupt the stack trace by exiting early.
    i32_c const tid = sys::gettid();

    if (tid <= 0) {
        print_lossy_("gettid returned an unexpected value, this should never "
                     "happen. Exiting "
                     "program.\n");
        sys::exit_group(exit_code);
    }

    i32_c owner_tid = 0;
    if (!__atomic_compare_exchange_n(&signal_handler_owner_tid_, &owner_tid,
                                     tid, false, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        if (owner_tid == tid) {
            // We panicked inside the signal handler, most likely in the ELF
            // code. Don't try to print another stack trace or unwind again,
            // just exit directly. These functions will be made fallible later.
            print_lossy_("Recursive panic inside signal handler. Exiting the "
                         "process..\n");
            sys::exit_group(exit_code);
        } else {
            // Another thread owns the stack trace printing. Just print a
            // message and exit this thread.
            print_lossy_("Warning: There were multiple panics at the same time "
                         "and another thread is running the signal handler. "
                         "This thread will just exit.\n");
            sys::exit(exit_code);
        }
    }

    if (signum == (i32)signal::SIG::ILL) {
        print_lossy_("Printing stack trace for SIGILL(4) in signal handler.\n");
    } else if (signum == (i32)signal::SIG::SEGV) {
        print_lossy_(
            "Printing stack trace for SIGSEGV(11) in signal handler.\n");
    } else {
        print_lossy_("Printing stack trace for signal with unexpected signum. "
                     "THIS SHOULD NEVER HAPPEN, check how the signal handler "
                     "is setup in start.cc\n");
    }

    ucontext::UContext const *uctx = (ucontext::UContext const *)ucontext;

    Backtrace bt = Backtrace::init();
    Backtrace::collect_from(&bt, uctx->uc_mcontext->rbp,
                            uctx->uc_mcontext->rip);

    panic_handler(nullptr, &bt);
}

extern "C" void zx_setup_() {
    run_init_array_();

    u8 *signal_stack_mem = nullptr;
    u8 *signal_stack_ptr = nullptr;
    assert(thread::SetupStackStatus::Ok ==
           thread::setup_stack(nullptr, &signal_stack_mem, &signal_stack_ptr));
    (void)signal_stack_mem;

    signal::Stack const signal_stack = signal::Stack{
        .ss_sp =
            (void *)sub_unsafe_u64((u64)signal_stack_ptr, thread::STACK_SIZE),
        .ss_flags = 0,
        .ss_size = thread::STACK_SIZE,
    };
    assert(sys::SigAltStackStatus::Ok ==
           sys::sigaltstack(nullptr, &signal_stack, nullptr));

    signal::SigAction act = signal::SigAction{
        .sigaction = signal_handler,
        .flags = signal::SA_SIGINFO | signal::SA_NODEFER | signal::SA_ONSTACK,
        .mask = signal::SigSet::init(),
    };

    assert(sys::SigActionStatus::Ok ==
           sys::sigaction(nullptr, signal::SIG::ILL, &act, nullptr));
    assert(sys::SigActionStatus::Ok ==
           sys::sigaction(nullptr, signal::SIG::SEGV, &act, nullptr));
}

#else // ifdef ZX_DEBUG_INFO

extern "C" void zx_setup_() { run_init_array_(); }

#endif // ifdef ZX_DEBUG_INFO

__asm__(
    ".text\n"
    ".type _start, @function\n"
    ".global _start\n"
    "_start:\n\t"
    // mark the first frame by setting rbp to 0
    "xorq %rbp, %rbp\n\t"
    // argc
    "movq (%rsp), %r15\n\t"
    // argv
    "leaq 8(%rsp), %r14\n\t"
    // envp
    "leaq 16(%rsp, %r15, 8), %r13\n\t"
    // call debug info setup function
    "callq zx_setup_\n\t"
    // restore saved argc, argv and envp
    "movq %r15, %rdi\n\t"
    "movq %r14, %rsi\n\t"
    "movq %r13, %rdx\n\t"
    // call main function to actually execute the program
    "callq main\n\t"
    // mov return code of main to syscall argument
    "movq %rax, %rdi\n\t"
    // syscall code for exit_group is 231
    "movq $231, %rax\n\t"
    // call exit_group with the single argument set to the return code of main
    "syscall\n\t"
    // should never be reached but ..
    "ud2\n\t"
    ".size _start, .-_start\n\t");
