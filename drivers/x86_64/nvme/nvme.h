#ifndef NVME_H
#define NVME_H

#include "../pci/pci.h"
#include <klibc/mem.h>
#include <locks/spinlock.h>
#include <mm/virt.h>
#include <sched/event.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <stdatomic.h>
#include <vfs/resource.h>

#define CC_ENABLE(cc) cc = (cc) | 1
#define CC_DISABLE(cc) cc = (cc) & ~1
#define CC_SETCOMMANDSET(cc, cmd) cc = ((cc) & ~0b1110000) | ((cmd) << 4)
#define CC_SETPAGESIZE(cc, pagesize) \
	cc = ((cc) & ~0b11110000000) | ((pagesize) << 7)
#define CC_SETARBITRATION(cc, arbitration) \
	cc = ((cc) & ~0b11100000000000) | ((arbitration) << 11)
#define CC_SETSUBENTRYSIZE(cc, size) \
	cc = ((cc) & ~0b11110000000000000000) | ((size) << 16)
#define CC_SETCOMPENTRYSIZE(cc, size) \
	cc = ((cc) & ~0b111100000000000000000000) | ((size) << 20)
#define CC_COMMANDSET_NVM 0
#define CC_ARBITRATION_ROUNDROBIN 0

#define CAP_MAXENTRIES(cap) ((cap) & 0xff)
#define CAP_DOORBELLSTRIDE(cap) (((cap) >> 32) & 0xf)
#define CAP_COMMANDSET(cap) (((cap) >> 37) & 0xff)
#define CAP_MAXPAGESIZE(cap) (((cap) >> 52) & 0xf)
#define CAP_MINPAGESIZE(cap) (((cap) >> 48) & 0xf)

#define VERSION_MAJOR(v) (((v) >> 16) & 0xffff)
#define VERSION_MINOR(v) (((v) >> 8) & 0xff)
#define VERSION_PATCH(v) ((v) & 0xff)

#define STATUS_READY(s) ((s) & 1)
#define STATUS_FATAL(s) ((s) & 2)
#define STATUS_TEST(s) ((s) & 3)

#define AQATTR_SETSUBSIZE(attr, size) attr = ((attr) & ~0xfff) | (size)
#define AQATTR_SETCOMPSIZE(attr, size) \
	attr = ((attr) & ~0xfff0000) | ((size) << 16)

#define SUB_SETDW0OPCODE(dw0, opcode) dw0 = (dw0 & ~0xff) | ((opcode) & 0xff)
#define SUB_SETDW0FUSED(dw0, fused) \
	dw0 = (dw0 & ~0b1100000000) | (((fused) & 0x3) << 8)
#define SUB_SETDW0MEMACCESS(dw0, memaccess) \
	dw0 = (dw0 & ~0b1100000000000000) | (((memaccess) & 0x3) << 14)
#define SUB_SETDW0ID(dw0, id) \
	dw0 = (dw0 & ~0xffff0000) | (((id) & 0xffff) << 16)
#define SUB_INIT(sub, opcode, fused, memaccess, nsid) \
	SUB_SETDW0OPCODE((sub)->dword0, opcode);          \
	SUB_SETDW0FUSED((sub)->dword0, fused);            \
	SUB_SETDW0MEMACCESS((sub)->dword0, memaccess);    \
	(sub)->namespace = nsid;

#define PAIR_INIT(pair, opcode, fused, memaccess, nsid) \
	SUB_INIT(&(pair)->sub, opcode, fused, memaccess, nsid);

#define SUB_DW0_OPCODE_WRITE 0x1
#define SUB_DW0_OPCODE_CREATEIOSUBQUEUE 0x1
#define SUB_DW0_OPCODE_READ 0x2
#define SUB_DW0_OPCODE_CREATEIOCOMPQUEUE 0x5
#define SUB_DW0_OPCODE_IDENTIFY 0x6
#define SUB_DW0_OPCODE_SETFEATURES 0x9
#define SUB_DW0_UNFUSED 0
#define SUB_DW0_PRP 0

