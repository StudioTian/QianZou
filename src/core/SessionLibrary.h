#pragma once
#include "Core.h"

namespace qianzou {
struct SessionEntry {
    String alias;
    bool hidden = false, opened = false, rendered = false, valid = true;
    StringArray alternatives{"Original"}, ids{"original"};
    int active = 0;
    void bind(Session &) const;
    bool matches(const Session &, String query, bool showHidden) const;
};
SessionEntry sessionEntry(const Settings &, const Session &);
bool markSessionOpened(const Settings &, const Session &, const var &);
juce::Result renameSession(const Settings &, const Session &, String);
juce::Result hideSession(const Settings &, const Session &, bool);
juce::Result selectAlternative(const Settings &, const Session &, int);
juce::Result newAlternative(const Settings &, const Session &, String);
juce::Result restartAlternative(const Settings &, const Session &);
String suggestSessionName(const Settings &, const Session &);
double pickerTempo(const Settings &, const Session &);
File sessionCache(const Settings &, const Session &);
String renderTitle(const Session &);
juce::Result removeSession(const Settings &, const Session &, juce::int64 &freed, File &backup);
juce::Result savePortableSession(const File &, const Settings &, const Session &);
juce::Result openPortableSession(const File &, const Settings &, File &library, File &source);
}
