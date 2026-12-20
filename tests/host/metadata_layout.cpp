#include "self/metadata_layout.hpp"
#include <iostream>
#include <string>

using namespace loathe::metadata;

static void put(std::string& s, size_t at, uint32_t n) { std::memcpy(s.data() + at, &n, 4); }

static std::string fixture(unsigned version, unsigned stride, unsigned count)
{
    const auto header = 8 + stride * count;
    std::string s(header + 8 * count, 0);
    put(s, 0, 0xFAB11BAFu);
    put(s, 4, version);
    for (unsigned i = 0; i < count; ++i) {
        put(s, 8 + i*stride, header + i*8);
        put(s, 12 + i*stride, 8);
        if (stride == 12) put(s, 16 + i*stride, 2);
    }
    return s;
}

static void reject(std::string data, std::string_view expected)
{
    try { validate(data); }
    catch (const std::runtime_error& e) {
        if (std::string_view(e.what()).find(expected) != std::string_view::npos) return;
        throw;
    }
    throw std::runtime_error("Accepted an invalid fixture");
}

int main()
{
    for (auto version : {16u, 24u, 27u, 29u, 31u, 38u, 39u, 40u}) {
        for (auto stride : {8u, 12u}) {
            auto result = validate(fixture(version, stride, 30));
            if (result.stride != stride || result.version != version || result.sections != 30) return 1;
        }
    }
    auto v39 = fixture(39, 12, 31);
    put(v39, 8 + 12*29 + 4, 0);
    put(v39, 8 + 12*29 + 8, 0);
    if (validate(v39).sections != 31) return 2;
    reject("", "truncated");
    reject(v39.substr(0, 300), "header");
    reject(v39.substr(0, v39.size()-1), "Section 30");
    reject(fixture(41, 12, 31), "Unsupported");
    auto copy = v39;
    put(copy, 0, 0);
    reject(copy, "signature");
    copy = v39;
    put(copy, 20, 380);
    reject(copy, "overlaps");
    copy = v39;
    put(copy, 12, 0xffffffffu);
    reject(copy, "Section 0");
    copy = v39;
    put(copy, 12, 0);
    reject(copy, "no data");
    std::cout << "Metadata layout regression checks passed.\n";
}
