#ifndef MEM_H
#define MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *l, const void *r, size_t n);
void *memmove(void *d, const void *s, size_t n);
char *strncpy(char *restrict d, const char *restrict s, size_t n);
char *strcpy(char *restrict d, const char *restrict s);
int strcmp(const char *l, const char *r);
int strncmp(const char *_l, const char *_r, size_t n);
char *strcat(char *restrict dest, const char *restrict src);
size_t strlen(const char *s);
char *ltoa(int64_t value, char *str, int base);
char *ultoa(uint64_t value, char *str, int base);
int64_t atol(const char *string);
char *strtok_r(char *restrict s, const char *restrict sep, char **restrict p);
size_t strspn(const char *s, const char *c);
char *strpbrk(const char *s, const char *b);
void strrev(char *str);

void qsort(void *base, size_t nmemb, size_t size,
		   int (*compar)(const void *, const void *));

static inline void *memzero(void *d, size_t n) {
	return memset(d, 0, n);
}

#endif
