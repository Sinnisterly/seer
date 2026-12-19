#pragma once
// Runs code that might crash (calling an unknown function, poking a bad pointer)
// and turns the crash into a false return instead of taking the game down.
#include <cstdint>
#include <string>

namespace loathe {

struct GuardResult
{
    bool ok = true;
    uint32_t code = 0;     // exception code when ok is false
    uintptr_t where = 0;   // faulting address
};

GuardResult guarded(void (*fn)(void*), void* ctx);

template <class F> GuardResult guarded(F&& f)
{
    return guarded([](void* p) { (*static_cast<F*>(p))(); }, &f);
}

std::string exception_name(uint32_t code);
void guard_init();  // installs the handler; the runtime calls it at start

}
