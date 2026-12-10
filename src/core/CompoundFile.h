#pragma once
#include "Project.h"
namespace qianzou {
using Bytes = std::vector<uint8_t>;
struct CompoundEntry {
    String name;
    bool storage = true;
    std::array<uint8_t, 16> clsid{};
    Bytes data;
    std::vector<CompoundEntry> children;
    CompoundEntry &folder(String name);
    void stream(String name, Bytes data);
};
void writeCompound(const File &, const CompoundEntry &);
} // namespace qianzou
