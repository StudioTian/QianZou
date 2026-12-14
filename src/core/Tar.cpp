#include "Tar.h"
#include <cstddef>
#include <memory>
#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

namespace qianzou {
std::unique_ptr<juce::InputStream> openTar(const File &file) {
    auto in = file.createInputStream();
    if (!in || file.hasFileExtension("tar")) return in;
    return std::make_unique<juce::GZIPDecompressorInputStream>(in.release(), true,
        juce::GZIPDecompressorInputStream::gzipFormat);
}
namespace {
juce::int64 number(std::string_view field, int base) {
    auto start = field.find_first_not_of(' ');
    if (start == field.npos) return -1;
    field.remove_prefix(start);
    auto end = field.find_first_of(std::string_view(" \0", 2));
    auto digits = field.substr(0, end);
    juce::int64 n = -1;
    auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), n, base);
    return parsed.ec == std::errc{} && parsed.ptr == digits.data() + digits.size() ? n : -1;
}
String fieldText(std::string_view bytes) {
    bytes = bytes.substr(0, bytes.find('\0'));
    return String::fromUTF8(bytes.data(), static_cast<int>(bytes.size()));
}
bool pax(std::string_view data, String &path, juce::int64 &size) {
    while (!data.empty()) {
        auto space = data.find(' ');
        if (space == data.npos) return false;
        auto count = number(data.substr(0, space), 10);
        if (count <= 0 || static_cast<size_t>(count) > data.size() ||
            static_cast<size_t>(count) <= space + 2 || data[size_t(count)-1] != '\n') return false;
        auto record = data.substr(space+1, size_t(count)-space-2);
        if (record.starts_with("path=")) path = fieldText(record.substr(5));
        if (record.starts_with("size=") && (size = number(record.substr(5), 10)) < 0) return false;
        data.remove_prefix(size_t(count));
    }
    return true;
}
} // namespace
juce::Result listTar(const File &file, const TarEntry &add, const Cancel &cancel) {
    using juce::Result;
    auto in = openTar(file);
    if (!in) return Result::fail("Cannot open TAR archive");
    std::array<char, 512> block;
    String longName;
    juce::int64 overrideSize = -1;
    while (in->read(block.data(), int(block.size())) == int(block.size())) {
        if (cancel && cancel()) return Result::fail("Cancelled");
        if (std::all_of(block.begin(), block.end(), [](char c) { return c == 0; })) return Result::ok();
        std::string_view header(block.data(), block.size());
        int sum = 0;
        for (size_t i = 0; i < block.size(); ++i)
            sum += i >= 148 && i < 156 ? ' ' : static_cast<unsigned char>(block[i]);
        if (sum != number(header.substr(148, 8), 8)) return Result::fail("Invalid TAR header checksum");
        char type = block[156];
        bool extension = type == 'x' || type == 'g' || type == 'L' || type == 'K';
        auto size = !extension && overrideSize >= 0 ? overrideSize : number(header.substr(124, 12), 8);
        auto offset = in->getPosition();
        if (size < 0 || size > std::numeric_limits<juce::int64>::max() - offset - 511)
            return Result::fail("Invalid TAR member size");
        if (extension) {
            if (size > (1 << 20)) return Result::fail("TAR extended header exceeds 1 MiB");
            std::string metadata(size_t(size), '\0');
            if (in->read(metadata.data(), int(size)) != size) return Result::fail("Truncated TAR extended header");
            if (type == 'L') longName = fieldText(metadata);
            if (type == 'x' && !pax(metadata, longName, overrideSize)) return Result::fail("Invalid TAR extended header");
        } else {
            String name = fieldText(header.substr(0, 100));
            if (header.substr(257, 6) == std::string_view("ustar\0", 6)) {
                auto prefix = fieldText(header.substr(345, 155));
                if (prefix.isNotEmpty()) name = prefix + "/" + name;
            }
            if (longName.isNotEmpty()) name = longName;
            while (name.startsWith("./")) name = name.substring(2);
            if (!add(name, size, offset, type != '0' && type != '\0')) return Result::fail("Unsafe or ambiguous TAR member");
            longName.clear();
            overrideSize = -1;
        }
        auto next = offset + ((size + 511) / 512) * 512;
        while (in->getPosition() < next) {
            if (cancel && cancel()) return Result::fail("Cancelled");
            auto target = std::min<juce::int64>(next, in->getPosition() + (1 << 20));
            if (!in->setPosition(target) || in->getPosition() != target) return Result::fail("Truncated TAR member");
        }
    }
    return Result::fail("Truncated TAR archive");
}
}
