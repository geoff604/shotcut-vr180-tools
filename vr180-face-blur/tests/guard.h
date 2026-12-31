/* guard.h - test builds only: force-included so that every heap block ends at an
 * inaccessible page, which turns any overrun or use after free into a crash. */
#ifndef FB_GUARD_H
#define FB_GUARD_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
  #define WIN32_LEAN_AND_MEAN
  #define NOMINMAX
  #include <malloc.h>
  #include <windows.h>
  #undef near
  #undef far
static inline void *guard_alloc(size_t n, size_t align) {
    const size_t page = 4096, use = (n + align - 1) / align * align, all = (use + page - 1) / page * page;
    char *p = VirtualAlloc(NULL, all + page, MEM_RESERVE, PAGE_NOACCESS);
    if (!p || !VirtualAlloc(p, all ? all : page, MEM_COMMIT, PAGE_READWRITE)) return NULL;
    if (!all) { DWORD old; VirtualProtect(p, page, PAGE_NOACCESS, &old); }
    return p + all - use;
}
static inline void guard_free(void *p) {
    MEMORY_BASIC_INFORMATION m;
    if (p && VirtualQuery(p, &m, sizeof m)) VirtualFree(m.AllocationBase, 0, MEM_RELEASE);
}
#define malloc(n)            guard_alloc((n), 16)
#define calloc(a, b)         guard_alloc((size_t)(a) * (b), 16)     /* fresh pages are zero */
#define free(p)              guard_free(p)
#define _aligned_malloc(n, a) guard_alloc((n), (a))
#define _aligned_free(p)     guard_free(p)
#endif
#endif
