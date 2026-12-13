#ifndef ANON_H
#define ANON_H

#include <locks/mutex.h>
#include <mm/pa.h>

struct anon_backing {
	struct mutex lock;
	size_t ref_count;
	size_t length;
	struct page_array *pages;
};

struct anon_backing *anon_new(size_t length);

struct page *anon_get_page_for_index(struct anon_backing *anon, size_t index);

struct anon_backing *anon_clone(struct anon_backing *src);
struct page *anon_cow_page(struct anon_backing *anon, size_t index);
struct page *anon_lookup_page(struct anon_backing *anon, size_t index);
struct page *anon_cow_from_page(struct anon_backing *anon, size_t index,
								struct page *page, size_t length);

void anon_ref(struct anon_backing *anon);
void anon_unref(struct anon_backing *anon);

#endif
