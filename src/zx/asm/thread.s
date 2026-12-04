# Spawns a thread with clone(2) without going through libc. The user function
# and its context are passed in rdx and rcx by the caller and run on the new
# thread's stack with the thread's signal stack set up.
.text
.type zx_spawn_thread_, @function
.global zx_spawn_thread_
zx_spawn_thread_:
    # rbx is callee-saved so preserve the caller's value. the child never
    # returns to the caller so it doesn't need to pop it.
    pushq %rbx
    # clone(2) expects (flags, stack, parent_tid, child_tid, tls) in
    # (rdi, rsi, rdx, r10, r8). flags is already in rdi and stack is
    # already in rsi. save usr_fn and usr_ctx because rdx/rcx are needed
    # for the clone arguments and syscall clobbers rcx.
    movq %rdx, %r9
    movq %rcx, %rbx
    # parent_tid = nullptr
    xorq %rdx, %rdx
    # child_tid = nullptr
    xorq %r10, %r10
    # tls = 0
    xorq %r8, %r8
    # syscall number for clone is 56
    movq $56, %rax
    syscall
    # The parent gets the tid of the new thread, the child gets 0.
    testq %rax, %rax
    jz 1f
    # parent: return the tid (or -errno) to the caller.
    popq %rbx
    retq
1:
    # child:
    # mark the first frame by setting rbp to 0
    xorq %rbp, %rbp
    # save these for calling user function later.
    # we are pushing 16 bytes here so we will keep the stack alignment for
    # setup call below.
    pushq %rbx
    pushq %r9
    # setup sigaltstack
    callq zx_setup_thread_
    # poping values to prep for calling user function, we pop 16 bytes so
    # we keep stack alignment valid.
    popq %rsi
    popq %rdi
    # call user function, the user context argument should already be in
    # rdi so don't need to touch that.
    callq *%rsi
    # will never reach here because the user thread function has to be
    # noreturn.
    ud2
.size zx_spawn_thread_, .-zx_spawn_thread_

.section .note.GNU-stack,"",@progbits
