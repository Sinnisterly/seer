// A caught stack overflow must not make the next one fatal.
#include <loathe/guard.hpp>

#include <cstdio>

static int depth(volatile int n)
{
    volatile char pad[512];
    pad[n % 512] = 1;
    return n < 0 ? 0 : depth(n + 1) + pad[n % 512];
}

int main()
{
    for (int i = 0; i < 3; i++) {
        auto g = loathe::guarded([] { depth(0); });
        printf("overflow %d: %s\n", i, g.ok ? "not caught" : "caught");
        fflush(stdout);
        if (g.ok) return 1;
    }
    return 0;
}
