#include "CompoundFile.h"
#include <stdexcept>
namespace qianzou {
CompoundEntry &CompoundEntry::folder(String n) {
    children.push_back({n});
    return children.back();
}
void CompoundEntry::stream(String n, Bytes bytes) { children.push_back({n, false, {}, std::move(bytes)}); }
namespace {
constexpr uint32_t freeId = 0xffffffff, endId = 0xfffffffe, fatId = 0xfffffffd, difatId = 0xfffffffc;
void putAt(Bytes &b, size_t pos, uint64_t word, int size) {
    for (int n = 0; n < size; ++n)
        b[pos + n] = uint8_t(word >> (8 * n));
}
struct Dir {
    const CompoundEntry *entry;
    uint32_t left = freeId, right = freeId, child = freeId, start = endId;
    bool red = false;
    size_t size = 0;
};
struct Compound {
    std::vector<Dir> dir;
    std::vector<uint32_t> fat, miniFat;
    Bytes body, hunYinQiButton;
    uint32_t tree(const std::vector<uint32_t> &ids, int first, int last, int depth, int redLevel) {
        if (first >= last)
            return freeId;
        int mid = (first + last) / 2;
        auto id = ids[mid];
        auto &d = dir[id];
        d.red = depth == redLevel;
        d.left = tree(ids, first, mid, depth + 1, redLevel);
        d.right = tree(ids, mid + 1, last, depth + 1, redLevel);
        return id;
    }
    uint32_t collect(const CompoundEntry &node) {
        uint32_t id = (uint32_t)dir.size();
        dir.push_back({&node});
        std::vector<uint32_t> ids;
        for (auto &c : node.children)
            ids.push_back(collect(c));
        auto name = [&](uint32_t i) { return dir[i].entry->name.toUpperCase(); };
        std::sort(ids.begin(), ids.end(), [&](uint32_t a, uint32_t b) {
            auto x = name(a), y = name(b);
            return x.length() == y.length() ? x < y : x.length() < y.length();
        });
        int redLevel = 0;
        for (int m = (int)ids.size() - 1; m >= 0; m = m / 2 - 1)
            ++redLevel;
        dir[id].child = tree(ids, 0, (int)ids.size(), 0, redLevel);
        return id;
    }
    static uint32_t allocate(Bytes &dst, std::vector<uint32_t> &links, int unit, const Bytes &bytes) {
        if (bytes.empty())
            return endId;
        uint32_t start = (uint32_t)links.size(), count = (uint32_t)((bytes.size() + unit - 1) / unit);
        for (uint32_t i = 0; i < count; ++i)
            links.push_back(i + 1 < count ? start + i + 1 : endId);
        dst.insert(dst.end(), bytes.begin(), bytes.end());
        dst.resize(links.size() * unit);
        return start;
    }
    static Bytes words(const std::vector<uint32_t> &w) {
        Bytes b((w.size() + 127) / 128 * 512, 255);
        for (size_t i = 0; i < w.size(); ++i)
            putAt(b, i * 4, w[i], 4);
        return b;
    }
    void write(const File &path, const CompoundEntry &root) {
        collect(root);
        for (auto &d : dir)
            if (!d.entry->storage) {
                auto &data = d.entry->data;
                d.size = data.size();
                d.start = d.size < 4096 ? allocate(hunYinQiButton, miniFat, 64, data) : allocate(body, fat, 512, data);
            }
        dir[0].size = hunYinQiButton.size();
        dir[0].start = allocate(body, fat, 512, hunYinQiButton);
        auto mf = words(miniFat);
        uint32_t miniStart = allocate(body, fat, 512, mf);
        Bytes directory((dir.size() + 3) / 4 * 512);
        for (size_t i = 0; i < dir.size(); ++i) {
            auto &d = dir[i];
            auto &e = *d.entry;
            size_t p = i * 128;
            auto chars = e.name.toUTF16();
            size_t units = chars.sizeInBytes() / 2;
            if (units > 32 || units <= 1)
                throw std::runtime_error("Invalid compound directory name");
            for (size_t j = 0; j < units; ++j)
                putAt(directory, p + j * 2, chars.getAddress()[j], 2);
            putAt(directory, p + 64, units * 2, 2);
            directory[p + 66] = i == 0 ? 5 : e.storage ? 1 : 2;
            directory[p + 67] = d.red ? 0 : 1;
            putAt(directory, p + 68, d.left, 4);
            putAt(directory, p + 72, d.right, 4);
            putAt(directory, p + 76, d.child, 4);
            std::copy(e.clsid.begin(), e.clsid.end(), directory.begin() + p + 80);
            putAt(directory, p + 116, e.storage && i != 0 ? 0 : d.start, 4);
            putAt(directory, p + 120, d.size, 8);
        }
        uint32_t dirStart = allocate(body, fat, 512, directory), base = (uint32_t)fat.size(), nf = 0, nd = 0;
        for (;;) {
            uint32_t f = (base + nf + nd + 127) / 128, d = f > 109 ? (f - 109 + 126) / 127 : 0;
            if (f == nf && d == nd)
                break;
            nf = f;
            nd = d;
        }
        Bytes header(512);
        uint8_t sig[] = {0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1};
        std::copy_n(sig, 8, header.begin());
        putAt(header, 24, 0x3e, 2);
        putAt(header, 26, 3, 2);
        putAt(header, 28, 0xfffe, 2);
        putAt(header, 30, 9, 2);
        putAt(header, 32, 6, 2);
        putAt(header, 44, nf, 4);
        putAt(header, 48, dirStart, 4);
        putAt(header, 56, 4096, 4);
        putAt(header, 60, miniStart, 4);
        putAt(header, 64, mf.size() / 512, 4);
        putAt(header, 68, nd ? base + nf : endId, 4);
        putAt(header, 72, nd, 4);
        for (uint32_t j = 0; j < 109; ++j)
            putAt(header, 76 + 4 * j, j < nf ? base + j : freeId, 4);
        fat.insert(fat.end(), nf, fatId);
        fat.insert(fat.end(), nd, difatId);
        auto f = words(fat);
        body.insert(body.end(), f.begin(), f.end());
        for (uint32_t i = 0; i < nd; ++i) {
            Bytes d(512, 255);
            for (uint32_t j = 0; j < 127; ++j) {
                uint32_t k = 109 + 127 * i + j;
                if (k < nf)
                    putAt(d, 4 * j, base + k, 4);
            }
            putAt(d, 508, i + 1 < nd ? base + nf + i + 1 : endId, 4);
            body.insert(body.end(), d.begin(), d.end());
        }
        auto out = path.createOutputStream();
        if (!out || !out->write(header.data(), 512) || !out->write(body.data(), body.size()))
            throw std::runtime_error("Cannot write compound file");
        out->flush();
        if (out->getStatus().failed())
            throw std::runtime_error("Incomplete compound file");
    }
};
} // namespace
void writeCompound(const File &path, const CompoundEntry &root) { Compound{}.write(path, root); }
} // namespace qianzou
