#include <debug/debug.h>
#include <klibc/mem.h>
#include <mm/phys.h>
#include <mm/virt.h>
#include <sched/event.h>
#include <sched/sched.h>

struct page *phys_pfn_database = NULL;

struct page_list phys_free_pages_list = {0};
struct page_list phys_zeroed_pages_list = {0};

static struct event zero_page_event = {0};

#define ZEROED_PAGE_THRESHOLD 30

static struct page *phys_pop_page_from_page_list(struct page_list *list) {
	spinlock_acquire(&list->lock);
	llist_node_t *entry = llist_pop_front(&list->page_list);
	if (entry != NULL) {
		__atomic_sub_fetch(&list->count, 1, __ATOMIC_RELEASE);
	}
	spinlock_release(&list->lock);

	if (entry == NULL) {
		return NULL;
	}
	return CONTAINER_OF(entry, struct page, page_links);
}

void phys_zero_page_thread(void) {
	for (;;) {
		if (__atomic_load_n(&phys_zeroed_pages_list.count, __ATOMIC_ACQUIRE) >
			ZEROED_PAGE_THRESHOLD) {
			event_reset(&zero_page_event);
			event_wait(&zero_page_event);
		}

		struct page *p = phys_pop_page_from_page_list(&phys_free_pages_list);

		if (p == NULL) {
			continue;
		}

		memzero(virt_phys_to_virt(p->page_frame_number << PAGE_SHIFT),
				PAGE_SIZE);
		p->usage = PAGE_USAGE_ZEROED;

		spinlock_acquire(&phys_zeroed_pages_list.lock);

		llist_push_back(&phys_zeroed_pages_list.page_list, &p->page_links);
		phys_zeroed_pages_list.count++;

		spinlock_release(&phys_zeroed_pages_list.lock);
	}
}

uint64_t phys_alloc(enum page_usage usage) {
	struct page *p = phys_pop_page_from_page_list(&phys_free_pages_list);

	if (p == NULL) {
		p = phys_pop_page_from_page_list(&phys_zeroed_pages_list);

		if (p == NULL) {
			return 0;
		}
	}

	p->usage = usage;
	p->reference_count++;

	return p->page_frame_number << PAGE_SHIFT;
}

uint64_t phys_alloc_zeroed(enum page_usage usage, bool *zeroed) {
	if (zeroed == NULL) {
		return 0;
	}

	*zeroed = true;

	struct page *p = phys_pop_page_from_page_list(&phys_zeroed_pages_list);

	if (p == NULL) {
		*zeroed = false;

		p = phys_pop_page_from_page_list(&phys_free_pages_list);

		if (p == NULL) {
			return 0;
		}
	}

	p->usage = usage;
	p->reference_count++;

	return p->page_frame_number << PAGE_SHIFT;
}

void phys_free(uint64_t phys) {
	struct page *p = &phys_pfn_database[phys >> PAGE_SHIFT];

	if (p->usage == PAGE_USAGE_FREE || p->usage == PAGE_USAGE_ZEROED) {
		PANIC("Freeing a freed page? %p", phys);
	}

	if (p->usage == PAGE_USAGE_FAKE || p->usage == PAGE_USAGE_RESERVED) {
		PANIC("Freeing an invalid page? %p", phys);
	}

	p->reference_count--;

	if (p->reference_count == 0) {
		p->usage = PAGE_USAGE_FREE;
		spinlock_acquire(&phys_free_pages_list.lock);
		llist_push_front(&phys_free_pages_list.page_list, &p->page_links);
		phys_free_pages_list.count++;
		spinlock_release(&phys_free_pages_list.lock);
	}
}

void phys_ref(uint64_t phys) {
	struct page *p = &phys_pfn_database[phys >> PAGE_SHIFT];
	p->reference_count++;
}

struct page *phys_addr_to_page(uint64_t phys) {
	struct page *p = &phys_pfn_database[phys >> PAGE_SHIFT];
	return p;
}
