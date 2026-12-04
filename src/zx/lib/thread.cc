module zx;

using namespace zx;

#ifdef ZX_DEBUG_INFO
extern "C" void zx_setup_thread_() {
    Backtrace err_bt = Backtrace::init();

    u8 *stack_mem = nullptr;
    u8 *stack_ptr = nullptr;
    assert_with_trace(thread::SetupStackStatus::Ok ==
                          thread::setup_stack(&err_bt, &stack_mem, &stack_ptr),
                      &err_bt);
    (void)stack_mem;

    signal::Stack const signal_stack = signal::Stack{
        .ss_sp = (void *)sub_unsafe_u64((u64)stack_ptr, thread::STACK_SIZE),
        .ss_flags = 0,
        .ss_size = thread::STACK_SIZE,
    };
    assert_with_trace(sys::SigAltStackStatus::Ok ==
                          sys::sigaltstack(&err_bt, &signal_stack, nullptr),
                      &err_bt);
}
#else  // ifdef ZX_DEBUG_INFO
extern "C" void zx_setup_thread_() {}
#endif // ifdef ZX_DEBUG_INFO
