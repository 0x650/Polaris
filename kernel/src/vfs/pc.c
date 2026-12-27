#include <klibc/mem.h>
#include <locks/mutex.h>
#include <mm/virt.h>
#include <sched/event.h>
#include <vfs/pc.h>

#define DIRTY_FLUSH_THRESHOLD 30

static struct mutex wb_lock = {0};
static llist_t dirty_resources = {0};
static size_t total_dirty_pages = 0;
static struct event wb_event = {0};
static struct event synced_event = {0};

struct page *pc_get_page(struct resource *res, size_t page_idx, bool create) {
	struct page *p = pa_get_page_for_index(res->pc.pages, page_idx);
	if (p != NULL || !create) {
		return p;
	}

	bool zeroed = false;
	uint64_t phys = phys_alloc_zeroed(PAGE_USAGE_SHARED, &zeroed);
	if (phys == 0) {
		return NULL;
	}

	p = phys_addr_to_page(phys);

	if (!pa_add_page_for_index(res->pc.pages, page_idx, p)) {
		phys_free(phys);
		return NULL;
	}

	if (res->ops.read_page != NULL) {
		if (res->ops.read_page(res, p, page_idx) < 0) {
			phys_free(phys);
			return NULL;
		}
	} else if (!zeroed) {
		memzero(virt_phys_to_virt(phys), PAGE_SIZE);
	}

	return p;
}

[[gnu::used, gnu::retain]]
void pc_mark_page_dirty(struct resource *res, size_t page_idx) {
	if (res->ops.write_page == NULL) {
		return;
	}

	struct page_array_node *node =
		pa_get_page_node_for_index(res->pc.pages, page_idx);

	if (node == NULL) {
		return;
	}

	if (node->dirty) {
		return;
	}

	mutex_acquire(&res->lock);

	node->dirty = 1;

	llist_push_back(&res->pc.dirty_pages, &node->d_links);
	res->pc.dirty_page_count++;

	mutex_acquire(&wb_lock);
	__atomic_add_fetch(&total_dirty_pages, 1, __ATOMIC_SEQ_CST);

	if (!res->is_dirty) {
		res->is_dirty = true;
		resource_ref(res); // Prevent resource from being freed before flush
		llist_push_back(&dirty_resources, &res->d_links);
	}

	mutex_release(&res->lock);

	bool should_wake = (total_dirty_pages >= DIRTY_FLUSH_THRESHOLD);
	mutex_release(&wb_lock);

	if (should_wake) {
		event_trigger(&wb_event);
	}
}

int pc_flush_resource(struct resource *res) {
	if (res->ops.write_page == NULL) {
		return 0;
	}

	int ret = 0;

	for (;;) {
		mutex_acquire(&res->lock);
		llist_node_t *node = llist_pop_front(&res->pc.dirty_pages);
		if (node == NULL) {
			mutex_release(&res->lock);
			break;
		}

		struct page_array_node *page_node =
			CONTAINER_OF(node, struct page_array_node, d_links);
		size_t idx = page_node->index;

		res->pc.dirty_page_count--;

		page_node->dirty = 0;
		mutex_release(&res->lock);

		mutex_acquire(&wb_lock);
		if (__atomic_load_n(&total_dirty_pages, __ATOMIC_ACQUIRE) > 0) {
			__atomic_sub_fetch(&total_dirty_pages, 1, __ATOMIC_SEQ_CST);
		}
		mutex_release(&wb_lock);

		ret = res->ops.write_page(res, page_node->page, idx);
	}

	return ret;
}

void pc_dirty_page_writer_thread(void) {
	for (;;) {
		event_reset(&wb_event);

		mutex_acquire(&wb_lock);
		llist_node_t *node = llist_pop_front(&dirty_resources);
		struct resource *res = NULL;
		if (node != NULL) {
			res = CONTAINER_OF(node, struct resource, d_links);
			res->is_dirty = false;
		}
		mutex_release(&wb_lock);

		if (res == NULL) {
			event_trigger(&synced_event);
			event_wait(&wb_event);
			continue;
		}

		pc_flush_resource(res);
		resource_unref(res);
	}
}

void syscall_sync(void *ctx) {
	(void)ctx;
	mutex_acquire(&wb_lock);
	event_reset(&synced_event);
	mutex_release(&wb_lock);

	event_trigger(&wb_event);
	event_wait(&synced_event);
}
