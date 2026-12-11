.section .data
.global syscall_stack_top
.global syscall_stopped
.global syscall_user_rip
.global syscall_user_rsp
.global syscall_user_rflags
.global exec_entry_rip
.global exec_entry_rsp
syscall_stack_top:
    .quad 0
syscall_stopped:
    .byte 0
syscall_user_rip:
    .quad 0
syscall_user_rsp:
    .quad 0
syscall_user_rflags:
    .quad 0
exec_entry_rip:
    .quad 0
exec_entry_rsp:
    .quad 0

.section .text
.global syscall_entry
.type syscall_entry, @function
syscall_entry:
    movq %rcx, syscall_user_rip(%rip)
    movq %r11, syscall_user_rflags(%rip)
    movq %rsp, syscall_user_rsp(%rip)
    movq syscall_stack_top(%rip), %rsp
    movb $0, syscall_stopped(%rip)
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    pushq syscall_user_rsp(%rip)
    pushq %rcx
    pushq %r11
    subq $56, %rsp
    movq %rax, 0(%rsp)
    movq %rdi, 8(%rsp)
    movq %rsi, 16(%rsp)
    movq %rdx, 24(%rsp)
    movq %r10, 32(%rsp)
    movq %r8, 40(%rsp)
    movq %r9, 48(%rsp)
    movq %rsp, %rdi
    call syscall_dispatch
    addq $56, %rsp
    cmpb $2, syscall_stopped(%rip)
    je syscall_exec
    cmpb $0, syscall_stopped(%rip)
    jne syscall_to_kernel
    popq %r11
    popq %rcx
    popq %rdx
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    movq %rdx, %rsp
    sysretq
syscall_exec:
    addq $56, %rsp
    xorl %eax, %eax
    movq exec_entry_rip(%rip), %rcx
    movq $0x202, %r11
    movq exec_entry_rsp(%rip), %rsp
    sysretq
syscall_to_kernel:
    movq user_return_rsp(%rip), %rsp
    jmp user_resume
.size syscall_entry, . - syscall_entry

.global fork_return_user
fork_return_user:
    xorl %eax, %eax
    movq %rdi, %rcx
    movq %rdx, %r11
    movq %rsi, %rsp
    sysretq

.section .note.GNU-stack, "", @progbits
