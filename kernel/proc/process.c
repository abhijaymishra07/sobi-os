#include <sobi/trace.h>
#include <sobi/proc.h>
#include <sobi/uaccess.h>
#include <sobi/vmm.h>
#include <sobi/pmm.h>
#include <sobi/boot.h>
#include <sobi/kheap.h>
#include <sobi/cpu.h>
#include <sobi/interrupt.h>
#include <sobi/sched.h>
#include <sobi/log.h>
#include <sobi/panic.h>
#include <sobi/string.h>
#include <sobi/vfs.h>
#include <sobi/pipe.h>

extern void enter_user(uint64_t rip, uint64_t user_rsp);
extern char user_resume[];
extern uint64_t user_return_rsp;
extern uint64_t syscall_stack_top;
extern uint8_t syscall_stopped;

static struct process *current_proc;
static struct process *all_proc[64];
static uint64_t next_pid = 1;
static uint64_t int80_hits;

static void proc_register(struct process *proc)
{
    for (int i = 0; i < 64; i++) {
        if (!all_proc[i]) {
            all_proc[i] = proc;
            return;
        }
    }
}

static void proc_unregister(struct process *proc)
{
    for (int i = 0; i < 64; i++) {
        if (all_proc[i] == proc)
            all_proc[i] = NULL;
    }
}

struct process *proc_current(void)
{
    return current_proc;
}

void proc_init(void)
{
    idt_allow_user(0x80);
}

struct process *proc_create(struct process *parent)
{
    struct process *proc = kzalloc(sizeof(*proc));
    if (!proc)
        return NULL;
    proc->cr3 = vmm_clone_address_space();
    if (proc->cr3 == 0) {
        kfree(proc);
        return NULL;
    }
    proc->pid = next_pid++;
    proc->alive = true;
    proc->brk = USER_IMAGE + PAGE_SIZE;
    proc->files = vfs_table_new();
    proc->parent = parent;
    if (parent) {
        proc->ppid = parent->pid;
        proc->sibling = parent->child;
        parent->child = proc;
    }
    proc_register(proc);
    return proc;
}

static bool map_user_page(struct process *proc, uint64_t virt, uint64_t phys, uint64_t flags)
{
    uint64_t back = cpu_read_cr3() & ~0xfffULL;
    vmm_switch(proc->cr3);
    bool ok = vmm_map(virt, phys, 1, flags | VMM_USER);
    vmm_switch(back);
    return ok;
}

void proc_switch(struct process *proc)
{
    current_proc = proc;
    if (proc && proc->cr3)
        vmm_switch(proc->cr3);
}

void proc_save_context(struct task *task)
{
    task->user_sys_top = syscall_stack_top;
    task->user_ret_rsp = user_return_rsp;
    task->proc = current_proc;
}

void proc_load_context(struct task *task)
{
    syscall_stack_top = task->user_sys_top;
    user_return_rsp = task->user_ret_rsp;
    current_proc = task->proc;
}

void proc_enter(struct process *proc, uint64_t rip, uint64_t user_rsp)
{
    struct process *prev = current_proc;
    uint64_t saved_return = user_return_rsp;
    uint64_t saved_stack = syscall_stack_top;
    current_proc = proc;
    vmm_switch(proc->cr3);
    enter_user(rip, user_rsp);
    current_proc = prev;
    user_return_rsp = saved_return;
    syscall_stack_top = saved_stack;
    /* The exit that unwound this process must not also unwind the parent's pending syscall. */
    syscall_stopped = 0;
    if (saved_stack)
        tss_set_rsp0(saved_stack);
    vmm_switch(prev && prev->cr3 ? prev->cr3 : vmm_kernel_cr3());
}

