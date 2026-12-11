#ifndef SOBI_PROC_H
#define SOBI_PROC_H

#include <sobi/types.h>
#include <sobi/interrupt.h>

#define USER_IMAGE 0x400000ULL
#define USER_STACK_TOP 0x00007ffffffff000ULL
#define USER_LIMIT 0x0000800000000000ULL

struct pipe;

struct process {
    uint64_t pid;
    uint64_t ppid;
    struct process *parent;
    struct process *child;
    struct process *sibling;
    uint64_t cr3;
    int exit_status;
    bool alive;
    void *fds[16];
    void *files;
    uint64_t brk;
    struct pipe *in_pipe;   /* fd 0 reads from this pipe when set */
    struct pipe *out_pipe;  /* fd 1 writes to this pipe when set */
    uint64_t user_rip;
    uint64_t user_rsp;
    uint64_t user_rflags;
    bool worker;
};

void proc_destroy(struct process *proc);
struct process *proc_fork(struct process *parent);
bool proc_handle_fault(struct int_frame *frame);
int proc_format_ps(char *buf, size_t n);
void fork_resume(void *arg);

void proc_init(void);
struct process *proc_create(struct process *parent);
void proc_enter(struct process *proc, uint64_t rip, uint64_t user_rsp);
void proc_switch(struct process *proc);
struct process *proc_current(void);
void proc_self_test(void);
struct task;
void proc_save_context(struct task *task);
void proc_load_context(struct task *task);

#endif
