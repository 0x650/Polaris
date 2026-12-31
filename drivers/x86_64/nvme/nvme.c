#include "nvme.h"
#include "../../part/part.h"
#include <asm/asm.h>
#include <debug/debug.h>
#include <errno.h>
#include <klibc/elf.h>
#include <klibc/mem.h>
#include <klibc/printf.h>
#include <mm/alloc.h>
#include <mm/phys.h>
#include <mm/virt.h>
#include <sched/event.h>
#include <sched/sched.h>
#include <sched/thread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/apic.h>
#include <sys/isr.h>
#include <sys/stat.h>
#include <vfs/devtmpfs.h>
#include <vfs/pc.h>

#define NVME_ISR_VECTOR_START 70
#define NVME_MAX_VECTORS 25

static uint8_t nvme_isr_vector = NVME_ISR_VECTOR_START;
static struct queuepair *nvme_queue_pairs[NVME_MAX_VECTORS] = {0};
static size_t nvme_controller_id = 0;

static int log2(unsigned int n) {
	int log = 0;
	while (n >>= 1) {
		log++;
	}
	return log;
}

static void nvme_interrupt_thread(struct queuepair *pair) {
	// kprintf("nvme: Hello from the interrupt thread!\r\n");
	for (;;) {
		spinlock_acquire(&pair->lock);

		volatile struct compentry *queue =
			(struct compentry *)pair->completion.address;

		int count = 0;

		while (COMP_CMDINFO_PHASE(queue[pair->completion.index].cmdinfo) ==
			   pair->completion.phase) {
			int subid =
				COMP_CMDINFO_CMDID(queue[pair->completion.index].cmdinfo);
			pair->entries[subid]->comp = queue[pair->completion.index];

			if (pair->entries[subid]->event)
				event_trigger(pair->entries[subid]->event);

			pair->entries[subid] = NULL;

			nvme_semaphore_release(&pair->queue_sem);

			pair->completion.index++;
			pair->completion.index %= pair->completion.entrycount;
			if (pair->completion.index == 0)
				pair->completion.phase = !pair->completion.phase;

			count++;
		}

		if (count)
			*pair->completion.doorbell = pair->completion.index;

		sched_get_running_thread()->state = THREAD_WAITING;

		spinlock_release(&pair->lock);

		sched_yield();
	}
}

static void nvme_isr_handle(registers_t *r) {
	// kprintf("nvme: Boo! %zu\r\n", r->isrNumber);
	struct queuepair *qp =
		nvme_queue_pairs[r->isrNumber - NVME_ISR_VECTOR_START];
	if (qp != NULL) {
		if (spinlock_try_acquire(&qp->interrupt_thread->lock)) {
			spinlock_release(&qp->interrupt_thread->lock);
			sched_enqueue_thread(qp->interrupt_thread);
		}
	}
	apic_eoi();
}

static void enqueueandwait(struct queuepair *queuepair,
						   struct entrypair *entries) {
	nvme_semaphore_acquire(&queuepair->queue_sem);
	struct event ev = {0};

	struct subentry *subqueue = queuepair->submission.address;
	spinlock_acquire(&queuepair->lock);
	entries->event = &ev;

	int pair = 0;
	while (queuepair->entries[pair])
		++pair;

	SUB_SETDW0ID(entries->sub.dword0, pair);
	queuepair->entries[pair] = entries;

	subqueue[queuepair->submission.index++] = entries->sub;
	queuepair->submission.index %= queuepair->submission.entrycount;

	*queuepair->submission.doorbell = queuepair->submission.index;

	spinlock_release(&queuepair->lock);

	event_wait(&ev);
}

static int identify(struct nvmecontroller *controller, void *buffer, int what,
					int namespace) {
	struct entrypair pair = {0};
	PAIR_INIT(&pair, SUB_DW0_OPCODE_IDENTIFY, SUB_DW0_UNFUSED, SUB_DW0_PRP,
			  namespace);

	pair.sub.datapointer[0] = (uint64_t)phys_alloc(PAGE_USAGE_DMA);
	if (pair.sub.datapointer[0] == 0)
		return -ENOMEM;

	pair.sub.command[0] = what;

	enqueueandwait(&controller->adminqueue, &pair);

	memcpy(buffer, virt_phys_to_virt(pair.sub.datapointer[0]), IDENTIFY_SIZE);
	phys_free(pair.sub.datapointer[0]);

	return COMP_CMDINFO_STATUS(pair.comp.cmdinfo) ? -EIO : 0;
}