#define COMP_CMDINFO_CMDID(x) ((x) & 0xffff)
#define COMP_CMDINFO_PHASE(x) (((x) >> 16) & 1)
#define COMP_CMDINFO_STATUS(x) (((x) >> 17) & 0x7fff)

#define GET_DOORBELL(bar0, id, completion, stride)     \
	(volatile uint32_t *)((uintptr_t)(bar0) + 0x1000 + \
						  (((id) * 2 + (completion)) * (4 << (stride))))

#define CTLRID_QSIZE_MIN(x) ((x) & 0xf)
#define CTLRID_QSIZE_MAX(x) (((x) >> 4) & 0xf)

struct lbaformat {
	uint16_t metadatasize;
	uint8_t lbadatasize; // power of two
	uint8_t relativeperformance;
} __attribute__((packed));

struct namespaceid {
	uint64_t lbasize;
	uint64_t lbacapacity;
	uint64_t lbautilized;
	uint8_t features;
	uint8_t lbaformatcount;
	uint8_t lbaformattedsize;
	uint8_t metadatacap;
	uint8_t endtoendprot;
	uint8_t endtoendprotsettings;
	uint8_t sharingcap;
	uint8_t rescap;
	uint8_t fpi;
	uint8_t deallocate;
	uint16_t atomicwrite;
	uint16_t atomicwritepowerfail;
	uint16_t atomiccomparewrite;
	uint16_t atomicboundarysize;
	uint16_t atomicboundaryoffset;
	uint16_t atomicboundarypowerfail;
	uint16_t optimalioboundary;
	uint64_t nvmcapacity[2];
	uint16_t preferredwritegranularity;
	uint16_t preferredwritealignment;
	uint16_t preferreddeallocategranularity;
	uint16_t preferreddeallocatealignment;
	uint16_t optimalwritesize;
	uint8_t _reserved[18];
	uint32_t anagrpid;
	uint8_t __reserved[3];
	uint8_t namespaceattr;
	uint16_t nvmsetid;
	uint16_t endgid;
	uint64_t namespaceguid[2];
	uint64_t eui64;
	struct lbaformat lbaformat[16];
} __attribute__((packed));

#define CONTROLLER_TYPE_IO 1

struct controllerid {
	uint16_t pcivendor;
	uint16_t pcisubsystemvendor;
	uint8_t serialnum[20];
	uint8_t modelnum[40];
	uint8_t fwrevision[8];
	uint8_t recommendedburst;
	uint8_t ouiid[3];
	uint8_t namespacesharing;
	uint8_t maxdatatransfer;
	uint16_t controllerid;
	uint32_t version;
	uint32_t rtd3resumelatency;
	uint32_t rtd3entrylatency;
	uint32_t optionalasyncevents;
	uint32_t attributes;
	uint16_t rrlsupported;
	uint8_t reserved[9];
	uint8_t type;
	uint64_t fguid[2];
	uint16_t crdt[3];
	uint8_t _reserved[106];
	uint8_t mi_res[16];
	uint16_t admincmdsupport;
	uint8_t abortlimit;
	uint8_t asynceventrqlimit;
	uint8_t firmwareupdates;
	uint8_t logpages;
	uint8_t errorlogpages;
	uint8_t powerstatenum;
	uint8_t adminvendorspecific;
	uint8_t apsta;
	uint16_t wctemp;
	uint16_t cctemp;
	uint16_t mtfa;
	uint32_t hmpre;
	uint32_t hmmin;
	uint64_t tnvmcap[2];
	uint64_t unvmcap[2];
	uint32_t rpmbs;
	uint16_t edstt;
	uint8_t dsto;
	uint8_t fwug;
	uint16_t kas;
	uint16_t hctma;
	uint16_t mntmt;
	uint16_t mxtmt;
	uint32_t sanicap;
	uint32_t hmminds;
	uint16_t hmmaxd;
	uint16_t nsetidmax;
	uint16_t endgidmax;
	uint8_t anatt;
	uint8_t anacap;
	uint32_t anagrpmax;
	uint32_t nanagrpid;
	uint32_t pels;
	uint8_t __reserved[156];
	uint8_t sqentrysize; // powers of 2
	uint8_t cqentrysize;
	uint16_t maxcmd;
	uint32_t namespacecount;
	uint16_t oncs;
	uint16_t fuses;
	uint8_t fna;
	uint8_t vwc;
	uint16_t awun;
	uint16_t awupf;
	uint8_t nvscc;
	uint8_t nwpc;
	uint16_t acwu;
} __attribute__((packed));

