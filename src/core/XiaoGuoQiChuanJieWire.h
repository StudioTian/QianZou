#pragma once
#include <juce_core/juce_core.h>
#include <stdexcept>

namespace qianzou::wire {
enum Command : int32_t {
    scan = 1,
    load,
    audio,
    settings,
    state,
    editor,
    quit,
    reply,
    failure,
    audition,
    stop,
    health,
    ready
};
constexpr int frames = 256;
struct Packet {
    Command command;
    juce::MemoryBlock bytes;
};
inline void transfer(juce::NamedPipe &pipe, void *data, size_t size, int timeout, bool writing) {
    auto deadline = juce::Time::getMillisecondCounterHiRes() + timeout;
    for (size_t done = 0; done < size;) {
        int left =
            timeout < 0 ? -1 : std::max(0, (int)std::ceil(deadline - juce::Time::getMillisecondCounterHiRes()));
        auto *next = static_cast<char *>(data) + done;
        int count = (int)std::min<size_t>(65536, size - done);
        int n = writing ? pipe.write(next, count, left) : pipe.read(next, count, left);
        if (n <= 0)
            throw std::runtime_error("Plugin process disconnected or timed out");
        done += n;
    }
}
inline void send(juce::NamedPipe &pipe, Command cmd, const void *data, size_t size, int timeout) {
    if (size > 32 * 1024 * 1024)
        throw std::runtime_error("Plugin packet exceeds 32 MiB");
    int32_t header[]{cmd, (int32_t)size};
    transfer(pipe, header, sizeof(header), timeout, true);
    transfer(pipe, const_cast<void *>(data), size, timeout, true);
}
inline Packet read(juce::NamedPipe &pipe, int timeout) {
    int32_t h[2]{};
    transfer(pipe, h, sizeof(h), timeout, false);
    if (h[0] < scan || h[0] > ready || h[1] < 0 || h[1] > 32 * 1024 * 1024)
        throw std::runtime_error("Invalid plugin packet");
    Packet m{(Command)h[0], juce::MemoryBlock((size_t)h[1])};
    transfer(pipe, m.bytes.getData(), h[1], timeout, false);
    return m;
}
inline void json(juce::NamedPipe &p, Command cmd, const juce::var &value, int timeout) {
    auto s = juce::JSON::toString(value, true);
    send(p, cmd, s.toRawUTF8(), s.getNumBytesAsUTF8(), timeout);
}
inline juce::var decode(const Packet &p) {
    return juce::JSON::fromString(juce::String::fromUTF8((const char *)p.bytes.getData(), (int)p.bytes.getSize()));
}
} // namespace qianzou::wire
