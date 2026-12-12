#include "Style.h"

namespace qianzou::ui {
namespace {
bool coversChinese(const juce::Typeface::Ptr& face) {
    if (!face) return false;
    auto replacement = face->getNominalGlyphForCodepoint(U'\uFFFD');
    auto square = face->getNominalGlyphForCodepoint(U'\u25A1');
    juce::Path missing;
    face->getOutlineForGlyph(0, missing);
    for (auto c : traditionalChineseCharacters()) {
        auto glyph = face->getNominalGlyphForCodepoint(c);
        if (glyph.value_or(0) == 0 || glyph == replacement || glyph == square) return false;
        // CoreText coverage alone doesn't guarantee an outline that JUCE can draw off-screen.
        juce::Path outline;
        face->getOutlineForGlyph(static_cast<int>(*glyph), outline);
        if (outline.getBounds().isEmpty() || outline == missing) return false;
    }
    auto probeFont = juce::Font(juce::FontOptions(face).withFallbackEnabled(false).withPointHeight(48.f));
    auto shape = [&](const String& text) {
        juce::GlyphArrangement run;
        run.addLineOfText(probeFont, text, 0.f, 0.f);
        juce::Path path;
        if (run.getNumGlyphs() != 1) return path;
        auto glyph = static_cast<juce::uint32>(run.getGlyph(0).getGlyphIndex());
        if (glyph == 0 || glyph == replacement || glyph == square) return path;
        run.createPath(path);
        if (path.getBounds().isEmpty()) return juce::Path{};
        path.scaleToFit(0.f, 0.f, 1.f, 1.f, true);
        return path;
    };
    auto voice = shape("聲"_js), track = shape("軌"_js);
    return !voice.isEmpty() && !track.isEmpty() && voice != track;
}

juce::Typeface::Ptr namedChineseFace(const String& family, int weight) {
#if JUCE_MAC
    const auto styles = juce::Font::findAllTypefaceStyles(family);
    if (styles.isEmpty()) return {};
    String style = weight == juce::Font::bold ? "Bold" : "Regular";
    if (weight == juce::Font::bold && !styles.contains(style, true) && styles.contains("Semibold", true))
        style = "Semibold";
    auto face = juce::Typeface::createSystemTypefaceFor(juce::Font(juce::FontOptions(family, style, 14.f)));
    if (!face || !face->getNominalGlyphForCodepoint(U'聲').value_or(0)) return {};
    // A named JUCE CoreText face carries the requested name. The cascade returns its native
    // family and style, including a substitution, and keeps the selected font descriptor.
    return face->createSystemFallback("聲軌"_js, "zh-TW");
#else
    return juce::Typeface::createSystemTypefaceFor(juce::Font(juce::FontOptions(family, 14.f, weight)));
#endif
}

} // namespace

juce::Typeface::Ptr resolveChineseFace(bool bold, std::span<const char* const> candidates) {
#if JUCE_WINDOWS
    static constexpr const char* families[] = {"Microsoft JhengHei UI", "Microsoft JhengHei"};
#elif JUCE_MAC
    static constexpr const char* families[] = {"PingFang TC", ".PingFang TC", "Heiti TC", "Apple LiSung",
                                           "LiSong Pro", "Songti TC", "Hiragino Sans", "Arial Unicode MS"};
#else
    static constexpr const char* families[] = {"Noto Sans CJK TC", "Noto Sans TC", "Noto Sans CJK JP",
        "Noto Sans CJK SC", "Source Han Sans TW", "WenQuanYi Zen Hei", "Droid Sans Fallback"};
#endif
    if (candidates.empty()) candidates = families;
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
        auto face = namedChineseFace(family, weight);
        if (coversChinese(face)) return face;
        // JUCE's Linux family scan skips .ttc files. Fontconfig can return a face inside one.
        if (!fallback) fallback = systemFallback();
        if (*fallback && (*fallback)->getName().equalsIgnoreCase(family)) return *fallback;
    }
    return *fallback;
}

namespace {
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
