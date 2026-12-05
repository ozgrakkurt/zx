# Program entry point. The kernel jumps here with the initial stack set up by
# execve(2): the argument count is at (%rsp), followed by argv and then envp.
.text
.type _start, @function
.global _start
_start:
    # mark the first frame by setting rbp to 0
    xorq %rbp, %rbp
    # argc
    movq (%rsp), %r15
    # argv
    leaq 8(%rsp), %r14
    # envp
    leaq 16(%rsp, %r15, 8), %r13
    # pass argc, argv and envp to the start setup function
    movq %r15, %rdi
    movq %r14, %rsi
    movq %r13, %rdx
    # call start setup function
    callq zx_start_setup_
    # restore saved argc, argv and envp
    movq %r15, %rdi
    movq %r14, %rsi
    movq %r13, %rdx
    # call main function to actually execute the program
    callq main
    # mov return code of main to syscall argument
    movq %rax, %rdi
    # syscall code for exit_group is 231
    movq $231, %rax
    # call exit_group with the single argument set to the return code of main
    syscall
    # should never be reached but ..
    ud2
.size _start, .-_start

.section .note.GNU-stack,"",@progbits
