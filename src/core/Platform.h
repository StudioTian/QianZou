#pragma once
#include <juce_core/juce_core.h>
#if !JUCE_WINDOWS
#include <unistd.h>
#endif

namespace qianzou {
inline juce::String executableName(juce::String name) {
#if JUCE_WINDOWS
    name += ".exe";
#endif
    return name;
}
inline juce::File findSevenZip() {
    const auto path = juce::SystemStats::getEnvironmentVariable("PATH", "");
#if JUCE_WINDOWS
    auto dirs = juce::StringArray::fromTokens(path, ";", "\"");
    dirs.add(juce::SystemStats::getEnvironmentVariable("ProgramFiles", "C:/Program Files") + "/7-Zip");
#else
    auto dirs = juce::StringArray::fromTokens(path, ":", "");
    dirs.addArray(juce::StringArray{"/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/opt/7zip"});
#endif
    for (const auto &dir : dirs)
        if (juce::File::isAbsolutePath(dir))
            for (auto name : {"7z", "7zz"}) {
                auto file = juce::File(dir).getChildFile(executableName(name));
                if (!file.existsAsFile()) continue;
#if !JUCE_WINDOWS
                if (access(file.getFullPathName().toRawUTF8(), X_OK) != 0) continue;
#endif
                return file;
            }
    return {};
}
}
