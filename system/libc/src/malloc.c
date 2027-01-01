#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "syscall.h"

#define ARENA     (1UL << 20)
#define MIN_SHIFT 4
#define MAX_SHIFT 16

struct hdr {
	size_t size;
	size_t large;
};

static void *bins[MAX_SHIFT + 1];
static char *arena;
static size_t arena_left;

static void *map(size_t n)
{
	long r = __syscall(SYS_mmap, 0, n, 3, 0x22, -1, 0);
	if (r < 0 && r > -4096) {
		errno = ENOMEM;
		return NULL;
	}
	return (void *)r;
}

void *malloc(size_t n)
{
	struct hdr *h;
	size_t total;
	int b;

	if (n == 0)
		n = 1;
	if (n > (1UL << MAX_SHIFT)) {
		if (n > ((size_t)-1) / 2) {
			errno = ENOMEM;
			return NULL;
		}
		total = (n + sizeof *h + 4095) & ~4095UL;
		h = map(total);
		if (!h)
			return NULL;
		h->size = total;
		h->large = 1;
		return h + 1;
	}
	for (b = MIN_SHIFT; (1UL << b) < n; b++)
		;
	if (bins[b]) {
		void *p = bins[b];
		bins[b] = *(void **)p;
		return p;
	}
	total = (1UL << b) + sizeof *h;
	if (arena_left < total) {
		arena = map(ARENA);
		if (!arena) {
			arena_left = 0;
			return NULL;
		}
		arena_left = ARENA;
	}
	h = (struct hdr *)arena;
	arena += total;
	arena_left -= total;
	h->size = b;
	h->large = 0;
	return h + 1;
}

static size_t usable(struct hdr *h)
{
	return h->large ? h->size - sizeof *h : 1UL << h->size;
}

void free(void *p)
{
	struct hdr *h;
	if (!p)
		return;
	h = (struct hdr *)p - 1;
	if (h->large) {
		__syscall(SYS_munmap, (long)h, h->size, 0, 0, 0, 0);
		return;
	}
	*(void **)p = bins[h->size];
	bins[h->size] = p;
}

void *realloc(void *p, size_t n)
{
	size_t old;
	void *q;
	if (!p)
		return malloc(n);
	if (n == 0) {
		free(p);
		return NULL;
	}
	old = usable((struct hdr *)p - 1);
	if (n <= old)
		return p;
	q = malloc(n);
	if (!q)
		return NULL;
	memcpy(q, p, old);
	free(p);
	return q;
}

void *calloc(size_t a, size_t b)
{
	void *p;
	if (b && a > ((size_t)-1) / b) {
		errno = ENOMEM;
		return NULL;
	}
	p = malloc(a * b);
	if (p)
		memset(p, 0, a * b);
	return p;
}
