#pragma once
#include "Core.h"
namespace qianzou {
String resolveLanguage(String choice, String systemLanguage);
void setLanguage(String choice);
String activeLanguage();
const String& traditionalChineseCharacters();
// Called at presentation boundaries. File names, user text, JSON and DAW identifiers stay verbatim.
String displayText(const String &);
// Translate the complete template before inserting verbatim {0} ... {9} arguments.
String displayMessage(const String &pattern, const StringArray &arguments);
String displayHtml(const String &, const StringArray &verbatim);
String modelNotice();
bool hasTranslation(const String &locale, const String &key);
String translatedLabel(const String &locale, const String &key);
} // namespace qianzou
