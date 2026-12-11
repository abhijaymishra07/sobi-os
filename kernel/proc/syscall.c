#include <sobi/syscall.h>
#include <sobi/proc.h>
#include <sobi/uaccess.h>
#include <sobi/cpu.h>
#include <sobi/serial.h>
#include <sobi/sched.h>
#include <sobi/timer.h>
#include <sobi/vmm.h>
#include <sobi/pmm.h>
#include <sobi/boot.h>
#include <sobi/log.h>
#include <sobi/panic.h>
#include <sobi/vfs.h>
#include <sobi/elf.h>
#include <sobi/string.h>
#include <sobi/pipe.h>
#include <sobi/trace.h>
#include <sobi/console.h>
#include <sobi/net.h>

#define MSR_EFER  0xC0000080
#define MSR_STAR  0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_FMASK 0xC0000084
#define EFER_SCE  1

struct sc_args {
    uint64_t num;
    uint64_t a0;
    uint64_t a1;
    uint64_t a2;
    uint64_t a3;
    uint64_t a4;
    uint64_t a5;
};

extern char syscall_entry[];
extern uint8_t syscall_stopped;
extern uint64_t syscall_user_rip;
extern uint64_t syscall_user_rsp;
extern uint64_t syscall_user_rflags;

int64_t syscall_dispatch(struct sc_args *args);

static char input_buf[256];
static unsigned input_r;
static unsigned input_w;

void syscall_push_input(char c)
{
    unsigned next = (input_w + 1) % sizeof(input_buf);
    if (next == input_r)
        return;
    input_buf[input_w] = c;
    input_w = next;
}

static struct vfs_filetable *current_files(void)
{
    struct process *self = proc_current();
    if (!self || !self->files)
        return NULL;
    return self->files;
}

static int64_t copy_user_path(uint64_t ptr, char *dst, size_t max)
{
    if (strncpy_from_user(dst, (const void *)ptr, max) < 0)
        return -EFAULT;
    return 0;
}

static bool fd_is_sock(struct vfs_file *f)
{
    return f && f->used && (f->flags & VFS_FD_SOCK);
}

static int sock_id(struct vfs_file *f)
{
    return (int)f->pos;
}

static int64_t fd_sock_io(struct vfs_file *f, void *kbuf, size_t len, bool wr)
{
    int n;
    uint64_t until = uptime_ms() + 5000;
    for (;;) {
        net_poll();
        if (f->flags & VFS_FD_TCP) {
            n = wr ? tcp_send(sock_id(f), kbuf, len) : tcp_recv(sock_id(f), kbuf, len);
        } else if (wr) {
            uintptr_t packed = (uintptr_t)f->vn;
            n = udp_sendto(sock_id(f), (uint32_t)(packed >> 16), (uint16_t)(packed & 0xFFFFu), kbuf, len);
        } else {
            n = udp_recvfrom(sock_id(f), kbuf, len, NULL, NULL);
        }
        if (n != -EAGAIN)
            return n;
        if (uptime_ms() >= until)
            return -EAGAIN;
        sched_yield();
    }
}

static int64_t sys_write(uint64_t fd, uint64_t ptr, uint64_t len)
{
    struct vfs_filetable *ft = current_files();
    if (ft && fd < VFS_MAX_FDS && ft->files[fd].used) {
        if (len > 4096)
            return -EINVAL;
        if (!user_range_ok((void *)ptr, (size_t)len))
            return -EFAULT;
        char buf[4096];
        if (len && copy_from_user(buf, (void *)ptr, (size_t)len) != 0)
            return -EFAULT;
        if (fd_is_sock(&ft->files[fd]))
            return fd_sock_io(&ft->files[fd], buf, (size_t)len, true);
        return vfs_write(ft, (int)fd, buf, (size_t)len);
    }
    if (fd != 1 && fd != 2)
        return -EBADF;
    if (len > 4096)
        return -EINVAL;
    if (!user_range_ok((void *)ptr, (size_t)len))
        return -EFAULT;
    char buf[4096];
    if (len && copy_from_user(buf, (void *)ptr, (size_t)len) != 0)
        return -EFAULT;
    struct process *self = proc_current();
    if (fd == 1 && self && self->out_pipe)
        return pipe_write(self->out_pipe, buf, (size_t)len);
    serial_write(buf, (size_t)len);
    fb_write(buf, (size_t)len);
    return (int64_t)len;
}

