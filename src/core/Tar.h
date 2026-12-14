#pragma once
#include "Core.h"
#include <functional>
#include <memory>

namespace qianzou {
inline bool isTar(const File &f) {
    return f.hasFileExtension("tar;tgz") || f.getFileName().endsWithIgnoreCase(".tar.gz");
}
std::unique_ptr<juce::InputStream> openTar(const File &);
using TarEntry = std::function<bool(String, juce::int64 size, juce::int64 offset, bool link)>;
juce::Result listTar(const File &, const TarEntry &, const Cancel &);
}
