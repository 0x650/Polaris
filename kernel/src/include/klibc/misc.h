#ifndef MISC_H
#define MISC_H

#define DIV_ROUNDUP(A, B)        \
	({                           \
		__auto_type _a_ = A;     \
		__auto_type _b_ = B;     \
		(_a_ + (_b_ - 1)) / _b_; \
	})

#define ALIGN_UP(A, B)                  \
	({                                  \
		__auto_type _a__ = A;           \
		__auto_type _b__ = B;           \
		DIV_ROUNDUP(_a__, _b__) * _b__; \
	})

#define ALIGN_DOWN(A, B)     \
	({                       \
		__auto_type _a_ = A; \
		__auto_type _b_ = B; \
		(_a_ / _b_) * _b_;   \
	})

#define SIZEOF_ARRAY(ARRAY) (sizeof(ARRAY) / sizeof(ARRAY[0]))

#define CONTAINER_OF(PTR, TYPE, MEMBER) \
	({ (TYPE *)(((uintptr_t)(PTR)) - __builtin_offsetof(TYPE, MEMBER)); })

#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

#endif