static int64_t sys_read(uint64_t fd, uint64_t ptr, uint64_t len)
{
    struct vfs_filetable *ft = current_files();
    if (ft && fd < VFS_MAX_FDS && ft->files[fd].used) {
        if (len > 4096)
            return -EINVAL;
        if (!user_range_ok((void *)ptr, (size_t)len))
            return -EFAULT;
        char buf[4096];
        int n;
        if (fd_is_sock(&ft->files[fd]))
            n = (int)fd_sock_io(&ft->files[fd], buf, (size_t)len, false);
        else
            n = vfs_read(ft, (int)fd, buf, (size_t)len);
        if (n > 0 && copy_to_user((void *)ptr, buf, (size_t)n) != 0)
            return -EFAULT;
        return n;
    }
    if (fd != 0)
        return -EBADF;
    if (len == 0)
        return 0;
    if (len > 4096)
        return -EINVAL;
    if (!user_range_ok((void *)ptr, 1))
        return -EFAULT;
    struct process *self = proc_current();
    if (self && self->in_pipe) {
        char buf[4096];
        int n = pipe_read(self->in_pipe, buf, (size_t)len);
        if (n > 0 && copy_to_user((void *)ptr, buf, (size_t)n) != 0)
            return -EFAULT;
        return n;
    }
    if (input_r == input_w) {
        if (serial_rx_ready())
            syscall_push_input(serial_getc());
        int key = kbd_poll();
        if (key >= 0)
            syscall_push_input((char)key);
    }
    if (input_r == input_w)
        return -EAGAIN;
    char ch = input_buf[input_r];
    input_r = (input_r + 1) % sizeof(input_buf);
    if (copy_to_user((void *)ptr, &ch, 1) != 0)
        return -EFAULT;
    return 1;
}

/* Runs "a | b" as two concurrent processes; returns b's exit status. */
static int64_t sys_pipeline(uint64_t upath_a, uint64_t upath_b)
{
    char a[VFS_PATH_MAX];
    char b[VFS_PATH_MAX];
    if (copy_user_path(upath_a, a, sizeof(a)) != 0 || copy_user_path(upath_b, b, sizeof(b)) != 0)
        return -EFAULT;
    struct pipe *p = pipe_alloc();
    if (!p)
        return -ENOMEM;
    struct process *pa = NULL;
    struct process *pb = NULL;
    int rc = elf_spawn_path_async(a, NULL, p, &pa);
    if (rc < 0) {
        pipe_close(p, PIPE_END_WRITE);
        pipe_close(p, PIPE_END_READ);
        return rc;
    }
    rc = elf_spawn_path_async(b, p, NULL, &pb);
    if (rc < 0)
        pipe_close(p, PIPE_END_READ);
    while (pa->alive || pa->worker || (pb && (pb->alive || pb->worker)))
        sched_yield();
    {
        int st = rc < 0 ? rc : (pb ? pb->exit_status : -ECHILD);
        if (pa)
            proc_destroy(pa);
        if (pb)
            proc_destroy(pb);
        return st;
    }
}

static int64_t sys_wait(uint64_t pid)
{
    struct process *self = proc_current();
    if (!self)
        return -ECHILD;
    for (;;) {
        bool pending = false;
        struct process *c = self->child;
        while (c) {
            struct process *next = c->sibling;
            bool match = (pid == 0 || pid == (uint64_t)-1 || c->pid == pid);
            if (match && !c->alive && !c->worker) {
                int st = c->exit_status;
                proc_destroy(c);
                return st;
            }
            if (match && c->alive)
                pending = true;
            c = next;
        }
        if (!pending)
            return -ECHILD;
        sched_yield();
    }
}

struct sockaddr_in {
    uint16_t family;
    uint16_t port;
    uint32_t addr;
};