static int resetsoftwareprogress(struct nvmecontroller *controller) {
	struct entrypair pair = {0};
	PAIR_INIT(&pair, SUB_DW0_OPCODE_SETFEATURES, SUB_DW0_UNFUSED, SUB_DW0_PRP,
			  0);

	pair.sub.command[0] = FEATURE_SOFTWAREPROGRESS;

	enqueueandwait(&controller->adminqueue, &pair);

	return COMP_CMDINFO_STATUS(pair.comp.cmdinfo) ? -EIO : 0;
}

static int allocateioqueues(struct nvmecontroller *controller, size_t count,
							size_t *returned) {
	struct entrypair pair = {0};
	PAIR_INIT(&pair, SUB_DW0_OPCODE_SETFEATURES, SUB_DW0_UNFUSED, SUB_DW0_PRP,
			  0);

	count -= 1;
	pair.sub.command[0] = FEATURE_NUMBEROFQUEUES;
	pair.sub.command[1] = (count << 16) | count;

	enqueueandwait(&controller->adminqueue, &pair);

	size_t subcount = pair.comp.value & 0xffff;
	size_t compcount = (pair.comp.value >> 16) & 0xffff;

	*returned = MIN(subcount + 1, compcount + 1);

	return COMP_CMDINFO_STATUS(pair.comp.cmdinfo) ? -EIO : 0;
}

#define COMPQUEUE_INTENABLED 0x2
#define IOQUEUE_PHYSICALLYCONTIGUOUS 0x1

static int createiocompqueue(struct nvmecontroller *controller,
							 struct queuedesc *desc, int id, int vec,
							 int flags) {
	struct entrypair pair = {0};
	PAIR_INIT(&pair, SUB_DW0_OPCODE_CREATEIOCOMPQUEUE, SUB_DW0_UNFUSED,
			  SUB_DW0_PRP, 0);

	uint64_t compq = phys_alloc(PAGE_USAGE_DMA);
	if (compq == 0) {
		return -ENOMEM;
	}

	memzero(virt_phys_to_virt(compq), PAGE_SIZE);

	pair.sub.datapointer[0] = compq;
	pair.sub.command[0] =
		(id & 0xffff) | (PAGE_SIZE / sizeof(struct compentry) - 1) << 16;
	pair.sub.command[1] =
		COMPQUEUE_INTENABLED | IOQUEUE_PHYSICALLYCONTIGUOUS | (vec << 16);

	enqueueandwait(&controller->adminqueue, &pair);

	if (COMP_CMDINFO_STATUS(pair.comp.cmdinfo)) {
		phys_free(compq);
		return -EIO;
	}

	desc->address = virt_phys_to_virt(compq);
	desc->entrycount = PAGE_SIZE / sizeof(struct compentry);
	desc->doorbell =
		GET_DOORBELL(controller->bar0, id, 1, controller->dbstride);
	desc->phase = 1;
	return 0;
}

static int createiosubqueue(struct nvmecontroller *controller,
							struct queuedesc *desc, int id, int compid,
							int flags) {
	struct entrypair pair = {0};
	PAIR_INIT(&pair, SUB_DW0_OPCODE_CREATEIOSUBQUEUE, SUB_DW0_UNFUSED,
			  SUB_DW0_PRP, 0);

	uint64_t subq = phys_alloc(PAGE_USAGE_DMA);
	if (subq == 0) {
		return -ENOMEM;
	}

	memzero(virt_phys_to_virt(subq), PAGE_SIZE);

	pair.sub.datapointer[0] = subq;
	pair.sub.command[0] =
		(id & 0xffff) | (PAGE_SIZE / sizeof(struct subentry) - 1) << 16;
	pair.sub.command[1] = IOQUEUE_PHYSICALLYCONTIGUOUS | (compid << 16);

	enqueueandwait(&controller->adminqueue, &pair);

	if (COMP_CMDINFO_STATUS(pair.comp.cmdinfo)) {
		phys_free(subq);
		return -EIO;
	}

	desc->address = virt_phys_to_virt(subq);
	desc->entrycount = PAGE_SIZE / sizeof(struct subentry);
	desc->doorbell =
		GET_DOORBELL(controller->bar0, id, 0, controller->dbstride);
	return 0;
}

