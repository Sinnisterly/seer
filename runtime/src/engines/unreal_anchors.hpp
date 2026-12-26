#pragma once
// Another way to the object and name tables: the engine's own error and config texts.
// The code next to them uses the tables, so their addresses are among its globals.
#include "engines/common.hpp"
#include "loathe/image.hpp"

#include <windows.h>

#include <set>
#include <string>
#include <vector>

namespace loathe::engines {

inline bool writable(uintptr_t at)
{
    MEMORY_BASIC_INFORMATION m{};
    return VirtualQuery(reinterpret_cast<void*>(at), &m, sizeof m) && m.State == MEM_COMMIT &&
           (m.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

// Where a table could start: the writable globals that code using one of these texts touches,
// or calls into, and the few bytes before each, since code often reads a field and not the start.
inline std::vector<uintptr_t> anchor_slots(const std::vector<std::string>& texts)
{
    const auto exe = scan::module();
    const auto img = exe ? Image::open(*exe) : nullptr;
    if (!img) return {};

    std::vector<uintptr_t> starts;
    for (const auto& text : texts) {
        scan::Pattern plain;  // from UE4.23 on, the name table's texts are not wide
        for (char c : text) plain.bytes.push_back(static_cast<unsigned char>(c));
        for (uintptr_t hit : scan::find(plain, img->data(), 8)) starts.push_back(hit);
        scan::Pattern p;
        for (char c : text) p.bytes.push_back(static_cast<unsigned char>(c)), p.bytes.push_back(0);
        for (uintptr_t hit : scan::find(p, img->data(), 8)) {
            uintptr_t start = hit;  // code points at the start of the whole text
            for (wchar_t c = 0; hit - start < 512 && mem::read(start - 2, &c, 2) && c;) start -= 2;
            starts.push_back(start);
            if (start != hit) starts.push_back(hit);  // another text can end right before this one
        }
    }
    if (starts.empty()) return {};

    std::set<uintptr_t> out, functions, called;
    const auto read = [&](uintptr_t begin, uintptr_t end, bool calls) {
        for (const auto& i : img->decode_range(begin, end, 1 << 14)) {
            if (calls && i.is_call && i.branch && img->in_code(*i.branch)) called.insert(*i.branch);
            if (!i.mem_target || !img->contains(*i.mem_target) || !writable(*i.mem_target)) continue;
            for (uintptr_t back = 0; back <= 0x40; back += 4) out.insert((*i.mem_target & ~uintptr_t(3)) - back);
        }
    };
    for (const auto& [_, refs] : img->code_refs(starts, 16))
        for (uintptr_t ref : refs) {
            if (auto f = img->func_of(ref)) functions.insert(*f);
            read(ref, ref + 0x400, true);  // compilers split functions, and func_end only knows the first piece
        }
    for (uintptr_t f : functions)
        if (auto end = img->func_end(f)) read(f, *end, true);
    int left = 512;  // functions, far more than real code next to these texts reaches
    for (uintptr_t f : called)
        if (auto end = img->func_end(f); end && left-- > 0) read(f, *end, false);
    return { out.begin(), out.end() };
}

}