static int64_t sys_socket(uint64_t family, uint64_t type)
{
    struct vfs_filetable *ft = current_files();
    int fd;
    int sock;
    if (!ft)
        return -EBADF;
    if (family != AF_INET)
        return -EINVAL;
    fd = vfs_alloc_fd(ft);
    if (fd < 0)
        return fd;
    if (type == SOCK_DGRAM) {
        sock = udp_bind(0);
        if (sock < 0)
            return sock;
        ft->files[fd].used = true;
        ft->files[fd].vn = NULL;
        ft->files[fd].flags = VFS_FD_SOCK | O_RDWR;
        ft->files[fd].pos = (uint64_t)sock;
        return fd;
    }
    if (type != SOCK_STREAM)
        return -EINVAL;
    ft->files[fd].used = true;
    ft->files[fd].vn = NULL;
    ft->files[fd].flags = VFS_FD_SOCK | VFS_FD_TCP | O_RDWR;
    ft->files[fd].pos = (uint64_t)-1;
    return fd;
}

static int64_t sys_bind(uint64_t fd, uint64_t uaddr)
{
    struct vfs_filetable *ft = current_files();
    struct sockaddr_in sa;
    int sock;
    if (!ft || fd >= VFS_MAX_FDS || !ft->files[fd].used || !fd_is_sock(&ft->files[fd]))
        return -ENOTSOCK;
    if (copy_from_user(&sa, (void *)uaddr, sizeof(sa)) != 0)
        return -EFAULT;
    if (ft->files[fd].flags & VFS_FD_TCP) {
        sock = tcp_listen(sa.port);
        if (sock < 0)
            return sock;
        ft->files[fd].pos = (uint64_t)sock;
        return 0;
    }
    udp_close(sock_id(&ft->files[fd]));
    sock = udp_bind(sa.port);
    if (sock < 0)
        return sock;
    ft->files[fd].pos = (uint64_t)sock;
    return 0;
}

static int64_t sys_connect(uint64_t fd, uint64_t uaddr)
{
    struct vfs_filetable *ft = current_files();
    struct sockaddr_in sa;
    int sock;
    uint64_t until;
    if (!ft || fd >= VFS_MAX_FDS || !ft->files[fd].used || !fd_is_sock(&ft->files[fd]))
        return -ENOTSOCK;
    if (copy_from_user(&sa, (void *)uaddr, sizeof(sa)) != 0)
        return -EFAULT;
    if (ft->files[fd].flags & VFS_FD_TCP) {
        sock = tcp_connect(sa.addr, sa.port);
        if (sock < 0)
            return sock;
        ft->files[fd].pos = (uint64_t)sock;
        until = uptime_ms() + 5000;
        while (tcp_sock_state(sock) != TCP_ESTABLISHED) {
            net_poll();
            if (uptime_ms() >= until)
                return -ETIMEDOUT;
            if (tcp_sock_state(sock) == TCP_CLOSED)
                return -ECONNREFUSED;
            sched_yield();
        }
        return 0;
    }
    /* UDP: remember peer in unused vnode pointer bits via pos high... store in flags low unused: keep last peer in pos high 32? */
    ft->files[fd].vn = (struct vfs_vnode *)(uintptr_t)(((uint64_t)sa.addr << 16) | sa.port);
    return 0;
}

static int64_t sys_send(uint64_t fd, uint64_t ptr, uint64_t len, uint64_t uaddr)
{
    struct vfs_filetable *ft = current_files();
    struct sockaddr_in sa;
    char buf[4096];
    int n;
    if (!ft || fd >= VFS_MAX_FDS || !ft->files[fd].used || !fd_is_sock(&ft->files[fd]))
        return -ENOTSOCK;
    if (len > 4096)
        return -EINVAL;
    if (!user_range_ok((void *)ptr, (size_t)len))
        return -EFAULT;
    if (len && copy_from_user(buf, (void *)ptr, (size_t)len) != 0)
        return -EFAULT;
    if (ft->files[fd].flags & VFS_FD_TCP)
        return fd_sock_io(&ft->files[fd], buf, (size_t)len, true);
    if (uaddr) {
        if (copy_from_user(&sa, (void *)uaddr, sizeof(sa)) != 0)
            return -EFAULT;
    } else {
        uintptr_t packed = (uintptr_t)ft->files[fd].vn;
        sa.addr = (uint32_t)(packed >> 16);
        sa.port = (uint16_t)(packed & 0xFFFF);
    }
    until_send:
    net_poll();
    n = udp_sendto(sock_id(&ft->files[fd]), sa.addr, sa.port, buf, (size_t)len);
    if (n == -EAGAIN) {
        sched_yield();
        goto until_send;
    }
    return n;
}