static void newioqueuepair(struct nvmecontroller *controller,
						   struct queuepair *pair, int id) {
	pair->interrupt_thread =
		thread_new_interrupt((uintptr_t)nvme_interrupt_thread, (uintptr_t)pair);
	createiocompqueue(controller, &pair->completion, id, id, 0);
	createiosubqueue(controller, &pair->submission, id, id, 0);
	pair->controller = controller;
	memzero(&pair->lock, sizeof(struct spinlock));
	nvme_semaphore_init(&pair->queue_sem, QUEUEPAIR_ENTRY_COUNT);
}

static struct queuepair *pickioqueue(struct nvmecontroller *controller) {
	uintmax_t index =
		__atomic_fetch_add(&controller->queueindex, 1, __ATOMIC_SEQ_CST);
	index %= controller->paircount;
	return &controller->ioqueues[index];
}

static int ioread(struct nvmenamespace *namespace, uint64_t prp[2],
				  uint64_t lba, uint64_t count) {
	struct entrypair pair = {0};
	PAIR_INIT(&pair, SUB_DW0_OPCODE_READ, SUB_DW0_UNFUSED, SUB_DW0_PRP,
			  namespace->id);

	struct queuepair *queue = pickioqueue(namespace->controller);

	pair.sub.datapointer[0] = prp[0];
	pair.sub.datapointer[1] = prp[1];
	pair.sub.command[0] = lba & 0xffffffff;
	pair.sub.command[1] = (lba >> 32) & 0xffffffff;
	pair.sub.command[2] = (count - 1) & 0xffff;

	enqueueandwait(queue, &pair);

	return COMP_CMDINFO_STATUS(pair.comp.cmdinfo) ? -EIO : 0;
}

static int iowrite(struct nvmenamespace *namespace, uint64_t prp[2],
				   uint64_t lba, uint64_t count) {
	struct entrypair pair = {0};
	PAIR_INIT(&pair, SUB_DW0_OPCODE_WRITE, SUB_DW0_UNFUSED, SUB_DW0_PRP,
			  namespace->id);

	struct queuepair *queue = pickioqueue(namespace->controller);

	pair.sub.datapointer[0] = prp[0];
	pair.sub.datapointer[1] = prp[1];
	pair.sub.command[0] = lba & 0xffffffff;
	pair.sub.command[1] = (lba >> 32) & 0xffffffff;
	pair.sub.command[2] = (count - 1) & 0xffff;

	enqueueandwait(queue, &pair);

	return COMP_CMDINFO_STATUS(pair.comp.cmdinfo) ? -EIO : 0;
}

#define NVME_READ_AHEAD_PAGES_COUNT 32

