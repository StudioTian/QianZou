#include "CompoundFile.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
namespace qianzou {
namespace {
void append(Bytes &a, const Bytes &b) { a.insert(a.end(), b.begin(), b.end()); }
Bytes number(uint64_t n, int width) {
    Bytes b(width);
    for (int i = 0; i < width; ++i)
        b[i] = (uint8_t)(n >> (8 * i));
    return b;
}
Bytes str(const String &s) {
    auto p = s.toUTF16();
    auto *b = reinterpret_cast<const uint8_t *>(p.getAddress());
    return {b, b + p.sizeInBytes()};
}
Bytes guid(String text) {
    juce::MemoryBlock m;
    m.loadFromHexString(text.removeCharacters("-"));
    if (m.getSize() != 16)
        throw std::runtime_error("Invalid AAF class identifier");
    auto b = static_cast<const uint8_t *>(m.getData());
    Bytes v(b, b + 16);
    std::reverse(v.begin(), v.begin() + 4);
    std::swap(v[4], v[5]);
    std::swap(v[6], v[7]);
    return v;
}
Bytes cls(int id) {
    return guid("0d010101-0101-" + String::toHexString(id).paddedLeft('0', 2) + "00-060e-2b3402060101");
}
Bytes rational(int n, int d = 1) {
    auto a = number(n, 4);
    append(a, number(d, 4));
    return a;
}
const Bytes timeStamp = {0xd0, 0x07, 1, 1, 0, 0, 0, 0};
Bytes umid(const String &name) {
    Bytes id = {6, 10, 43, 52, 1, 1, 1, 5, 1, 1, 13, 0, 0x13, 0, 0, 0};
    auto hash = juce::SHA256(name.toRawUTF8(), name.getNumBytesAsUTF8()).getRawData();
    auto *bytes = (const uint8_t *)hash.getData();
    id.insert(id.end(), bytes, bytes + 16);
    return id;
}
struct Field {
    int pid, form;
    Bytes bytes;
};
struct Obj {
    CompoundEntry &node;
    std::vector<Field> fields;
    Obj(CompoundEntry &e, int type) : node(e) {
        auto id = cls(type);
        std::copy(id.begin(), id.end(), node.clsid.begin());
    }
    void prop(int pid, Bytes data, int form = 0x82) {
        if (data.size() > UINT16_MAX)
            throw std::runtime_error("AAF property exceeds its 16-bit length field");
        fields.push_back({pid, form, std::move(data)});
    }
    ~Obj() noexcept(false) {
        if (std::uncaught_exceptions())
            return;
        Bytes b = {'L', 0x20};
        append(b, number(fields.size(), 2));
        for (auto &f : fields) {
            append(b, number(f.pid, 2));
            append(b, number(f.form, 2));
            append(b, number(f.bytes.size(), 2));
        }
        for (auto &f : fields)
            append(b, f.bytes);
        node.stream("properties", std::move(b));
    }
    CompoundEntry &ref(int pid, String name) {
        prop(pid, str(name), 0x22);
        return node.folder(name);
    }
    void index(int pid, String base, const std::vector<Bytes> &keys, int keyPid = 0) {
        prop(pid, str(base), keyPid ? 0x3a : 0x32);
        Bytes b = number(keys.size(), 4);
        append(b, number(keys.size(), 4));
        append(b, number(0xffffffff, 4));
        if (keyPid) {
            append(b, number(keyPid, 2));
            b.push_back((uint8_t)(keys.empty() ? (keyPid == 0x4401 ? 32 : 16) : keys[0].size()));
        }
        for (size_t i = 0; i < keys.size(); ++i) {
            append(b, number(i, 4));
            if (keyPid) {
                append(b, number(1, 4));
                append(b, keys[i]);
            }
        }
        node.stream(base + " index", std::move(b));
    }
    CompoundEntry &indexed(String base, int i) { return node.folder(base + "{" + String::toHexString(i) + "}"); }
};
const Bytes sound = guid("01030202-0200-0000-060e-2b3404010101"),
            descriptive = guid("01030201-1000-0000-060e-2b3404010101");
const Bytes gainOp = guid("9d2ea894-0968-11d3-8a38-0050040ef7d2"),
            panOp = guid("9d2ea893-0968-11d3-8a38-0050040ef7d2");
const Bytes amplitude = guid("e4962321-2267-11d3-8a4c-0050040ef7d2"),
            panParam = guid("e4962322-2267-11d3-8a4c-0050040ef7d2");
const Bytes rationalId = guid("03010100-0000-0000-060e-2b3401040101"),
            int32Id = guid("01010700-0000-0000-060e-2b3401040101");
Bytes weak(const Bytes &key, int table = 0, int keyPid = 0x1b01) {
    Bytes b = number(table, 2);
    append(b, number(keyPid, 2));
    b.push_back((uint8_t)key.size());
    append(b, key);
    return b;
}
Bytes indirect(const Bytes &type, Bytes value) {
    Bytes b = {'L'};
    append(b, type);
    append(b, value);
    return b;
}
void definitions(Obj &d) {
    d.index(0x2605, "DataDefinitions-2605", {sound, descriptive}, 0x1b01);
    d.index(0x2603, "OperationDefinitions-2603", {gainOp, panOp}, 0x1b01);
    d.index(0x2604, "ParameterDefinitions-2604", {amplitude, panParam}, 0x1b01);
    for (int j = 0; j < 2; ++j) {
        {
            Obj def(d.indexed("DataDefinitions-2605", j), 0x1b);
            def.prop(0x1b01, j ? descriptive : sound);
            def.prop(0x1b02, str(j ? "DescriptiveMetadata" : "Sound"));
        }
        {
            Obj def(d.indexed("ParameterDefinitions-2604", j), 0x1d);
            def.prop(0x1b01, j ? panParam : amplitude);
            def.prop(0x1b02, str(j ? "Pan" : "Amplitude"));
            def.prop(0x1f01, weak(rationalId, 2, 5), 2);
        }
        {
            Obj def(d.indexed("OperationDefinitions-2603", j), 0x1c);
            def.prop(0x1b01, j ? panOp : gainOp);
            def.prop(0x1b02, str(j ? "MonoAudioPan" : "MonoAudioGain"));
            def.prop(0x1e01, weak(sound), 2);
            def.prop(0x1e02, {0});
            def.prop(0x1e05, number(1, 4));
        }
    }
}
void referencedPaths(CompoundEntry &root) {
    const std::vector<std::vector<int>> paths = {{2, 0x3b04, 0x2605, 0}, {2, 0x3b04, 0x2603, 0}, {1, 4, 0}};
    Bytes data = {'L'};
    append(data, number(paths.size(), 2));
    size_t count = 0;
    for (auto &path : paths)
        count += path.size();
    append(data, number(count, 4));
    for (auto &path : paths)
        for (int pid : path)
            append(data, number(pid, 2));
    root.stream("referenced properties", std::move(data));
}
void component(Obj &o, int64_t length, const Bytes &kind = sound) {
    o.prop(0x0201, weak(kind), 2);
    o.prop(0x0202, number(length, 8));
}
void source(CompoundEntry &e, int64_t length, int64_t start, const Bytes &id, int slot, int64_t fadeIn = 0,
            int64_t fadeOut = 0) {
    Obj o(e, 0x11);
    component(o, length);
    o.prop(0x1101, id);
    o.prop(0x1102, number(slot, 4));
    o.prop(0x1201, number(start, 8));
    if (fadeIn) {
        o.prop(0x1202, number(fadeIn, 8));
        o.prop(0x1203, {1});
    }
    if (fadeOut) {
        o.prop(0x1204, number(fadeOut, 8));
        o.prop(0x1205, {1});
    }
}
void mob(Obj &o, Bytes id, String name) {
    o.prop(0x4401, id);
    o.prop(0x4402, str(name));
    o.prop(0x4404, timeStamp);
    o.prop(0x4405, timeStamp);
}
void slot(Obj &o, int id, String name, int rate) {
    o.prop(0x4801, number(id, 4));
    o.prop(0x4802, str(name));
    o.prop(0x4b01, rational(rate));
    o.prop(0x4b02, number(0, 8));
}
struct AudioSlot {
    const ProjectTrack &tr;
    String name, path;
    int channel, channels;
    Bytes id;
};
void makeSource(CompoundEntry &e, const AudioSlot &a, const Project &p) {
    Obj sm(e, 0x37);
    mob(sm, a.id, a.name);
    int64_t frames = std::llround(p.duration * p.rate);
    sm.index(0x4403, "Slots-4403", {{}});
    {
        Obj s(sm.indexed("Slots-4403", 0), 0x3b);
        slot(s, 1, a.name, p.rate);
        s.prop(0x4804, number(a.channel, 4));
        source(s.ref(0x4803, "Segment-4803"), frames, 0, Bytes(32), 0);
    }
    Obj d(sm.ref(0x4701, "EssenceDescription-4701"), 0x48);
    d.prop(0x3001, rational(p.rate));
    d.prop(0x3002, number(frames, 8));
    d.prop(0x3d03, rational(p.rate));
    d.prop(0x3d07, number(a.channels, 4));
    d.prop(0x3d01, number(p.bits, 4));
    int block = a.channels * p.bits / 8;
    d.prop(0x3d0a, number(block, 2));
    d.prop(0x3d09, number(block * p.rate, 4));
    d.index(0x2f01, "Locator-2f01", {{}});
    Obj l(d.indexed("Locator-2f01", 0), 0x32);
    l.prop(0x4001, str(juce::URL(p.folder.getChildFile(a.path)).toString(true)));
}
void editSlot(CompoundEntry &e, int id, const AudioSlot &a, const Project &p) {
    Obj sl(e, 0x3b);
    slot(sl, id, a.name, p.rate);
    int64_t total = std::llround(p.duration * p.rate);
    Obj pan(sl.ref(0x4803, "Segment-4803"), 0x0a);
    auto operation = [&](Obj &group, const Bytes &op, const Bytes &parameter, double v) {
        component(group, total);
        group.prop(0x0b01, weak(op, 1), 2);
        group.index(0x0b02, "InputSegments-0b02", {{}});
        group.index(0x0b03, "Parameters-0b03", {{}});
        Obj constant(group.indexed("Parameters-0b03", 0), 0x3d);
        constant.prop(0x4c01, parameter);
        constant.prop(0x4d01, indirect(rationalId, rational(juce::roundToInt(v * 1000000), 1000000)));
    };
    double balance = a.tr.channels > 1 ? (a.name.endsWith(".L") ? std::min(1., -1. + std::max(0., a.tr.pan))
                                                                : std::max(-1., 1. + std::min(0., a.tr.pan)))
                                       : a.tr.pan;
    operation(pan, panOp, panParam, (balance + 1) * .5);
    Obj gain(pan.indexed("InputSegments-0b02", 0), 0x0a);
    operation(gain, gainOp, amplitude, a.tr.mute ? 0. : a.tr.gain * p.master);
    Obj seq(gain.indexed("InputSegments-0b02", 0), 0x0f);
    component(seq, total);
    int i = 0;
    int64_t pos = 0;
    auto gap = [&](int64_t end) {
        if (end <= pos)
            return;
        Obj filler(seq.indexed("Components-1001", i++), 0x09);
        component(filler, end - pos);
        pos = end;
    };
    for (auto c : a.tr.clips) {
        auto begin = std::llround(c.start * p.rate), end = std::llround(c.end * p.rate);
        gap(begin);
        source(seq.indexed("Components-1001", i++), end - begin, begin, a.id, 1, std::llround(c.fadeIn * p.rate),
               std::llround(c.fadeOut * p.rate));
        pos = end;
    }
    gap(total);
    seq.index(0x1001, "Components-1001", std::vector<Bytes>(i));
}
void markerSlot(CompoundEntry &e, int id, const Project &p) {
    Obj s(e, 0x39);
    s.prop(0x4801, number(id, 4));
    s.prop(0x4802, str("Parts"));
    s.prop(0x4901, rational(p.rate));
    Obj seq(s.ref(0x4803, "Segment-4803"), 0x0f);
    component(seq, std::llround(p.duration * p.rate), descriptive);
    for (size_t j = 0; j < p.markers.size(); ++j) {
        auto &m = p.markers[j];
        Obj x(seq.indexed("Components-1001", (int)j), 0x41);
        component(x, 0, descriptive);
        x.prop(0x0601, number(std::llround(m.at * p.rate), 8));
        x.prop(0x0602, str(m.name.isEmpty() ? String((int)j + 1) : m.name));
    }
    seq.index(0x1001, "Components-1001", std::vector<Bytes>(p.markers.size()));
}
} // namespace
void writeAaf(const File &path, const Project &p) {
    std::vector<AudioSlot> slots;
    for (auto &t : p.tracks)
        if ((!t.mute || t.copy) && !t.midi && t.family != "Originals")
            for (int ch = 0; ch < t.channels; ++ch) {
                bool split = t.monoPaths.size() == t.channels;
                auto name = t.name + (t.channels == 1 ? String{}
                                      : ch == 0       ? ".L"
                                      : ch == 1       ? ".R"
                                                      : "." + String(ch + 1));
                slots.push_back(
                    {t, name, split ? t.monoPaths[ch] : t.path, split ? 1 : ch + 1, split ? 1 : t.channels,
                     umid(p.folder.getFullPathName() + "/" + t.original + "/" + t.mediaHash + "/" + String(ch))});
            }
    CompoundEntry root{"Root Entry"};
    {
        Obj file(root, 0);
        auto rid = guid("b3b398a5-1c90-11d4-8053-080036210804");
        std::copy(rid.begin(), rid.end(), root.clsid.begin());
        referencedPaths(root);
        // Beta uses the built-in class scheme; an embedded class/type dictionary needs SDK interop fixtures.
        {
            Obj md(file.ref(1, "MetaDictionary-1"), 0);
            auto cid = guid("0d010101-0225-0000-060e-2b3402060101");
            std::copy(cid.begin(), cid.end(), md.node.clsid.begin());
            md.index(4, "TypeDefinitions-4", {rationalId, int32Id}, 5);
            {
                Obj integer(md.indexed("TypeDefinitions-4", 1), 0);
                auto id = guid("0d010101-0204-0000-060e-2b3402060101");
                std::copy(id.begin(), id.end(), integer.node.clsid.begin());
                integer.prop(5, int32Id);
                integer.prop(6, str("Int32"));
                integer.prop(0x000f, {4});
                integer.prop(0x0010, {1});
            }
            {
                Obj r(md.indexed("TypeDefinitions-4", 0), 0);
                auto id = guid("0d010101-020d-0000-060e-2b3402060101");
                std::copy(id.begin(), id.end(), r.node.clsid.begin());
                r.prop(5, rationalId);
                r.prop(6, str("Rational"));
                auto names = str("Numerator");
                append(names, str("Denominator"));
                r.prop(0x001d, names);
                r.prop(0x001c, str("MemberTypes-1c"), 0x12);
                Bytes refs = number(2, 4);
                append(refs, number(2, 2));
                append(refs, number(5, 2));
                refs.push_back(16);
                append(refs, int32Id);
                append(refs, int32Id);
                r.node.stream("MemberTypes-1c index", std::move(refs));
            }
        }
        Obj h(file.ref(2, "Header-2"), 0x2f);
        h.prop(0x3b01, number(0x4949, 2));
        h.prop(0x3b02, timeStamp);
        h.prop(0x3b05, {1, 1});
        h.prop(0x3b07, number(1, 4));
        h.index(0x3b06, "Identifications-3b06", {{}});
        {
            Obj i(h.indexed("Identifications-3b06", 0), 0x30);
            i.prop(0x3c01, str("QianZou"));
            i.prop(0x3c02, str("QianZou"));
            i.prop(0x3c04, str("1"));
            i.prop(0x3c05, guid("955e343a-ca2c-4e64-b378-f2efee704a84"));
            i.prop(0x3c06, timeStamp);
            i.prop(0x3c09, guid("387ac7b2-b9b1-4db5-aa4d-ebac8e374a62"));
        }
        {
            Obj d(h.ref(0x3b04, "Dictionary-3b04"), 0x22);
            definitions(d);
        }
        Obj storage(h.ref(0x3b03, "Content-3b03"), 0x18);
        auto composition = umid("composition/" + p.folder.getFullPathName());
        std::vector<Bytes> keys{composition};
        for (auto &s : slots)
            keys.push_back(s.id);
        storage.index(0x1901, "Mobs-1901", keys, 0x4401);
        {
            Obj cm(storage.indexed("Mobs-1901", 0), 0x35);
            mob(cm, composition, p.title);
            cm.index(0x4403, "Slots-4403", std::vector<Bytes>(slots.size() + (!p.markers.empty())));
            for (int i = 0; i < (int)slots.size(); ++i)
                editSlot(cm.indexed("Slots-4403", i), i + 1, slots[i], p);
            if (!p.markers.empty())
                markerSlot(cm.indexed("Slots-4403", (int)slots.size()), (int)slots.size() + 1, p);
        }
        for (int i = 0; i < (int)slots.size(); ++i)
            makeSource(storage.indexed("Mobs-1901", i + 1), slots[i], p);
    }
    writeCompound(path, root);
}
} // namespace qianzou
