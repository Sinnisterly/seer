// A tiny stand-in "game" for testing the proxy DLL under Wine or Windows.
// It imports version.dll like a real game, so the loader picks up our proxy from
// the exe folder. It also holds a few known functions and globals that the
// example-native offsets point at, including one signature that "broke".
#include <windows.h>

#include <cstdio>
#include <cstdlib>

struct Player
{
    void* vtable;
    char pad[8];
    int health;      // 0x10
    float speed;     // 0x14
    const char* name;// 0x18
    bool alive;      // 0x20
};

struct World
{
    void* vtable;
    Player* player;  // 0x08
};

extern "C" {
World* g_world = nullptr;
int TakeDamage(Player* p, int amount);
Player* GetPlayer();
}

#if defined(SEER_MASM_FIXTURE)
// Implemented by fixture_x64.asm.
#elif defined(__x86_64__)
// Hand written so the bytes never change between compilers.
asm(R"(
    .section .rdata,"dr"
damage_tag:
    .asciz "PLAYER_TAKE_DAMAGE"
    .text
    .globl TakeDamage
    .p2align 4
    .seh_proc TakeDamage
TakeDamage:
    push %rbx
    .seh_pushreg %rbx
    sub $0x20, %rsp
    .seh_stackalloc 32
    .seh_endprologue
    mov %rcx, %rbx
    lea damage_tag(%rip), %rax
    sub %edx, 0x10(%rbx)
    mov 0x10(%rbx), %eax
    add $0x20, %rsp
    pop %rbx
    ret
    .seh_endproc

    .globl GetPlayer
    .p2align 4
GetPlayer:
    mov g_world(%rip), %rax
    test %rax, %rax
    je 1f
    mov 0x8(%rax), %rax
1:  ret
)");
#else
extern "C" int TakeDamage(Player* p, int amount) { return p->health -= amount; }
extern "C" Player* GetPlayer() { return g_world ? g_world->player : nullptr; }
#endif

int main(int argc, char** argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 20;
    setvbuf(stdout, nullptr, _IONBF, 0);

    // Goes through the proxy's forwarded export.
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(L"C:\\windows\\system32\\kernel32.dll", &handle);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(GetModuleHandleW(L"version.dll"), path, MAX_PATH);
    printf("host: GetFileVersionInfoSizeW(kernel32) = %lu\n", size);
    printf("host: version.dll loaded from %ls\n", path);
    printf("host: Loathe_Version export = %s\n",
           GetProcAddress(GetModuleHandleW(L"version.dll"), "Loathe_Version") ? "present" : "missing");

    static Player player{ nullptr, {}, 100, 5.5f, "Hero", true };
    static World world{ nullptr, &player };
    g_world = &world;
    printf("host: player at %p, health %d\n", (void*)GetPlayer(), GetPlayer()->health);

    // Some games and launchers load a proxy DLL themselves and free it again. It must
    // stay: its threads and hooks still point into it. A second copy stands in for that.
    if (!CopyFileW(path, L"freed.dll", FALSE)) return 2;
    HMODULE copy = LoadLibraryW(L".\\freed.dll");
    if (!copy) return 3;
    FreeLibrary(copy);
    printf("host: a freed proxy is %s\n", GetModuleHandleW(L"freed.dll") ? "still loaded" : "gone");
    if (!GetModuleHandleW(L"freed.dll")) return 4;

    for (int i = 0; i < seconds * 10; i++) {
        Sleep(100);
        if (i % 10 == 0) {
            TakeDamage(&player, 3);
            if (player.health < 40) player.health = 100;
        }
    }
    printf("host: done, health %d, speed %.2f\n", player.health, player.speed);
    return size ? 0 : 1;
}
