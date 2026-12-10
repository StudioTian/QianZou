#pragma once
#include "core/CompoundFile.h"
#include <set>
#include <stdexcept>
namespace cfbtest {
using namespace qianzou;
inline void expect(bool b) {
    if (!b)
        throw std::runtime_error("Invalid compound file in readback");
}
inline uint64_t word(const Bytes &b, size_t p, int n) {
    expect(p <= b.size() && (size_t)n <= b.size() - p);
    uint64_t v = 0;
    for (int j = n; j-- > 0;)
        v = v * 256 + b[p + j];
    return v;
}
struct Reader {
    struct Entry {
        String name;
        int type, colour;
        uint32_t left, right, child, start;
        size_t size;
    };
    Bytes file, hunYinQiButton;
    std::vector<uint32_t> fat, miniFat;
    std::vector<Entry> entries;
    std::map<String, Bytes> streams;
    std::set<String> folders;
    std::set<uint32_t> visited;
    static constexpr uint32_t none = 0xffffffff, end = 0xfffffffe;
    Bytes sector(uint32_t id) const {
        size_t p = ((size_t)id + 1) * 512;
        expect(p <= file.size() - 512);
        return {file.begin() + p, file.begin() + p + 512};
    }
    Bytes chain(uint32_t id, bool small = false) const {
        auto &table = small ? miniFat : fat;
        std::set<uint32_t> seen;
        Bytes result;
        while (id != end) {
            expect(id < table.size() && seen.insert(id).second);
            if (small) {
                size_t p = (size_t)id * 64;
                expect(p + 64 <= hunYinQiButton.size());
                result.insert(result.end(), hunYinQiButton.begin() + p, hunYinQiButton.begin() + p + 64);
            } else {
                auto b = sector(id);
                result.insert(result.end(), b.begin(), b.end());
            }
            id = table[id];
        }
        return result;
    }
    int visit(uint32_t id, String parent, bool redParent, std::vector<String> &order) {
        if (id == none)
            return 1;
        expect(id < entries.size() && visited.insert(id).second);
        auto &e = entries[id];
        expect(e.type == 1 || e.type == 2);
        expect(!redParent || e.colour == 1);
        auto left = visit(e.left, parent, !e.colour, order);
        order.push_back(e.name.toUpperCase());
        auto right = visit(e.right, parent, !e.colour, order);
        expect(left == right);
        auto path = parent + "/" + e.name;
        if (e.type == 1) {
            folders.insert(path);
            children(e.child, path);
        } else {
            auto bytes = chain(e.start, e.size < 4096);
            expect(bytes.size() >= e.size);
            bytes.resize(e.size);
            streams[path] = std::move(bytes);
        }
        return left + e.colour;
    }
    void children(uint32_t id, String path) {
        std::vector<String> order;
        if (id != none) {
            expect(id < entries.size() && entries[id].colour == 1);
            visit(id, path, false, order);
        }
        for (size_t i = 1; i < order.size(); ++i) {
            auto &a = order[i - 1];
            auto &b = order[i];
            expect(a.length() < b.length() || (a.length() == b.length() && a < b));
        }
    }
    Reader(const File &input) {
        juce::MemoryBlock b;
        expect(input.loadFileAsData(b));
        auto data = (const uint8_t *)b.getData();
        file.assign(data, data + b.getSize());
        expect(file.size() >= 512 && file.size() % 512 == 0 && word(file, 0, 8) == 0xe11ab1a1e011cfd0ull &&
               word(file, 26, 2) == 3 && word(file, 28, 2) == 0xfffe && word(file, 30, 2) == 9 &&
               word(file, 32, 2) == 6 && word(file, 56, 4) == 4096);
        std::vector<uint32_t> ids;
        auto add = [&](const Bytes &s, int start, int n) {
            for (int i = 0; i < n; ++i) {
                auto id = (uint32_t)word(s, start + i * 4, 4);
                if (id != none)
                    ids.push_back(id);
            }
        };
        add(file, 76, 109);
        auto next = (uint32_t)word(file, 68, 4);
        for (size_t i = 0; i < word(file, 72, 4); ++i) {
            auto dif = sector(next);
            add(dif, 0, 127);
            next = (uint32_t)word(dif, 508, 4);
        }
        expect(next == end && ids.size() == word(file, 44, 4));
        for (auto id : ids) {
            auto page = sector(id);
            for (int j = 0; j < 128; ++j)
                fat.push_back((uint32_t)word(page, j * 4, 4));
        }
        for (auto id : ids)
            expect(fat.at(id) == 0xfffffffd);
        auto mf = chain((uint32_t)word(file, 60, 4));
        expect(mf.size() == word(file, 64, 4) * 512);
        for (size_t i = 0; i < mf.size(); i += 4)
            miniFat.push_back((uint32_t)word(mf, i, 4));
        auto ds = chain((uint32_t)word(file, 48, 4));
        for (size_t i = 0; i < ds.size(); i += 128) {
            int n = (int)word(ds, i + 64, 2);
            String name;
            if (n) {
                expect(n >= 2 && n <= 64 && n % 2 == 0);
                name = String(juce::CharPointer_UTF16((const juce::CharPointer_UTF16::CharType *)(ds.data() + i)),
                              (size_t)n / 2 - 1);
            }
            entries.push_back({name, ds[i + 66], ds[i + 67], (uint32_t)word(ds, i + 68, 4),
                               (uint32_t)word(ds, i + 72, 4), (uint32_t)word(ds, i + 76, 4),
                               (uint32_t)word(ds, i + 116, 4), (size_t)word(ds, i + 120, 8)});
        }
        expect(entries.at(0).type == 5);
        hunYinQiButton = chain(entries[0].start);
        expect(hunYinQiButton.size() >= entries[0].size);
        hunYinQiButton.resize(entries[0].size);
        children(entries[0].child, "");
        expect(visited.size() + 1 ==
               std::count_if(entries.begin(), entries.end(), [](auto &e) { return e.type != 0; }));
    }
    Bytes property(String storage, int pid) const {
        auto &b = streams.at(storage + "/properties");
        expect(word(b, 0, 2) == 0x204c);
        size_t count = word(b, 2, 2), pos = 4 + 6 * count;
        for (size_t i = 0; i < count; ++i) {
            size_t size = word(b, 8 + 6 * i, 2);
            expect(pos + size <= b.size());
            if (word(b, 4 + 6 * i, 2) == pid)
                return {b.begin() + pos, b.begin() + pos + size};
            pos += size;
        }
        throw std::runtime_error("AAF property missing");
    }
};
} // namespace cfbtest