static int nvme_namespace_read_ahead(struct nvme_namespace_resource *ns,
									 size_t start_page_idx) {
	size_t blocks_per_page = PAGE_SIZE / ns->namespace.blocksize;
	size_t total_pages = ns->namespace.capacity / blocks_per_page;

	if (start_page_idx >= total_pages) {
		return -EINVAL;
	}

	size_t max_pages = NVME_READ_AHEAD_PAGES_COUNT;
	size_t mdts_pages =
		ns->namespace.max_transfer_size_blocks / blocks_per_page;
	if (mdts_pages > 0 && max_pages > mdts_pages) {
		max_pages = mdts_pages;
	}
	if (max_pages > total_pages - start_page_idx) {
		max_pages = total_pages - start_page_idx;
	}

	size_t count = 1;
	while (count < max_pages &&
		   pc_get_page((struct resource *)ns, start_page_idx + count, false) ==
			   NULL) {
		count++;
	}

	struct page *pages[NVME_READ_AHEAD_PAGES_COUNT] = {0};
	size_t pages_allocated = 0;
	for (pages_allocated = 0; pages_allocated < count; pages_allocated++) {
		uint64_t phys = phys_alloc(PAGE_USAGE_SHARED);
		if (phys == 0) {
			break;
		}
		pages[pages_allocated] = phys_addr_to_page(phys);
	}
	if (pages_allocated == 0) {
		return -ENOMEM;
	}
	count = pages_allocated;

	uint64_t prps[2] = {pages[0]->page_frame_number << PAGE_SHIFT, 0};
	uint64_t prp_list_phys = 0;

	if (count == 2) {
		prps[1] = pages[1]->page_frame_number << PAGE_SHIFT;
	} else if (count > 2) {
		prp_list_phys = phys_alloc(PAGE_USAGE_DMA);
		if (prp_list_phys == 0) {
			// Fall back to 2-page read
			for (size_t i = 2; i < count; i++) {
				phys_free(pages[i]->page_frame_number << PAGE_SHIFT);
			}
			count = 2;
			prps[1] = pages[1]->page_frame_number << PAGE_SHIFT;
		} else {
			uint64_t *prp_list = virt_phys_to_virt(prp_list_phys);
			for (size_t i = 1; i < count; i++) {
				prp_list[i - 1] = pages[i]->page_frame_number << PAGE_SHIFT;
			}
			prps[1] = prp_list_phys;
		}
	}

	uint64_t start_lba = start_page_idx * blocks_per_page;
	uint64_t block_count = count * blocks_per_page;
	int ret = ioread(&ns->namespace, prps, start_lba, block_count);

	if (prp_list_phys != 0) {
		phys_free(prp_list_phys);
	}

	if (ret < 0) {
		for (size_t i = 0; i < count; i++) {
			phys_free(pages[i]->page_frame_number << PAGE_SHIFT);
		}
		return ret;
	}

	for (size_t i = 0; i < count; i++) {
		if (!pa_add_page_for_index(ns->res.pc.pages, start_page_idx + i,
								   pages[i])) {
			phys_free(pages[i]->page_frame_number << PAGE_SHIFT);
		}
	}

	return 0;
}

ssize_t nvme_namespace_read(struct resource *res,
							struct resource_handle *res_handle, void *buffer,
							size_t length, off_t offset) {
	(void)res_handle;

	struct nvme_namespace_resource *ns = (struct nvme_namespace_resource *)res;
	size_t total_size = ns->namespace.capacity * ns->namespace.blocksize;

	if (offset >= total_size)
		return 0;

	if (length > total_size - offset)
		length = total_size - offset;

	if (length == 0)
		return 0;

	mutex_acquire(&ns->res.lock);

	size_t done = 0;
	int ret = 0;

	while (done < length) {
		size_t cur_off = offset + done;
		size_t page_idx = cur_off >> PAGE_SHIFT;
		size_t page_off = cur_off % PAGE_SIZE;
		size_t to_copy = MIN(length - done, PAGE_SIZE - page_off);

		struct page *cached_page = pc_get_page(res, page_idx, false);
		if (cached_page == NULL) {
			ret = nvme_namespace_read_ahead(ns, page_idx);
			if (ret < 0) {
				mutex_release(&ns->res.lock);
				return ret;
			}
			cached_page = pc_get_page(res, page_idx, false);
			if (cached_page == NULL) {
				mutex_release(&ns->res.lock);
				return -ENOMEM;
			}
		}

		uint8_t *page =
			virt_phys_to_virt(cached_page->page_frame_number << PAGE_SHIFT);

		memcpy((uint8_t *)buffer + done, page + page_off, to_copy);
		done += to_copy;
	}

	mutex_release(&ns->res.lock);
	return done > 0 ? (ssize_t)done : ret;
}

ssize_t nvme_namespace_write(struct resource *res,
							 struct resource_handle *res_handle,
							 const void *buffer, size_t length, off_t offset) {
	(void)res_handle;

	struct nvme_namespace_resource *ns = (struct nvme_namespace_resource *)res;
	size_t total_size = ns->namespace.capacity * ns->namespace.blocksize;

	if (offset >= total_size)
		return 0;

	if (length > total_size - offset)
		length = total_size - offset;

	if (length == 0)
		return 0;

	mutex_acquire(&ns->res.lock);

	size_t done = 0;
	int ret = 0;

	while (done < length) {
		size_t cur_off = offset + done;
		size_t page_idx = cur_off >> PAGE_SHIFT;
		size_t page_off = cur_off % PAGE_SIZE;
		size_t to_copy = MIN(length - done, PAGE_SIZE - page_off);

		struct page *cached_page = pc_get_page(res, page_idx, true);
		if (cached_page == NULL) {
			ret = -ENOMEM;
			break;
		}

		uint8_t *page =
			virt_phys_to_virt(cached_page->page_frame_number << PAGE_SHIFT);
		memcpy(page + page_off, (const uint8_t *)buffer + done, to_copy);

		mutex_release(&ns->res.lock);
		pc_mark_page_dirty(res, page_idx);
		mutex_acquire(&ns->res.lock);

		done += to_copy;
	}

	mutex_release(&ns->res.lock);
	return done > 0 ? (ssize_t)done : ret;
}