void proc_destroy(struct process *proc)
{
    struct vfs_filetable *ft;
    if (!proc)
        return;
    if (proc->parent) {
        struct process **pp = &proc->parent->child;
        while (*pp) {
            if (*pp == proc) {
                *pp = proc->sibling;
                break;
            }
            pp = &(*pp)->sibling;
        }
    }
    ft = proc->files;
    if (ft) {
        for (int i = 0; i < VFS_MAX_FDS; i++) {
            if (ft->files[i].used)
                vfs_close(ft, i);
        }
        kfree(ft);
        proc->files = NULL;
    }
    if (proc->out_pipe) {
        pipe_close(proc->out_pipe, PIPE_END_WRITE);
        proc->out_pipe = NULL;
    }
    if (proc->in_pipe) {
        pipe_close(proc->in_pipe, PIPE_END_READ);
        proc->in_pipe = NULL;
    }
    vmm_destroy_address_space(proc->cr3);
    proc->cr3 = 0;
    proc_unregister(proc);
    kfree(proc);
}

int proc_format_ps(char *buf, size_t n)
{
    size_t off = 0;
    int wrote;
    if (!buf || n == 0)
        return 0;
    wrote = ksnprintf(buf, n, "pid ppid st\n");
    if (wrote > 0)
        off = (size_t)wrote < n ? (size_t)wrote : n - 1;
    for (int i = 0; i < 64 && off + 1 < n; i++) {
        struct process *p = all_proc[i];
        if (!p)
            continue;
        wrote = ksnprintf(buf + off, n - off, "%lu %lu %s\n", p->pid, p->ppid, p->alive ? "run" : "zomb");
        if (wrote > 0)
            off += (size_t)wrote < n - off ? (size_t)wrote : n - off - 1;
    }
    return (int)off;
}

void fork_resume(void *arg)
{
    struct process *child = arg;
    struct task *t = sched_current();
    t->proc = child;
    t->cr3 = child->cr3;
    proc_switch(child);
    enter_user(child->user_rip, child->user_rsp);
    child->worker = false;
    task_exit(child->exit_status);
}

struct process *proc_fork(struct process *parent)
{
    struct process *child;
    struct vfs_filetable *src;
    struct vfs_filetable *dst;
    if (!parent)
        return NULL;
    child = kzalloc(sizeof(*child));
    if (!child)
        return NULL;
    child->cr3 = vmm_cow_fork(parent->cr3);
    if (!child->cr3) {
        kfree(child);
        return NULL;
    }
    child->pid = next_pid++;
    child->alive = true;
    child->brk = parent->brk;
    child->ppid = parent->pid;
    child->parent = parent;
    child->sibling = parent->child;
    parent->child = child;
    child->in_pipe = parent->in_pipe;
    child->out_pipe = parent->out_pipe;
    child->user_rip = parent->user_rip;
    child->user_rsp = parent->user_rsp;
    child->user_rflags = parent->user_rflags;
    src = parent->files;
    dst = vfs_table_new();
    child->files = dst;
    if (src && dst) {
        for (int i = 0; i < VFS_MAX_FDS; i++) {
            if (!src->files[i].used)
                continue;
            dst->files[i] = src->files[i];
            if (dst->files[i].vn)
                dst->files[i].vn->ref++;
        }
    }
    proc_register(child);
    return child;
}

bool proc_handle_fault(struct int_frame *frame)
{
    uint64_t va = cpu_read_cr2() & ~(PAGE_SIZE - 1);
    if (frame->vector != 14 || (frame->cs & 3) != 3)
        return false;
    if ((frame->error & PF_WRITE) && vmm_cow_fault(va))
        return true;
    if (!(frame->error & PF_PRESENT) && current_proc) {
        uint64_t stack_lo = USER_STACK_TOP - 16ULL * PAGE_SIZE;
        if (va >= stack_lo && va < USER_STACK_TOP) {
            uint64_t frame_phys = pmm_alloc();
            if (frame_phys && vmm_map(va, frame_phys, 1, VMM_USER | VMM_WRITE | VMM_NX))
                return true;
        }
        if (va >= USER_IMAGE && va < current_proc->brk) {
            uint64_t frame_phys = pmm_alloc();
            if (frame_phys && vmm_map(va, frame_phys, 1, VMM_USER | VMM_WRITE | VMM_NX))
                return true;
        }
    }
    return false;
}

