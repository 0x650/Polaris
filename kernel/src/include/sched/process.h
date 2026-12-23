#ifndef PROCESS_H
#define PROCESS_H

#include <klibc/llist.h>
#include <mm/virt.h>
#include <sched/event.h>
#include <sched/thread.h>
#include <vfs/vfs.h>

enum process_state {
	PROCESS_READY,
	PROCESS_RUNNING,
	PROCESS_ZOMBIE,
	PROCESS_TERMINATED
};

#define MAX_RESOURCE_HANDLES 256

struct process {
	struct mutex lock;

	size_t pid;
	char *name;

	struct process *parent_proc;

	enum process_state state;

	size_t thread_count;
	llist_t threads;

	size_t child_proc_count;
	llist_t child_procs;

	struct address_space *addr_space;

	int exit_status;

	struct event termination_event;
	struct event child_termination_event;

	struct vfs_node *root_node;
	struct vfs_node *cwd_node;
	struct resource_handle *res_handles[MAX_RESOURCE_HANDLES];

	struct resource_handle *executable_handle;

	struct sigaction sigactions[MAX_SIG_NUM];
	uint64_t sigpending;

	llist_node_t p_links;
	llist_node_t c_links;
};

extern struct process *kernel_process;
extern struct process *init_process;
extern llist_t process_list;

struct process *
process_new_given_address_space(char *name, struct process *parent_proc,
								struct address_space *addr_space);
void process_terminate(struct process *proc);
void process_destroy(struct process *proc);

struct process *
process_get_recently_terminated_child_process(struct process *proc);
struct process *process_get_child_process_by_pid(struct process *proc,
												 size_t pid);
struct process *process_get_process_by_pid(size_t pid);

int syscall_fork(registers_t *regs);
void syscall_exit(void *ctx, int status);
int syscall_waitpid(void *ctx, int pid, int *status, int options);
int syscall_exec(void *ctx, const char *path, char **argv, char **envp);
int syscall_getpid(void *ctx);
int syscall_getppid(void *ctx);

#endif