static int64_t sys_recv(uint64_t fd, uint64_t ptr, uint64_t len)
{
    return sys_read(fd, ptr, len);
}

static int64_t sys_close(uint64_t fd)
{
    struct vfs_filetable *ft = current_files();
    if (!ft)
        return -EBADF;
    if (fd < VFS_MAX_FDS && ft->files[fd].used && fd_is_sock(&ft->files[fd])) {
        if (ft->files[fd].flags & VFS_FD_TCP) {
            if ((int)ft->files[fd].pos >= 0)
                tcp_close(sock_id(&ft->files[fd]));
        } else {
            udp_close(sock_id(&ft->files[fd]));
        }
        ft->files[fd].vn = NULL;
    }
    return vfs_close(ft, (int)fd);
}

int64_t syscall_dispatch(struct sc_args *args)
{
    struct process *self = proc_current();
    trace_event(TRACE_SYSCALL, args->num, self ? self->pid : 0);
    if (self) {
        self->user_rip = syscall_user_rip;
        self->user_rsp = syscall_user_rsp;
        self->user_rflags = syscall_user_rflags ? syscall_user_rflags : 0x202;
    }
    switch (args->num) {
    case SYS_EXIT:
        if (proc_current()) {
            proc_current()->exit_status = (int)args->a0;
            proc_current()->alive = false;
        }
        syscall_stopped = 1;
        return (int64_t)args->a0;
    case SYS_GETPID:
        return proc_current() ? (int64_t)proc_current()->pid : -EINVAL;
    case SYS_GETPPID:
        return proc_current() ? (int64_t)proc_current()->ppid : -EINVAL;
    case SYS_SPAWN: {
        char path[VFS_PATH_MAX];
        if (copy_user_path(args->a0, path, sizeof(path)) != 0)
            return -EFAULT;
        struct process *child = NULL;
        return elf_spawn_path_async(path, NULL, NULL, &child);
    }
    case SYS_WAIT:
        return sys_wait(args->a0);
    case SYS_SOCKET:
        return sys_socket(args->a0, args->a1);
    case SYS_BIND:
        return sys_bind(args->a0, args->a1);
    case SYS_CONNECT:
        return sys_connect(args->a0, args->a1);
    case SYS_SEND:
        return sys_send(args->a0, args->a1, args->a2, args->a3);
    case SYS_RECV:
        return sys_recv(args->a0, args->a1, args->a2);
    case SYS_FORK: {
        struct process *child;
        struct task *t;
        if (!self)
            return -EINVAL;
        child = proc_fork(self);
        if (!child)
            return -ENOMEM;
        child->user_rip = syscall_user_rip;
        child->user_rsp = syscall_user_rsp;
        child->user_rflags = syscall_user_rflags ? syscall_user_rflags : 0x202;
        child->worker = true;
        preempt_disable();
        t = task_create(fork_resume, child, "fork");
        if (!t) {
            preempt_enable();
            proc_destroy(child);
            return -ENOMEM;
        }
        t->proc = child;
        t->cr3 = child->cr3;
        preempt_enable();
        return (int64_t)child->pid;
    }
    case SYS_EXEC: {
        char path[VFS_PATH_MAX];
        if (copy_user_path(args->a0, path, sizeof(path)) != 0)
            return -EFAULT;
        return elf_exec_path(path);
    }
    case SYS_PS: {
        char buf[512];
        int n = proc_format_ps(buf, sizeof(buf));
        if (args->a1 == 0 || args->a1 > 512)
            args->a1 = (uint64_t)n;
        if ((size_t)n > (size_t)args->a1)
            n = (int)args->a1;
        if (copy_to_user((void *)args->a0, buf, (size_t)n) != 0)
            return -EFAULT;
        return n;
    }
    case SYS_DUP2: {
        struct vfs_filetable *ft = current_files();
        if (!ft)
            return -EBADF;
        return vfs_dup2(ft, (int)args->a0, (int)args->a1);
    }
    case SYS_PIPELINE:
        return sys_pipeline(args->a0, args->a1);
    case SYS_READ:
        return sys_read(args->a0, args->a1, args->a2);
    case SYS_WRITE:
        return sys_write(args->a0, args->a1, args->a2);
    case SYS_SLEEP:
        sched_sleep_ms(args->a0);
        return 0;
    case SYS_UPTIME:
        return (int64_t)uptime_ms();
    case SYS_YIELD:
        sched_yield();
        return 0;
    case SYS_OPEN: {
        char path[VFS_PATH_MAX];
        if (copy_user_path(args->a0, path, sizeof(path)) != 0)
            return -EFAULT;
        struct vfs_filetable *ft = current_files();
        if (!ft)
            return -EBADF;
        return vfs_open(ft, path, (int)args->a1);
    }
    case SYS_CLOSE:
        return sys_close(args->a0);
    case SYS_LSEEK: {
        struct vfs_filetable *ft = current_files();
        if (!ft)
            return -EBADF;
        return vfs_lseek(ft, (int)args->a0, (int64_t)args->a1, (int)args->a2);
    }
    case SYS_MKDIR: {
        char path[VFS_PATH_MAX];
        if (copy_user_path(args->a0, path, sizeof(path)) != 0)
            return -EFAULT;
        return vfs_mkdir(path);
    }
    case SYS_UNLINK: {
        char path[VFS_PATH_MAX];
        if (copy_user_path(args->a0, path, sizeof(path)) != 0)
            return -EFAULT;
        return vfs_unlink(path);
    }
    case SYS_STAT: {
        char path[VFS_PATH_MAX];
        if (copy_user_path(args->a0, path, sizeof(path)) != 0)
            return -EFAULT;
        struct vfs_stat st;
        int rc = vfs_stat(path, &st);
        if (rc != 0)
            return rc;
        return copy_to_user((void *)args->a1, &st, sizeof(st)) != 0 ? -EFAULT : 0;
    }
    case SYS_READDIR: {
        struct vfs_filetable *ft = current_files();
        if (!ft)
            return -EBADF;
        struct vfs_dirent ent;
        int rc = vfs_readdir(ft, (int)args->a0, &ent);
        if (rc != 0)
            return rc;
        return copy_to_user((void *)args->a1, &ent, sizeof(ent)) != 0 ? -EFAULT : 0;
    }
    case SYS_SBRK: {
        if (!self)
            return -EINVAL;
        uint64_t old = self->brk;
        uint64_t next = old + args->a0;
        if (args->a0 && (next < old || next >= USER_LIMIT))
            return -EINVAL;
        self->brk = next;
        return (int64_t)old;
    }
    default:
        return -ENOSYS;
    }
}