int nvme_namespace_read_page(struct resource *res, struct page *page,
							 size_t page_idx) {
	struct nvme_namespace_resource *ns = (struct nvme_namespace_resource *)res;

	uint64_t prps[2] = {page->page_frame_number << PAGE_SHIFT, 0};
	int ret = ioread(&ns->namespace, prps,
					 (page_idx << PAGE_SHIFT) / ns->namespace.blocksize,
					 PAGE_SIZE / ns->namespace.blocksize);

	return ret;
}

int nvme_namespace_write_page(struct resource *res, struct page *page,
							  size_t page_idx) {
	struct nvme_namespace_resource *ns = (struct nvme_namespace_resource *)res;

	uint64_t prps[2] = {page->page_frame_number << PAGE_SHIFT, 0};
	int ret = iowrite(&ns->namespace, prps,
					  (page_idx << PAGE_SHIFT) / ns->namespace.blocksize,
					  PAGE_SIZE / ns->namespace.blocksize);

	return ret;
}

static void initnamespace(struct nvmecontroller *controller, int id) {
	struct namespaceid *namespaceid = kmalloc(IDENTIFY_SIZE, 'IVMN');

	if (namespaceid == NULL) {
		return;
	}

	int ret = identify(controller, namespaceid, IDENTIFY_WHAT_NAMESPACE, id);
	if (ret < 0) {
		kprintf("nvme%d: Failed to identify namespace%d\r\n", controller->id,
				id);
		kfree(namespaceid, 'IVMN');
		return;
	}

	struct nvme_namespace_resource *namespace_res =
		resource_create(sizeof(struct nvme_namespace_resource), 'NVMN');

	if (namespace_res == NULL) {
		kprintf("nvme%d: Failed to create namespace resource\r\n");
		kfree(namespaceid, 'IVMN');
		return;
	}

	namespace_res->res.pc.pages = pa_new();
	if (namespace_res->res.pc.pages == NULL) {
		kprintf("nvme%d: Failed to create namespace resource\r\n");
		resource_unref((struct resource *)namespace_res);
		kfree(namespaceid, 'IVMN');
		return;
	}

	namespace_res->res.ops.read = nvme_namespace_read;
	namespace_res->res.ops.write = nvme_namespace_write;
	namespace_res->res.ops.read_page = nvme_namespace_read_page;
	namespace_res->res.ops.write_page = nvme_namespace_write_page;

	namespace_res->namespace.controller = controller;
	namespace_res->namespace.id = id;
	namespace_res->namespace.capacity = namespaceid->lbacapacity;

	int lbaformat = namespaceid->lbaformattedsize & 0xf;
	namespace_res->namespace.blocksize =
		1 << namespaceid->lbaformat[lbaformat].lbadatasize;

	namespace_res->namespace.max_transfer_size_blocks =
		controller->max_transfer_size / namespace_res->namespace.blocksize;

	kprintf("nvme%lun%lu: %lu blocks with %lu bytes per block\n",
			controller->id, id, namespace_res->namespace.capacity,
			namespace_res->namespace.blocksize);

	namespace_res->res.stat.st_blksize = namespace_res->namespace.blocksize;
	namespace_res->res.stat.st_blocks = namespace_res->namespace.capacity;
	namespace_res->res.stat.st_size =
		namespace_res->res.stat.st_blocks * namespace_res->res.stat.st_blksize;
	namespace_res->res.stat.st_mode = 0666 | S_IFBLK;

	char dev_name[32] = {0};
	snprintf_(dev_name, sizeof(dev_name), "nvme%dn%d", controller->id, id);
	devtmpfs_add_device((struct resource *)namespace_res, dev_name, NULL);

	partition_enumerate((struct resource *)namespace_res, dev_name);

	kfree(namespaceid, 'IVMN');
}

