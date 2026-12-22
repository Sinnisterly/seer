#include <loathe/sdk.hpp>

namespace {
using TakeDamageFn = int (*)(void*, int);
TakeDamageFn g_original = nullptr;

int take_damage(void* self, int amount) { return g_original(self, amount / 2); }
}

LOATHE_ON_READY("my-game")
{
    uintptr_t at = loathe::targets::address("Player.TakeDamage");
    if (!at) return;  // broken: the hook stays off, the rest still works
    if (loathe::hooks::create("Half damage", at, &take_damage, &g_original))
        loathe::hooks::enable("Half damage");
}

LOATHE_ON_SHUTDOWN("my-game")
{
    // optional cleanup
}
