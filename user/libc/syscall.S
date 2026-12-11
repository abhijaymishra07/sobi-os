.section .text
.global write
.global exit
.global read
write:
    mov $6, %rax
    syscall
    ret
read:
    mov $5, %rax
    syscall
    ret
exit:
    xor %eax, %eax
    syscall
    ud2
.global spawn
spawn:
    mov $3, %rax
    syscall
    ret
.global waitpid
waitpid:
    mov $4, %rax
    syscall
    ret
.global getpid
getpid:
    mov $1, %rax
    syscall
    ret
.global yield
yield:
    mov $9, %rax
    syscall
    ret
.global open
open:
    mov $11, %rax
    syscall
    ret
.global close
close:
    mov $12, %rax
    syscall
    ret
.global stat
stat:
    mov $16, %rax
    syscall
    ret
.global readdir
readdir:
    mov $17, %rax
    syscall
    ret
.global pipeline
pipeline:
    mov $18, %rax
    syscall
    ret
.global uptime
uptime:
    mov $8, %rax
    syscall
    ret
.global sleep_ms
sleep_ms:
    mov $7, %rax
    syscall
    ret
.global sbrk
sbrk:
    mov $10, %rax
    syscall
    ret
.global mkdir
mkdir:
    mov $14, %rax
    syscall
    ret
.global unlink
unlink:
    mov $15, %rax
    syscall
    ret
.global socket
socket:
    mov $19, %rax
    syscall
    ret
.global bind
bind:
    mov $20, %rax
    syscall
    ret
.global connect
connect:
    mov $21, %rax
    syscall
    ret
.global sendto
sendto:
    mov %rcx, %r10
    mov $22, %rax
    syscall
    ret
.global recv
recv:
    mov $23, %rax
    syscall
    ret
.global fork
fork:
    mov $24, %rax
    syscall
    ret
.global exec
exec:
    mov $25, %rax
    syscall
    ret
.global ps
ps:
    mov $26, %rax
    syscall
    ret
.global dup2
dup2:
    mov $27, %rax
    syscall
    ret

.section .note.GNU-stack, "", @progbits