void nvme_pci_enum_callback(struct pci_device *dev, void *ctx) {
	(void)ctx;

	uint64_t subq = phys_alloc(PAGE_USAGE_DMA);
	if (subq == 0) {
		kprintf("nvme: Failed to allocate submission queue\r\n");
		return;
	}

	memzero(virt_phys_to_virt(subq), PAGE_SIZE);

	uint64_t compq = phys_alloc(PAGE_USAGE_DMA);
	if (compq == 0) {
		kprintf("nvme: Failed to allocate completion queue\r\n");
		return;
	}

	memzero(virt_phys_to_virt(compq), PAGE_SIZE);

	struct nvme_controller_resource *controller_res =
		resource_create(sizeof(struct nvme_controller_resource), 'CMVN');

	if (controller_res == NULL) {
		return;
	}

	controller_res->pci_dev = dev;

	if (!dev->msix_supported) {
		kprintf("nvme: This controller does not support msix??\r\n");
		return;
	}

	if (!pci_get_bar_n(dev, &controller_res->pci_bar0, 0)) {
		kprintf("nvme: Failed to get BAR0 for this controller\r\n", dev->bus,
				dev->device, dev->device_id, dev->vendor_id);
		resource_unref((struct resource *)controller_res);
		phys_free(compq);
		phys_free(subq);
		return;
	}

	if (!controller_res->pci_bar0.is_mmio) {
		kprintf("nvme: This controller does not support mmio???\r\n");
		resource_unref((struct resource *)controller_res);
		phys_free(compq);
		phys_free(subq);
		return;
	}

	uint16_t pci_cmd_ret = PCI_READ_W(controller_res->pci_dev, 0x04);

	pci_cmd_ret &= ~0b111;
	// Enable MMIO and Bus mastering.
	pci_cmd_ret |= ((1 << 0) | (1 << 1) | (1 << 2)) & 0b111;

	PCI_WRITE_W(controller_res->pci_dev, 0x04, pci_cmd_ret);

	controller_res->controller.bar0 = virt_map_mmio(
		controller_res->pci_bar0.base, controller_res->pci_bar0.size);

	if ((CAP_COMMANDSET(controller_res->controller.bar0->cap) &
		 CAP_COMMANDSET_NVM) == 0) {
		kprintf(
			"nvme: This controller doesn't support the NVM command set????\n");
		resource_unref((struct resource *)controller_res);
		phys_free(compq);
		phys_free(subq);
		return;
	}

	size_t min_page_size =
		1 << (CAP_MINPAGESIZE(controller_res->controller.bar0->cap) + 12);
	if (min_page_size > PAGE_SIZE ||
		(1 << (CAP_MAXPAGESIZE(controller_res->controller.bar0->cap) + 12)) <
			PAGE_SIZE) {
		kprintf(
			"nvme: This controller doesn't support the processor page size\n");
		resource_unref((struct resource *)controller_res);
		phys_free(compq);
		phys_free(subq);
		return;
	}

	int vmajor = VERSION_MAJOR(controller_res->controller.bar0->version);
	int vminor = VERSION_MINOR(controller_res->controller.bar0->version);
	int vpatch = VERSION_PATCH(controller_res->controller.bar0->version);

	kprintf("nvme: Found a v%d.%d.%d controller at %hhx:%hhx\n", vmajor, vminor,
			vpatch, dev->bus, dev->device);

	// reset controller
	uint32_t cc = controller_res->controller.bar0->cc;
	CC_DISABLE(cc);
	controller_res->controller.bar0->cc = cc;

	// wait for controller to reset
	while (STATUS_READY(controller_res->controller.bar0->status))
		pause();

	// minimal config

	CC_SETCOMMANDSET(cc, CC_COMMANDSET_NVM);
	CC_SETARBITRATION(cc, CC_ARBITRATION_ROUNDROBIN);
	CC_SETPAGESIZE(cc, log2(PAGE_SIZE) - 12);

	controller_res->controller.bar0->cc = cc;

	// set up admin queues
	uint32_t aqattr = 0;
	AQATTR_SETCOMPSIZE(aqattr, PAGE_SIZE / sizeof(struct compentry) - 1);
	AQATTR_SETSUBSIZE(aqattr, PAGE_SIZE / sizeof(struct subentry) - 1);

	controller_res->controller.bar0->aqattr = aqattr;

	controller_res->controller.bar0->acqbase = compq;
	controller_res->controller.bar0->asqbase = subq;

	// enable and wait for completion
	CC_ENABLE(cc);
	controller_res->controller.bar0->cc = cc;

	while (STATUS_TEST(controller_res->controller.bar0->status) == 0)
		pause();

	if (STATUS_FATAL(controller_res->controller.bar0->status)) {
		kprintf("nvme: Controller returned fatal while initializing\r\n");
		resource_unref((struct resource *)controller_res);
		phys_free(compq);
		phys_free(subq);
		return;
	}

	controller_res->controller.dbstride =
		CAP_DOORBELLSTRIDE(controller_res->controller.bar0->cap);
	controller_res->controller.maxentries =
		CAP_MAXENTRIES(controller_res->controller.bar0->cap);

	controller_res->controller.adminqueue.submission.address =
		virt_phys_to_virt(subq);
	controller_res->controller.adminqueue.submission.entrycount =
		PAGE_SIZE / sizeof(struct subentry);
	controller_res->controller.adminqueue.submission.doorbell =
		GET_DOORBELL(controller_res->controller.bar0, 0, 0,
					 controller_res->controller.dbstride);

	controller_res->controller.adminqueue.completion.address =
		virt_phys_to_virt(compq);
	controller_res->controller.adminqueue.completion.entrycount =
		PAGE_SIZE / sizeof(struct compentry);
	controller_res->controller.adminqueue.completion.doorbell =
		GET_DOORBELL(controller_res->controller.bar0, 0, 1,
					 controller_res->controller.dbstride);
	controller_res->controller.adminqueue.completion.phase = 1;

	nvme_semaphore_init(&controller_res->controller.adminqueue.queue_sem,
						QUEUEPAIR_ENTRY_COUNT);

	uint8_t vector = nvme_isr_vector++;

	controller_res->controller.id = nvme_controller_id++;

	struct thread *intr_thread =
		thread_new_interrupt((uintptr_t)nvme_interrupt_thread,
							 (uintptr_t)&controller_res->controller.adminqueue);
	nvme_queue_pairs[vector - NVME_ISR_VECTOR_START] =
		&controller_res->controller.adminqueue;

	isr_register_handler(vector, nvme_isr_handle);

	if (intr_thread == NULL) {
		kprintf(
			"nvme%d: Failed to create interrupt thread for this controller\r\n",
			controller_res->controller.id);
		return;
	}

	controller_res->controller.adminqueue.interrupt_thread = intr_thread;

	if (!pci_setup_irq(controller_res->pci_dev, 0, vector, true, false)) {
		kprintf("nvme%d: Failed to setup irq for this controller\r\n",
				controller_res->controller.id);
		thread_destroy(intr_thread);
	}

	struct controllerid *controllerid = kmalloc(IDENTIFY_SIZE, 'IMVN');
	int ret = identify(&controller_res->controller, controllerid,
					   IDENTIFY_WHAT_CONTROLLER, 0);
	if (ret < 0) {
		kprintf("nvme%d: Failed to identify controller %d\r\n", ret,
				controller_res->controller.id);
		thread_destroy(intr_thread);
	}

	// trim trailing spaces
	for (int i = 39; i >= 0 && controllerid->modelnum[i] == ' '; i--) {
		controllerid->modelnum[i] = '\0';
	}
	for (int i = 19; i >= 0 && controllerid->serialnum[i] == ' '; i--) {
		controllerid->serialnum[i] = '\0';
	}
	for (int i = 7; i >= 0 && controllerid->fwrevision[i] == ' '; i--) {
		controllerid->fwrevision[i] = '\0';
	}

	kprintf("nvme%d: NVMe controller %hhx:%hhx model %s with serial number %s "
			"running "
			"firmware version %s\r\n",
			controller_res->controller.id, dev->bus, dev->device,
			controllerid->modelnum, controllerid->serialnum,
			controllerid->fwrevision);

	controller_res->controller.max_transfer_size =
		controllerid->maxdatatransfer
			? min_page_size * (1 << controllerid->maxdatatransfer)
			: SIZE_MAX;

	ret = resetsoftwareprogress(&controller_res->controller);

	if (ret < 0) {
		kprintf(
			"nvme%d: Failed to reset software progress for the controller\r\n",
			controller_res->controller.id);
	}

	// validate SQ entry size and CQ entry size and set it on CC
	int minsqlog2 = CTLRID_QSIZE_MIN(controllerid->sqentrysize);
	int maxsqlog2 = CTLRID_QSIZE_MAX(controllerid->sqentrysize);
	int mincqlog2 = CTLRID_QSIZE_MIN(controllerid->cqentrysize);
	int maxcqlog2 = CTLRID_QSIZE_MAX(controllerid->cqentrysize);
	int sqlog2 = log2(sizeof(struct subentry));
	int cqlog2 = log2(sizeof(struct compentry));

	CC_SETCOMPENTRYSIZE(cc, log2(sizeof(struct compentry)));
	CC_SETSUBENTRYSIZE(cc, log2(sizeof(struct subentry)));
	controller_res->controller.bar0->cc = cc;

	uint32_t *namespacelist = kmalloc(IDENTIFY_SIZE, 'LNVN');
	ret = identify(&controller_res->controller, namespacelist,
				   IDENTIFY_WHAT_NAMESPACELIST, 0);
	if (ret < 0) {
		kprintf("nvme%d: Failed to identify controller %d\r\n",
				controller_res->controller.id, ret);
	}

	uint16_t n_irqs =
		(PCI_READ_W(dev, dev->msix_offset + 2) & ((1 << 11) - 1)) + 1;

	size_t iomin = MIN(n_irqs, MAX_PAIRS_PER_CONTROLLER);

	size_t iocount = 0;
	ret = allocateioqueues(&controller_res->controller, iomin, &iocount);

	if (ret < 0) {
		kprintf(
			"nvme%d: Failed to allocate io queues for the controller %d\r\n",
			controller_res->controller.id, ret);
		return;
	}

	iocount = MIN(iomin, iocount);

	kprintf("nvme%d: using %zu I/O queues\n", controller_res->controller.id,
			iocount);
	controller_res->controller.paircount = iocount;

	controller_res->controller.ioqueues =
		kmalloc(sizeof(struct queuepair) * iocount, 'QMVN');

	if (controller_res->controller.ioqueues == NULL) {
		kprintf("nvme%d: Failed to allocate io queues pairs for the controller "
				"%d\r\n",
				controller_res->controller.id, ret);
		return;
	}

	memzero(controller_res->controller.ioqueues,
			sizeof(struct queuepair) * iocount);

	for (int i = 0; i < iocount; ++i) {
		newioqueuepair(&controller_res->controller,
					   &controller_res->controller.ioqueues[i], i + 1);

		vector = nvme_isr_vector++;
		nvme_queue_pairs[vector - NVME_ISR_VECTOR_START] =
			&controller_res->controller.ioqueues[i];

		isr_register_handler(vector, nvme_isr_handle);
		if (!pci_setup_irq(controller_res->pci_dev, i + 1, vector, true,
						   false)) {
			kprintf(
				"nvme%d: Failed to setup irq for this io queue controller\r\n",
				controller_res->controller.id);
		}
	}

	controller_res->res.stat.st_mode = 0666 | S_IFCHR;

	char dev_name[32] = {0};
	snprintf_(dev_name, sizeof(dev_name), "nvme%d",
			  controller_res->controller.id);
	devtmpfs_add_device((struct resource *)controller_res, dev_name, NULL);

	for (int i = 0; i < 1024 && namespacelist[i]; i++)
		initnamespace(&controller_res->controller, namespacelist[i]);

	kfree(controllerid, 'IMVN');
	kfree(namespacelist, 'LNVN');
}

void driver_entry(struct loaded_module *module) {
	(void)module;
	pci_enumerate_device(PCI_CLASS_CODE_MASS_STORAGE_CONTROLLER, 8, 0, 0,
						 nvme_pci_enum_callback, NULL, false);
}
