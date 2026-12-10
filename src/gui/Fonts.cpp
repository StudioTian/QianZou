#include "Style.h"

namespace qianzou::ui {
namespace {
bool coversChinese(const juce::Typeface::Ptr& face) {
    if (!face) return false;
    // Last-resort fonts can map a whole Unicode block to the same box.
    if (face->getNominalGlyphForCodepoint(U'聲') == face->getNominalGlyphForCodepoint(U'軌')) return false;
    auto replacement = face->getNominalGlyphForCodepoint(U'\uFFFD');
    auto square = face->getNominalGlyphForCodepoint(U'\u25A1');
    for (auto c : traditionalChineseCharacters()) {
        auto glyph = face->getNominalGlyphForCodepoint(c);
        if (glyph.value_or(0) == 0 || glyph == replacement || glyph == square) return false;
    }
    return true;
}

juce::Typeface::Ptr resolveChineseFace(bool bold) {
#if JUCE_WINDOWS
    constexpr const char* candidates[] = {"Microsoft JhengHei UI", "Microsoft JhengHei"};
#elif JUCE_MAC
    constexpr const char* candidates[] = {"PingFang TC"};
#else
    constexpr const char* candidates[] = {"Noto Sans CJK TC", "Noto Sans TC", "Noto Sans CJK JP",
        "Noto Sans CJK SC", "Source Han Sans TW", "WenQuanYi Zen Hei", "Droid Sans Fallback"};
#endif
    auto weight = bold ? juce::Font::bold : juce::Font::plain;
    auto systemFallback = [weight]() -> juce::Typeface::Ptr {
        auto base = juce::Font::getDefaultTypefaceForFont(juce::Font(juce::FontOptions(14.f, weight)));
        if (!base) base = juce::Typeface::findSystemTypeface();
        if (!base || coversChinese(base)) return base;
        auto face = base->createSystemFallback("聲"_js + traditionalChineseCharacters(), "zh-TW");
        return coversChinese(face) ? face : nullptr;
    };
    std::optional<juce::Typeface::Ptr> fallback;
    for (auto family : candidates) {
        auto face = juce::Typeface::createSystemTypefaceFor(juce::Font(juce::FontOptions(family, 14.f, weight)));
        if (coversChinese(face)) return face;
        // JUCE's Linux family scan skips .ttc files. Fontconfig can return a face inside one.
        if (!fallback) fallback = systemFallback();
        if (*fallback && (*fallback)->getName().equalsIgnoreCase(family)) return *fallback;
    }
    return *fallback;
}

juce::Typeface::Ptr chineseFace(bool bold) {
    if (bold) {
        static const auto face = resolveChineseFace(true);
        return face;
    }
    static const auto face = resolveChineseFace(false);
    return face;
}
} // namespace

juce::Font font(float height, bool bold, bool numeric) {
    static const auto installed = juce::Font::findAllTypefaceNames();
    auto chinese = activeLanguage() == "zh-Hant" ? chineseFace(bold) : nullptr;
    if (chinese && !(numeric && installed.contains(monoFace, true)))
        return juce::Font(juce::FontOptions(chinese).withHeight(height));

    StringArray choices;
    if (numeric) choices.add(monoFace);
    if (chinese) choices.add(chinese->getName());
#if JUCE_WINDOWS
    if (activeTheme == "Air" || activeTheme == "Graphite") choices.add("Segoe UI Variable");
    choices.addArray({"Segoe UI", "Segoe UI Variable Text", "Microsoft JhengHei UI", "Arial"});
#elif JUCE_MAC
    choices.add("Helvetica Neue");
#else
    choices.addArray({"Noto Sans", "DejaVu Sans"});
#endif
    auto primary = juce::Font::getDefaultSansSerifFontName();
    choices.add(primary);
    for (const auto& name : choices)
        if (installed.contains(name, true)) {
            primary = name;
            break;
        }
    juce::Font result(juce::FontOptions(primary, height, bold ? juce::Font::bold : juce::Font::plain));
    result.setPreferredFallbackFamilies(choices);
    return result;
}

juce::Typeface::Ptr Style::getTypefaceForFont(const juce::Font& requested) {
    if (activeLanguage() == "zh-Hant")
        if (auto face = chineseFace(requested.isBold()))
            if (requested.getTypefaceName() == juce::Font::getDefaultSansSerifFontName() ||
                requested.getTypefaceName() == face->getName())
                return face;
    return LookAndFeel_V4::getTypefaceForFont(requested);
}
} // namespace qianzou::ui
