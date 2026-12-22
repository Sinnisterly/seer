#include "loathe/guard.hpp"

#include <windows.h>
#include <malloc.h>

#include <format>

namespace loathe {

static bool is_fatal(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_STACK_OVERFLOW:
        return true;
    default:
        return false;
    }
}

std::string exception_name(uint32_t code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "divide by zero";
    case EXCEPTION_IN_PAGE_ERROR: return "page error";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    default: return std::format("exception 0x{:08X}", code);
    }
}

#if defined(_MSC_VER)

void guard_init() {}

GuardResult guarded(void (*fn)(void*), void* ctx)
{
    GuardResult r;
    DWORD code = 0;
    __try {
        fn(ctx);
    } __except (is_fatal(code = GetExceptionCode()) ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        r.ok = false;
        r.code = code;
    }
    // Puts the guard page back, or the next overflow ends the game. Not allowed inside the handler.
    if (r.code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
    return r;
}

#else

// GCC has no __try. A vectored handler catches the fault, moves the thread to a
// landing function on a clean stack spot, and that jumps back to guarded().
namespace {
struct Frame
{
    void* jb[5];
    GuardResult* result;
    Frame* prev;
};
thread_local Frame* t_frame = nullptr;
PVOID g_handler = nullptr;

[[noreturn]] __attribute__((noinline)) void landing()
{
    __builtin_longjmp(t_frame->jb, 1);
}

LONG CALLBACK on_exception(EXCEPTION_POINTERS* ep)
{
    Frame* f = t_frame;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (!f || !is_fatal(code)) return EXCEPTION_CONTINUE_SEARCH;
    f->result->ok = false;
    f->result->code = code;
    f->result->where = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
#if defined(_WIN64)
    ep->ContextRecord->Rsp = ((ep->ContextRecord->Rsp - 0x400) & ~uintptr_t(0xF)) - 8;
    ep->ContextRecord->Rip = reinterpret_cast<DWORD64>(&landing);
#else
    ep->ContextRecord->Esp = ((ep->ContextRecord->Esp - 0x400) & ~uintptr_t(0xF)) - 4;
    ep->ContextRecord->Eip = reinterpret_cast<DWORD>(&landing);
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}
}

void guard_init()
{
    if (!g_handler) g_handler = AddVectoredExceptionHandler(1, on_exception);
}

GuardResult guarded(void (*fn)(void*), void* ctx)
{
    guard_init();
    GuardResult r;
    Frame f{};
    f.result = &r;
    f.prev = t_frame;
    t_frame = &f;
    if (__builtin_setjmp(f.jb) == 0) fn(ctx);
    t_frame = f.prev;
    if (r.code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
    return r;
}

#endif

}
