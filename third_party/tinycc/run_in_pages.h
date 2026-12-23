/* Put before TinyCC's own sources by CMakeLists.txt (TCC_RUN_IN_PAGES, on for Android).
 *
 * TinyCC keeps the code it runs in memory from malloc, and makes those pages of the heap both
 * writable and executable. This gives it pages of its own from mmap instead, through the way
 * it has for Windows (VirtualAlloc), and with CONFIG_RUNMEM_RO keeps the code's pages and the
 * data's apart, so that none is ever writable and executable at once. The code's addresses are
 * then plain ones too: on ARM64 Android tags malloc's pointers in their top byte. */
#ifndef TCC_RUN_IN_PAGES_H
#define TCC_RUN_IN_PAGES_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* as tcc.h does, before the first system header */
#endif
#include <stddef.h>
#include <sys/mman.h>

#define CONFIG_RUNMEM_VIRTUALALLOC 1
#define CONFIG_RUNMEM_RO 1

#define MEM_RESERVE 0
#define MEM_COMMIT 0
#define MEM_RELEASE 0
#define PAGE_READWRITE 0

static inline void *tcc_pages_get(size_t size) {
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
#define VirtualAlloc(at, size, how, protection) tcc_pages_get(size)
#define VirtualFree(p, size, how) munmap(p, size)

#endif
