// Example game module: hooks Player.TakeDamage and halves the damage.
// The target comes from offsets.json, so this keeps working after the
// function moves in an update (the runtime heals it before this runs).
#include <atomic>

#include <loathe/sdk.hpp>

namespace {

struct Player;
using TakeDamageFn = int (*)(Player*, int);
TakeDamageFn g_original = nullptr;
std::atomic<int> g_hits{ 0 };

int take_damage(Player* p, int amount)
{
    int n = ++g_hits;
    if (n <= 3) loathe::log::info("Example", "TakeDamage({}) hooked, passing {}", amount, amount / 2);
    return g_original(p, amount / 2);
}

}

LOATHE_ON_READY("example-native")
{
    uintptr_t at = loathe::targets::address("Player.TakeDamage");
    if (!at) {
        loathe::log::warn("Example", "Player.TakeDamage is broken, the damage hook stays off");
        return;
    }
    if (loathe::hooks::create("Player.TakeDamage (half damage)", at, &take_damage, &g_original))
        loathe::hooks::enable("Player.TakeDamage (half damage)");
}