int64_t syscall_invoke(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5)
{
    struct sc_args args = { num, a0, a1, a2, a3, a4, a5 };
    syscall_stopped = 0;
    return syscall_dispatch(&args);
}

void syscall_init(void)
{
    uint64_t efer = cpu_rdmsr(MSR_EFER);
    cpu_wrmsr(MSR_EFER, efer | EFER_SCE);
    uint64_t star = (0x10ULL << 48) | (0x08ULL << 32);
    cpu_wrmsr(MSR_STAR, star);
    cpu_wrmsr(MSR_LSTAR, (uint64_t)syscall_entry);
    cpu_wrmsr(MSR_FMASK, 0x47700);
    pr_info("syscall", "star %#lx lstar %#lx", star, (uint64_t)syscall_entry);
}

static uint64_t map_blob(struct process *proc, const void *bytes, size_t n)
{
    uint64_t phys = pmm_alloc();
    if (!phys)
        return 0;
    uint8_t *alias = (uint8_t *)(boot_info->hhdm_offset + phys);
    memset(alias, 0, PAGE_SIZE);
    memcpy(alias, bytes, n);
    uint64_t back = cpu_read_cr3() & ~0xfffULL;
    vmm_switch(proc->cr3);
    bool ok = vmm_map(USER_IMAGE, phys, 1, VMM_USER);
    vmm_switch(back);
    return ok ? phys : 0;
}

