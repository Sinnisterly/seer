#pragma once
// Code that makes an IL2CPP method return zero at once. IL2CPP methods are plain
// C++ functions: the Microsoft x64 convention, cdecl on x86.
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace loathe::engines {

// Address is a ref return: it gets the address of zeroed storage, never null.
enum class SkipReturn { Nothing, Integer, Wide, Floating, Struct, Address };

// size is the struct's size for Struct and the storage address for Address.
inline std::vector<uint8_t> skip_code(SkipReturn kind, uintptr_t size = 0)
{
    constexpr bool x64 = sizeof(void*) == 8;
    std::vector<uint8_t> out;
    auto add = [&](std::initializer_list<uint8_t> bytes) { out.insert(out.end(), bytes); };
    auto imm = [&](uintptr_t value, size_t n) {
        for (size_t i = 0; i < n; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    };
    // Structs of 1, 2, 4 or 8 bytes come back in registers, others in a buffer the caller passes.
    if (kind == SkipReturn::Struct && (size == 1 || size == 2 || size == 4)) kind = SkipReturn::Integer;
    if (kind == SkipReturn::Struct && size == 8) kind = SkipReturn::Wide;
    switch (kind) {
    case SkipReturn::Nothing: break;
    case SkipReturn::Integer: add({ 0x31, 0xC0 }); break;            // xor eax, eax
    case SkipReturn::Wide:
        add({ 0x31, 0xC0 });
        if (!x64) add({ 0x31, 0xD2 });                               // xor edx, edx
        break;
    case SkipReturn::Floating:
        if (x64) add({ 0x0F, 0x57, 0xC0 });                          // xorps xmm0, xmm0
        else add({ 0xD9, 0xEE });                                    // fldz
        break;
    case SkipReturn::Address:
        if (x64) out.push_back(0x48);
        out.push_back(0xB8);                                         // mov rax/eax, address
        imm(size, sizeof(void*));
        break;
    case SkipReturn::Struct:
        // Only volatile registers, so nothing needs saving.
        if (x64) {
            add({ 0x48, 0x89, 0xC8, 0xBA });                         // mov rax, rcx; mov edx, size
            imm(size, 4);
            add({ 0xFF, 0xCA, 0xC6, 0x04, 0x10, 0x00, 0x75, 0xF8 }); // dec edx; mov byte [rax+rdx], 0; jnz
        } else {
            add({ 0x8B, 0x44, 0x24, 0x04, 0xB9 });                   // mov eax, [esp+4]; mov ecx, size
            imm(size, 4);
            add({ 0x49, 0xC6, 0x04, 0x08, 0x00, 0x75, 0xF9 });       // dec ecx; mov byte [eax+ecx], 0; jnz
        }
        break;
    }
    out.push_back(0xC3);                                             // ret
    return out;
}

// The length of the function starting at code, from its unwind entry. 0 for a leaf and on x86.
inline size_t unwind_size(uintptr_t code)
{
#ifdef _WIN64
    DWORD64 base = 0;
    if (auto* entry = RtlLookupFunctionEntry(code, &base, nullptr); entry && base + entry->BeginAddress == code)
        return entry->EndAddress - entry->BeginAddress;
#endif
    return 0;
}

// Bytes that belong to the function at code. next is the closest method above it, or 0.
inline size_t method_room(uintptr_t code, uintptr_t next)
{
    if (size_t size = unwind_size(code)) return size;
    // A leaf has no unwind entry. Functions are aligned to 16, so it owns at least this much.
    size_t room = 16 - code % 16;
    if (next > code) room = std::min<size_t>(room, next - code);
    return room;
}

// The bytes to write at code: the body itself, or a jump to a copy of it when it
// does not fit. Empty when not even a jump fits. The copy is never freed, since
// a thread may be inside it.
inline std::vector<uint8_t> skip_patch(uintptr_t code, const std::vector<uint8_t>& body, size_t room)
{
    if (body.size() <= room) return body;
    if (room < 5) return {};
    void* stub = nullptr;
#ifdef _WIN64
    // A jump reaches 2 GB either way.
    const uintptr_t near_code = code & ~uintptr_t(0xFFFF);
    for (uintptr_t step = 0x10000; !stub && step < 0x70000000; step += 0x10000) {
        if (near_code > step) stub = VirtualAlloc(reinterpret_cast<void*>(near_code - step), body.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!stub) stub = VirtualAlloc(reinterpret_cast<void*>(near_code + step), body.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
#else
    stub = VirtualAlloc(nullptr, body.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#endif
    if (!stub) return {};
    std::memcpy(stub, body.data(), body.size());
    DWORD old = 0;
    if (!VirtualProtect(stub, body.size(), PAGE_EXECUTE_READ, &old)) return {};
    FlushInstructionCache(GetCurrentProcess(), stub, body.size());
    const auto rel = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(stub) - (code + 5));
    std::vector<uint8_t> jump{ 0xE9, 0, 0, 0, 0 };
    std::memcpy(jump.data() + 1, &rel, 4);
    return jump;
}

}
