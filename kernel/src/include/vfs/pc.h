#ifndef PC_H
#define PC_H

#include <mm/pa.h>
#include <vfs/resource.h>

struct page *pc_get_page(struct resource *res, size_t page_idx, bool create);
void pc_mark_page_dirty(struct resource *res, size_t page_idx);
int pc_flush_resource(struct resource *res);

#endif
