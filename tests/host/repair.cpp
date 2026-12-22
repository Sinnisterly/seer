// The whole repair decision, run on hand-written machine code in this exe.
#include <loathe/targets.hpp>

#include <cstdio>
#include <format>
#include <string>
#include <vector>

#include <windows.h>

using namespace loathe;
using targets::Status;

#pragma section(".fix", read, execute)
#define FIX __declspec(allocate(".fix")) alignas(16)

// mov eax, imm32; xor ecx, imm32; <op>; ret. Each case has its own op so none cross-match.
FIX const unsigned char moved[] = { 0xB8, 1, 0, 0, 0, 0x81, 0xF1, 2, 0, 0, 0, 0x0F, 0xAF, 0xC1, 0xC3, 0xCC };
FIX const unsigned char updated[] = { 0xB8, 3, 0, 0, 0, 0x81, 0xF1, 4, 0, 0, 0, 0x29, 0xC8, 0xC3, 0xCC };
FIX const unsigned char twin_right[] = { 0xB8, 3, 0, 0, 0, 0x81, 0xF1, 4, 0, 0, 0, 0x01, 0xC8, 0xC3, 0xCC };
FIX const unsigned char twin_wrong[] = { 0xB8, 1, 0, 0, 0, 0x81, 0xF1, 2, 0, 0, 0, 0x01, 0xC8, 0xC3, 0xCC };
// A wrapper at 0 that calls the function at 32.
FIX const unsigned char wrapper[48] = {
    0xB8, 5, 0, 0, 0, 0x81, 0xF1, 6, 0, 0, 0, 0xE8, 16, 0, 0, 0, 0x09, 0xC8, 0xC3, 0xCC,
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
    0x89, 0xD0, 0x21, 0xC8, 0xC3, 0xCC };
// No immediates and short, so there is no looser form of its pattern.
FIX const unsigned char plain[] = { 0x89, 0xD0, 0x29, 0xC8, 0x01, 0xC1, 0x31, 0xD2, 0xC3, 0xCC };
FIX const unsigned char shared_a[] = { 0x89, 0xD0, 0x31, 0xC8, 0x21, 0xD1, 0x09, 0xD2, 0x01, 0xC2, 0xC3, 0xCC };
FIX const unsigned char shared_b[] = { 0x89, 0xD0, 0x31, 0xC8, 0x21, 0xD1, 0x09, 0xD2, 0x29, 0xC2, 0xC3, 0xCC };

static int failed = 0;

static uint32_t rva(const void* p)
{
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
}

static json aob(const char* pattern) { return { { "kind", "aob" }, { "pattern", pattern } }; }

// "seen" far from every fixture unless a case says otherwise.
static json def(std::vector<json> anchors, uint32_t seen = 0x10)
{
    return { { "anchors", json(anchors) }, { "seen", { { "site", std::format("0x{:X}", seen) } } } };
}

static void check(const char* name, const json& d, Status want, const void* at = nullptr)
{
    auto t = targets::resolve_def("targets", name, d);
    bool ok = t.status == want && (!at || t.rva == rva(at));
    printf("%s %s: %s at 0x%X %s\n", ok ? "ok  " : "FAIL", name, targets::status_name(t.status), t.rva, t.reason.c_str());
    if (!ok) failed++;
}

#define OLD "B8 01 00 00 00 81 F1 02 00 00 00 "

int main()
{
    targets::set_policy(targets::Policy::Auto);

    check("moved", def({ aob(OLD "0F AF C1 C3") }), Status::Healed, moved);
    check("updated", def({ aob(OLD "29 C8 C3") }, rva(updated) - 0x40), Status::Healed, updated);

    check("twin", def({ aob(OLD "01 C8 C3") }), Status::Pending);
    auto both = targets::get("twin")->candidates;
    if (both.size() != 2 || both[0].rva + both[1].rva != rva(twin_right) + rva(twin_wrong)) failed++, printf("FAIL twin candidates\n");

    json sig = { { "kind", "sig" }, { "pattern", OLD "E8 ?? ?? ?? ?? 09 C8 C3" }, { "hops", json::array({ { { "callees", 1 } } }) } };
    check("hops", def({ sig }, rva(wrapper) - 0x40), Status::Healed, wrapper + 32);

    json tail = aob("21 D1 09 D2 01 C2 C3");
    tail["offset"] = -4;
    check("two_anchors", def({ aob("89 D0 31 C8 21 D1 09 D2"), tail }), Status::Healed, shared_a);
    // Listing one pattern twice must not outvote a second pattern that disagrees.
    json other = aob("09 D2 29 C2 C3");
    other["offset"] = -6;
    check("same_anchor_twice", def({ tail, tail, other }), Status::Pending);

    json one = def({ aob("89 D0 29 C8 01 C1 31 D2 C3") });
    check("one_plain_anchor", one, Status::Pending);
    one["site"] = { { "kind", "entry" }, { "verify", "89 D0 29" } };
    check("verify", one, Status::Healed, plain);

    targets::set_policy(targets::Policy::Ask);
    json ask = def({ aob(OLD "0F AF C1 C3") });
    check("ask", ask, Status::Pending);
    if (!targets::approve("ask", rva(moved))) failed++, printf("FAIL approve\n");
    else {
        ask["seen"] = { { "site", std::format("0x{:X}", rva(moved)) }, { "approved", targets::get("ask")->extra["approved"] } };
        check("approved", ask, Status::Ok, moved);
    }
    targets::set_policy(targets::Policy::Auto);

    printf("%d failed\n", failed);
    return failed ? 1 : 0;
}