struct subentry {
	uint32_t dword0;
	uint32_t namespace;
	uint64_t reserved2;
	uint64_t metadata;
	uint64_t datapointer[2];
	uint32_t command[6];
} __attribute__((packed));

struct compentry {
	uint32_t value;
	uint32_t reserved;
	uint32_t subinfo;
	uint32_t cmdinfo;
} __attribute__((packed));

struct nvmebar0 {
	uint64_t cap;
	uint32_t version;
	uint32_t irqvectormaskset;
	uint32_t irqvectormaskclear;
	uint32_t cc;
	uint32_t reserved;
	uint32_t status;
	uint32_t nvmreset;
	uint32_t aqattr;
	uint64_t asqbase;
	uint64_t acqbase;
} __attribute__((packed));

struct entrypair {
	struct compentry comp;
	struct subentry sub;
	struct event *event;
};

struct queuedesc {
	void *address;
	size_t entrycount;
	int index;
	volatile uint32_t *doorbell;
	int phase;
};

#define QUEUEPAIR_ENTRY_COUNT (PAGE_SIZE / sizeof(struct subentry))

struct nvmecontroller;

struct nvme_semaphore {
	size_t size;
	size_t count;
	struct wait_queue waiters;
};

static inline void nvme_semaphore_init(struct nvme_semaphore *n_s,
									   size_t length) {
	memzero(n_s, sizeof(struct nvme_semaphore));
	n_s->size = length;
}

static inline void nvme_semaphore_acquire(struct nvme_semaphore *n_s) {
	if (__atomic_load_n(&n_s->count, __ATOMIC_ACQUIRE) < n_s->size) {
		__atomic_add_fetch(&n_s->count, 1, __ATOMIC_RELEASE);
		return;
	}
	sched_push_running_thread_to_wait_queue(&n_s->waiters);
	__atomic_add_fetch(&n_s->count, 1, __ATOMIC_RELEASE);
}

static inline void nvme_semaphore_release(struct nvme_semaphore *n_s) {
	if (__atomic_fetch_sub(&n_s->count, 1, __ATOMIC_RELEASE) == n_s->size) {
		sched_wake_up_wait_queue(&n_s->waiters);
	}
}

struct queuepair {
	struct nvmecontroller *controller;
	struct queuedesc submission;
	struct queuedesc completion;
	struct thread *interrupt_thread;
	struct spinlock lock;
	struct nvme_semaphore queue_sem;
	struct entrypair *entries[QUEUEPAIR_ENTRY_COUNT];
};

struct nvmecontroller {
	volatile struct nvmebar0 *bar0;
	int id;
	size_t dbstride;
	size_t maxentries;
	struct queuepair adminqueue;
	size_t paircount;
	uintmax_t queueindex;
	struct queuepair *ioqueues;
	size_t max_transfer_size;
};

struct nvmenamespace {
	struct nvmecontroller *controller;
	int id;
	size_t blocksize;
	size_t capacity;
	size_t max_transfer_size_blocks;
};

#define CAP_COMMANDSET_NVM 1

struct nvme_controller_resource {
	struct resource res;
	struct pci_device *pci_dev;
	struct pci_bar pci_bar0;
	struct nvmecontroller controller;
};

struct nvme_namespace_resource {
	struct resource res;
	struct nvmenamespace namespace;
};

#define IDENTIFY_SIZE 4096
#define IDENTIFY_WHAT_NAMESPACE 0
#define IDENTIFY_WHAT_CONTROLLER 1
#define IDENTIFY_WHAT_NAMESPACELIST 2

#define FEATURE_NUMBEROFQUEUES 0x07
#define FEATURE_SOFTWAREPROGRESS 0x80

#define MAX_PAIRS_PER_CONTROLLER 16

#endif
