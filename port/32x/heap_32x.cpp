/***************************************************************************
    Cannonball CD32X - operator new/delete for the SH2 (no newlib malloc: its
    sh-elf system calls are simulator traps).

    The engine allocates its objects once at start-up (video layers, track
    tables, outputs) and OHud allocates a small digit buffer that it frees
    straight away.  So: a stack.  delete of the newest block gives it back;
    any other delete is ignored (only start-up objects, never freed).
***************************************************************************/
#include <stddef.h>
#include <stdint.h>

#define HEAP_SIZE (80 * 1024)

static uint32_t gHeap[HEAP_SIZE / 4];
static uint32_t gTop = 0;                   /* in words */
uint32_t gHeapPeak = 0;                     /* bytes, for the status screen */

static void* heapAlloc(size_t n)
{
    uint32_t words = ((uint32_t)n + 3) / 4 + 1;          /* + 1 word: the block's size */
    if (gTop + words > HEAP_SIZE / 4)
        while (1) {}                                     /* out of heap: stop here */
    gHeap[gTop + words - 1] = words;                     /* size word at the END */
    void* p = &gHeap[gTop];
    gTop += words;
    if (gTop * 4 > gHeapPeak) gHeapPeak = gTop * 4;
    return p;
}

static void heapFree(void* p)
{
    if (!p || gTop == 0) return;
    uint32_t words = gHeap[gTop - 1];
    if (words <= gTop && (void*)&gHeap[gTop - words] == p)  /* the newest block */
        gTop -= words;
}

void* operator new(size_t n)              { return heapAlloc(n); }
void* operator new[](size_t n)            { return heapAlloc(n); }
void  operator delete(void* p)            { heapFree(p); }
void  operator delete[](void* p)          { heapFree(p); }
void  operator delete(void* p, size_t)    { heapFree(p); }
void  operator delete[](void* p, size_t)  { heapFree(p); }

extern "C" void __cxa_pure_virtual() { while (1) {} }

/* outils::reset_random_seed calls time(): newlib's goes to a simulator trap. The
   frame counter is as good a seed as any. */
extern volatile int32_t gFrameIndex;
extern "C" long time(long* t) { long v = gFrameIndex; if (t) *t = v; return v; }
