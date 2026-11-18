#include "cfx.h"
#include <windows.h>
#include <new>

void* cfxSymbol(const char* dll, const char* mangled)
{
    HMODULE m = GetModuleHandleA(dll);   // never LoadLibrary: if FiveM has not loaded it, we do not want it
    return m ? (void*)GetProcAddress(m, mangled) : nullptr;
}

// fwEvent<> layout, read out of FiveM's own inlined Connect (see texoverride src/core/cfx.cpp):
//   fwEvent  { callback* head; size_t nextCookie; }
//   callback { std::function<bool()> fn; callback* next; int order; size_t cookie; }  0x58 bytes
struct CfxEventNode
{
    std::function<bool()> fn;
    CfxEventNode* next;
    int order;
    int pad;
    size_t cookie;
};

static_assert(sizeof(std::function<bool()>) == 0x40, "std::function layout no longer matches FiveM's fwEvent node");
static_assert(sizeof(CfxEventNode) == 0x58, "fwEvent callback node is 0x58 bytes in FiveM");

struct CfxEvent
{
    CfxEventNode* head;
    volatile LONG64 nextCookie;
};

bool cfxConnect(void* fwEventObject, std::function<bool()> fn)
{
    if (!fwEventObject) return false;
    auto* ev = (CfxEvent*)fwEventObject;
    // Process heap: FiveM frees the node (only at exit), and the UCRT's free uses this heap.
    void* mem = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(CfxEventNode));
    if (!mem) return false;
    auto* node = new (mem) CfxEventNode{ std::move(fn), nullptr, 0, 0,
                                         (size_t)InterlockedIncrement64(&ev->nextCookie) };
    // Prepend with one compare-exchange: it can only ever lose OUR node, never one of FiveM's.
    for (;;) {
        CfxEventNode* head = ev->head;
        node->next = head;
        if (InterlockedCompareExchangePointer((void* volatile*)&ev->head, node, head) == head)
            return true;
    }
}