bool proc_user_trap(struct int_frame *frame)
{
    if ((frame->cs & 3) != 3)
        return false;
    if (frame->vector == 0x80) {
        int80_hits++;
    } else if (frame->vector >= 32) {
        return false;
    } else if (proc_handle_fault(frame)) {
        return true;
    } else {
        if (frame->vector == 14)
            trace_event(TRACE_PAGEFAULT, current_proc ? current_proc->pid : 0, cpu_read_cr2());
        pr_info("proc", "killed pid %lu vec %lu", current_proc ? current_proc->pid : 0, frame->vector);
        if (current_proc) {
            current_proc->alive = false;
            current_proc->exit_status = 128 + (int)frame->vector;
        }
    }
    frame->rip = (uint64_t)user_resume;
    frame->cs = GDT_KCODE;
    frame->ss = GDT_KDATA;
    frame->rsp = user_return_rsp;
    frame->rflags = 0x202;
    return true;
}

static uint64_t frame_with(const uint8_t *bytes, size_t n)
{
    uint64_t phys = pmm_alloc();
    if (phys == 0)
        return 0;
    uint8_t *alias = (uint8_t *)(boot_info->hhdm_offset + phys);
    memset(alias, 0, PAGE_SIZE);
    memcpy(alias, bytes, n);
    return phys;
}

void proc_self_test(void)
{
    preempt_disable();
    static const uint8_t trap_blob[] = { 0xcd, 0x80 };
    static const uint8_t kill_blob[] = {
        0x48, 0xb8, 0x00, 0x00, 0x00, 0x80, 0xff, 0xff, 0xff, 0xff, 0x8a, 0x00
    };
    struct process *proc = proc_create(NULL);
    if (!proc)
        panic("proc: create failed");
    uint64_t code = frame_with(trap_blob, sizeof(trap_blob));
    uint64_t stack = pmm_alloc();
    if (!code || !stack || !map_user_page(proc, USER_IMAGE, code, 0))
        panic("proc: map code failed");
    if (!map_user_page(proc, USER_STACK_TOP - PAGE_SIZE, stack, VMM_WRITE | VMM_NX))
        panic("proc: map stack failed");
    uint64_t before = int80_hits;
    proc_enter(proc, USER_IMAGE, USER_STACK_TOP - 16);
    if (int80_hits <= before)
        panic("proc: int 0x80 did not return");
    pr_info("test", "user: trap ok");

    struct process *bad = proc_create(NULL);
    uint64_t bad_code = frame_with(kill_blob, sizeof(kill_blob));
    uint64_t bad_stack = pmm_alloc();
    map_user_page(bad, USER_IMAGE, bad_code, 0);
    map_user_page(bad, USER_STACK_TOP - PAGE_SIZE, bad_stack, VMM_WRITE | VMM_NX);
    proc_enter(bad, USER_IMAGE, USER_STACK_TOP - 16);
    if (bad->alive)
        panic("proc: kernel access was not killed");
    pr_info("test", "user: killed pid %lu", bad->pid);

    struct process *a = proc_create(NULL);
    struct process *b = proc_create(NULL);
    uint64_t secret = pmm_alloc();
    uint8_t *alias = (uint8_t *)(boot_info->hhdm_offset + secret);
    alias[0] = 0x5a;
    if (!map_user_page(a, USER_IMAGE + PAGE_SIZE, secret, VMM_WRITE | VMM_NX))
        panic("proc: isolation map failed");
    vmm_switch(b->cr3);
    if (vmm_translate(USER_IMAGE + PAGE_SIZE, NULL, NULL))
        panic("proc: other address space can see the page");
    vmm_switch(a->cr3);
    if (((uint8_t *)(USER_IMAGE + PAGE_SIZE))[0] != 0x5a)
        panic("proc: secret mismatch");
    uint8_t got = 0;
    if (copy_from_user(&got, (void *)(USER_IMAGE + PAGE_SIZE), 1) != 0 || got != 0x5a)
        panic("proc: copy_from_user failed");
    vmm_switch(vmm_kernel_cr3());
    if (copy_from_user(&got, (void *)0xffffffff80000000ULL, 1) != -EFAULT)
        panic("proc: kernel pointer was accepted");
    if (copy_from_user(&got, (void *)0x500000ULL, 1) != -EFAULT)
        panic("proc: unmapped user pointer was accepted");
    pr_info("test", "user: isolation ok");
    pr_info("test", "user: all checks passed");
    preempt_enable();
}