void syscall_self_test(void)
{
    preempt_disable();
    static const uint8_t blob[] = {
        0xb8, 0x01, 0x00, 0x00, 0x00, 0x0f, 0x05, 0xb8, 0x00, 0x00, 0x00, 0x00,
        0xbf, 0x2a, 0x00, 0x00, 0x00, 0x0f, 0x05
    };
    struct process *parent = proc_create(NULL);
    struct process *child = proc_create(parent);
    uint64_t stack = pmm_alloc();
    if (!parent || !child || !stack || !map_blob(child, blob, sizeof(blob)))
        panic("syscall: setup failed");
    uint64_t back = cpu_read_cr3() & ~0xfffULL;
    vmm_switch(child->cr3);
    if (!vmm_map(USER_STACK_TOP - PAGE_SIZE, stack, 1, VMM_USER | VMM_WRITE | VMM_NX))
        panic("syscall: stack map failed");
    vmm_switch(back);
    proc_enter(child, USER_IMAGE, USER_STACK_TOP - 16);
    if (child->alive || child->exit_status != 42)
        panic("syscall: user exit status %d", child->exit_status);
    proc_switch(child);
    int64_t pid = syscall_invoke(SYS_GETPID, 0, 0, 0, 0, 0, 0);
    if (pid != (int64_t)child->pid)
        panic("syscall: getpid mismatch");
    pr_info("test", "syscall: getpid ok");
    proc_switch(parent);
    int64_t waited = syscall_invoke(SYS_WAIT, 0, 0, 0, 0, 0, 0);
    if (waited != 42)
        panic("syscall: wait returned %ld", (long)waited);
    pr_info("test", "syscall: wait 42");
    if (syscall_invoke(999, 0, 0, 0, 0, 0, 0) != -ENOSYS)
        panic("syscall: bad number accepted");
    pr_info("test", "syscall: bad number");
    if (syscall_invoke(SYS_WRITE, 1, 0xffffffff80000000ULL, 1, 0, 0, 0) != -EFAULT)
        panic("syscall: kernel pointer accepted");
    pr_info("test", "syscall: bad pointer");
    if (syscall_invoke(SYS_WRITE, 1, USER_IMAGE, 1ULL << 40, 0, 0, 0) != -EINVAL)
        panic("syscall: huge size accepted");
    pr_info("test", "syscall: huge size");
    int64_t up = syscall_invoke(SYS_UPTIME, 0, 0, 0, 0, 0, 0);
    if (up < 0)
        panic("syscall: uptime");
    int64_t brk = syscall_invoke(SYS_SBRK, 0, 0, 0, 0, 0, 0);
    if (brk < 0)
        panic("syscall: sbrk");
    if (syscall_invoke(SYS_SPAWN, 0, 0, 0, 0, 0, 0) != -EFAULT)
        panic("syscall: spawn null path accepted");
    static const char missing[] = "/no/such/program";
    {
        uint64_t pstack = pmm_alloc();
        if (!pstack)
            panic("syscall: parent stack");
        vmm_switch(parent->cr3);
        if (!vmm_map(USER_STACK_TOP - PAGE_SIZE, pstack, 1, VMM_USER | VMM_WRITE | VMM_NX))
            panic("syscall: parent map");
        memcpy((void *)(boot_info->hhdm_offset + pstack), missing, sizeof(missing));
        (void)back;
    }
    if (syscall_invoke(SYS_SPAWN, USER_STACK_TOP - PAGE_SIZE, 0, 0, 0, 0, 0) != -ENOENT)
        panic("syscall: spawn of missing file");
    pr_info("test", "syscall: spawn errors");
    pr_info("test", "syscall: all checks passed");
    preempt_enable();
}
