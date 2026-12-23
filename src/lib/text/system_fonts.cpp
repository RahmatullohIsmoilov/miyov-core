// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-text: system font lookup.
//
//   Linux    fontconfig: family match (with generic aliases such as
//            "sans-serif") and per-character fallback (FcFontSort with the
//            character in the pattern's charset).
//   Windows  DirectWrite: the system font collection for families and
//            IDWriteFontFallback::MapCharacters for per-character fallback,
//            the same fallback Windows applications get. Only the font file
//            path is taken from DirectWrite; FreeType loads the file.
//   Other    a short list of well-known font paths.

#include "text_impl.hpp"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>

#if defined(_WIN32)
#include <windows.h>

#include <dwrite_2.h>
#elif defined(MIYOV_HAVE_FONTCONFIG)
#include "linux/fontconfig_dyn.hpp"
#endif
#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace miyov::text {

#if defined(_WIN32)

namespace {

std::wstring widen(const std::string &s) {
    if (s.empty()) {
        return std::wstring();
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(n, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string narrow(const wchar_t *s, size_t n) {
    if (n == 0) {
        return std::string();
    }
    const int len = WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(n), nullptr, 0, nullptr,
                                        nullptr);
    std::string out(static_cast<size_t>(std::max(len, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(n), out.data(), len, nullptr, nullptr);
    return out;
}

template <typename T> void release(T *&p) {
    if (p != nullptr) {
        p->Release();
        p = nullptr;
    }
}

// Shared factory and system collection, created on first use and released
// at process exit.
struct DWrite {
    std::mutex mutex;
    bool initialized = false;
    IDWriteFactory2 *factory = nullptr;
    IDWriteFontCollection *collection = nullptr;
    IDWriteFontFallback *fallback = nullptr;

    ~DWrite() {
        release(fallback);
        release(collection);
        release(factory);
    }

    bool init_locked() {
        if (initialized) {
            return factory != nullptr;
        }
        initialized = true;
        IUnknown *unknown = nullptr;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
                                       &unknown))) {
            return false;
        }
        factory = static_cast<IDWriteFactory2 *>(unknown);
        if (FAILED(factory->GetSystemFontCollection(&collection, FALSE))) {
            release(factory);
            return false;
        }
        if (FAILED(factory->GetSystemFontFallback(&fallback))) {
            fallback = nullptr; // families still work
        }
        return true;
    }
};

DWrite &dwrite() {
    static DWrite instance;
    return instance;
}

std::string family_name(IDWriteFontFamily *family) {
    IDWriteLocalizedStrings *names = nullptr;
    std::string out;
    if (SUCCEEDED(family->GetFamilyNames(&names))) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        names->FindLocaleName(L"en-us", &index, &exists);
        if (!exists) {
            index = 0;
        }
        UINT32 length = 0;
        if (SUCCEEDED(names->GetStringLength(index, &length))) {
            std::wstring buffer(length + 1, L'\0');
            if (SUCCEEDED(names->GetString(index, buffer.data(), length + 1))) {
                out = narrow(buffer.c_str(), length);
            }
        }
        names->Release();
    }
    return out;
}

// File path, face index and style of a DirectWrite font.
bool describe(IDWriteFont *font, SystemFontMatch &out) {
    IDWriteFontFace *face = nullptr;
    if (FAILED(font->CreateFontFace(&face))) {
        return false;
    }
    bool ok = false;
    UINT32 file_count = 1;
    IDWriteFontFile *file = nullptr;
    if (SUCCEEDED(face->GetFiles(&file_count, &file)) && file != nullptr) {
        const void *key = nullptr;
        UINT32 key_size = 0;
        IDWriteFontFileLoader *loader = nullptr;
        IDWriteLocalFontFileLoader *local = nullptr;
        if (SUCCEEDED(file->GetReferenceKey(&key, &key_size)) &&
            SUCCEEDED(file->GetLoader(&loader)) &&
            SUCCEEDED(loader->QueryInterface(__uuidof(IDWriteLocalFontFileLoader),
                                             reinterpret_cast<void **>(&local)))) {
            UINT32 length = 0;
            if (SUCCEEDED(local->GetFilePathLengthFromKey(key, key_size, &length))) {
                std::wstring path(length + 1, L'\0');
                if (SUCCEEDED(local->GetFilePathFromKey(key, key_size, path.data(), length + 1))) {
                    out.path = narrow(path.c_str(), length);
                    out.index = static_cast<int>(face->GetIndex());
                    out.bold = font->GetWeight() >= DWRITE_FONT_WEIGHT_SEMI_BOLD;
                    out.italic = font->GetStyle() != DWRITE_FONT_STYLE_NORMAL;
                    IDWriteFontFamily *family = nullptr;
                    if (SUCCEEDED(font->GetFontFamily(&family))) {
                        out.family = family_name(family);
                        family->Release();
                    }
                    ok = true;
                }
            }
        }
        release(local);
        release(loader);
        file->Release();
    }
    face->Release();
    return ok;
}

std::string generic_to_windows(const std::string &folded) {
    if (folded == "sans-serif" || folded == "system-ui" || folded == "sans" ||
        folded == "ui-sans-serif") {
        return "Segoe UI";
    }
    if (folded == "serif") {
        return "Times New Roman";
    }
    if (folded == "monospace" || folded == "ui-monospace") {
        return "Consolas";
    }
    if (folded == "emoji") {
        return "Segoe UI Emoji";
    }
    if (folded == "cursive") {
        return "Comic Sans MS";
    }
    if (folded == "fantasy") {
        return "Impact";
    }
    return std::string();
}

// The minimal IDWriteTextAnalysisSource MapCharacters needs: one string.
class TextSource final : public IDWriteTextAnalysisSource {
  public:
    explicit TextSource(std::wstring text) : text_(std::move(text)) {}
    virtual ~TextSource() = default;
    TextSource(const TextSource &) = delete;
    TextSource &operator=(const TextSource &) = delete;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSource)) {
            *out = static_cast<IDWriteTextAnalysisSource *>(this);
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    // Lives on the stack for the duration of MapCharacters.
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 position, const WCHAR **text,
                                                UINT32 *length) override {
        if (position >= text_.size()) {
            *text = nullptr;
            *length = 0;
        } else {
            *text = text_.c_str() + position;
            *length = static_cast<UINT32>(text_.size()) - position;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 position, const WCHAR **text,
                                                    UINT32 *length) override {
        if (position == 0 || position > text_.size()) {
            *text = nullptr;
            *length = 0;
        } else {
            *text = text_.c_str();
            *length = position;
        }
        return S_OK;
    }
    DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override {
        return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32, UINT32 *length,
                                            const WCHAR **locale) override {
        *length = static_cast<UINT32>(text_.size());
        *locale = L"";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32, UINT32 *length,
                                                    IDWriteNumberSubstitution **sub) override {
        *length = static_cast<UINT32>(text_.size());
        *sub = nullptr;
        return S_OK;
    }

  private:
    std::wstring text_;
};

} // namespace

bool system_find_family(const std::string &family, uint32_t weight, bool italic,
                        SystemFontMatch &out) {
    DWrite &dw = dwrite();
    std::lock_guard<std::mutex> lock(dw.mutex);
    if (!dw.init_locked()) {
        return false;
    }
    std::string name = generic_to_windows(fold_family(family));
    if (name.empty()) {
        name = family;
    }
    const std::wstring wide = widen(name);
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(dw.collection->FindFamilyName(wide.c_str(), &index, &exists)) || !exists) {
        return false;
    }
    IDWriteFontFamily *fam = nullptr;
    if (FAILED(dw.collection->GetFontFamily(index, &fam))) {
        return false;
    }
    IDWriteFont *font = nullptr;
    bool ok = false;
    if (SUCCEEDED(fam->GetFirstMatchingFont(static_cast<DWRITE_FONT_WEIGHT>(weight),
                                            DWRITE_FONT_STRETCH_NORMAL,
                                            italic ? DWRITE_FONT_STYLE_ITALIC
                                                   : DWRITE_FONT_STYLE_NORMAL,
                                            &font))) {
        ok = describe(font, out);
        font->Release();
    }
    fam->Release();
    return ok;
}

bool system_find_fallback(uint32_t codepoint, uint32_t weight, bool italic,
                          const std::string &preferred_family, bool emoji, SystemFontMatch &out) {
    (void)emoji; // DirectWrite's fallback already maps emoji to Segoe UI Emoji (COLR)
    DWrite &dw = dwrite();
    std::lock_guard<std::mutex> lock(dw.mutex);
    if (!dw.init_locked() || dw.fallback == nullptr) {
        return false;
    }
    std::wstring text;
    if (codepoint >= 0x10000U) {
        const uint32_t v = codepoint - 0x10000U;
        text.push_back(static_cast<wchar_t>(0xD800U + (v >> 10U)));
        text.push_back(static_cast<wchar_t>(0xDC00U + (v & 0x3FFU)));
    } else {
        text.push_back(static_cast<wchar_t>(codepoint));
    }
    TextSource source(text);
    std::string base = generic_to_windows(fold_family(preferred_family));
    if (base.empty()) {
        base = preferred_family;
    }
    const std::wstring base_wide = widen(base);
    UINT32 mapped_length = 0;
    IDWriteFont *font = nullptr;
    FLOAT scale = 1.0f;
    const HRESULT hr = dw.fallback->MapCharacters(
        &source, 0, static_cast<UINT32>(text.size()), dw.collection,
        base_wide.empty() ? nullptr : base_wide.c_str(), static_cast<DWRITE_FONT_WEIGHT>(weight),
        italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        &mapped_length, &font, &scale);
    if (FAILED(hr) || font == nullptr) {
        return false;
    }
    const bool ok = describe(font, out);
    font->Release();
    return ok;
}

// DirectWrite's factory is a process-wide shared object: nothing to release.
void system_fonts_retain() {}
void system_fonts_release() {}

#else

namespace {

bool file_exists(const char *path) {
    struct stat st {};
    return stat(path, &st) == 0;
}

const char *const kSansPaths[] = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
};

// A sans-serif font at a usual place, for systems without fontconfig.
bool well_known_sans(const std::string &family, SystemFontMatch &out) {
    const std::string folded = fold_family(family);
    if (folded != "sans-serif" && folded != "system-ui" && folded != "sans") {
        return false;
    }
    for (const char *path : kSansPaths) {
        if (file_exists(path)) {
            out.path = path;
            out.index = 0;
            return true;
        }
    }
    return false;
}

} // namespace

#if defined(MIYOV_HAVE_FONTCONFIG)

namespace {

std::mutex &fc_mutex() {
    static std::mutex m;
    return m;
}

// Our own FcConfig (not the process-wide default one, which other code in
// the process may use): loaded on first lookup, destroyed with the last
// text context.
FcConfig *g_fc_config = nullptr;
uint32_t g_fc_refs = 0;

FcConfig *fc_config_locked() {
    if (g_fc_config == nullptr && dyn::fontconfig.load()) {
        g_fc_config = FcInitLoadConfigAndFonts();
    }
    return g_fc_config;
}

bool is_generic_name(const std::string &folded) {
    return folded == "sans-serif" || folded == "serif" || folded == "monospace" ||
           folded == "system-ui" || folded == "sans" || folded == "emoji" || folded == "cursive" ||
           folded == "fantasy" || folded == "ui-monospace" || folded == "ui-sans-serif";
}

void add_style(FcPattern *pattern, uint32_t weight, bool italic) {
    FcPatternAddInteger(pattern, FC_WEIGHT, FcWeightFromOpenType(static_cast<int>(weight)));
    FcPatternAddInteger(pattern, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcPatternAddBool(pattern, FC_SCALABLE, FcTrue);
}

bool read_match(FcPattern *font, SystemFontMatch &out) {
    FcChar8 *file = nullptr;
    if (FcPatternGetString(font, FC_FILE, 0, &file) != FcResultMatch || file == nullptr) {
        return false;
    }
    int index = 0;
    FcPatternGetInteger(font, FC_INDEX, 0, &index);
    FcChar8 *family = nullptr;
    FcPatternGetString(font, FC_FAMILY, 0, &family);
    int weight = FC_WEIGHT_REGULAR;
    FcPatternGetInteger(font, FC_WEIGHT, 0, &weight);
    int slant = FC_SLANT_ROMAN;
    FcPatternGetInteger(font, FC_SLANT, 0, &slant);
    FcBool scalable = FcTrue;
    FcPatternGetBool(font, FC_SCALABLE, 0, &scalable);
    if (scalable == FcFalse) {
        return false;
    }
    out.path = reinterpret_cast<const char *>(file);
    out.index = index & 0xFFFF; // upper bits select a named instance
    out.family = family != nullptr ? reinterpret_cast<const char *>(family) : std::string();
    out.bold = weight >= FC_WEIGHT_DEMIBOLD;
    out.italic = slant != FC_SLANT_ROMAN;
    return true;
}

bool is_color_font(FcPattern *font) {
#ifdef FC_COLOR
    FcBool color = FcFalse;
    return FcPatternGetBool(font, FC_COLOR, 0, &color) == FcResultMatch && color == FcTrue;
#else
    (void)font;
    return false;
#endif
}

// COLR color fonts are outline fonts and always work; bitmap-only color
// fonts (CBDT/sbix PNG strikes, which fontconfig marks color but not
// outline) need the libpng build (MIYOV_WITH_PNG_GLYPHS).
bool usable_font(FcPattern *font) {
#if defined(MIYOV_HAVE_PNG_GLYPHS)
    (void)font;
    return true;
#else
    if (!is_color_font(font)) {
        return true;
    }
    FcBool outline = FcFalse;
    FcPatternGetBool(font, FC_OUTLINE, 0, &outline);
    return outline != FcFalse;
#endif
}

} // namespace

void system_fonts_retain() {
    std::lock_guard<std::mutex> lock(fc_mutex());
    ++g_fc_refs;
}

void system_fonts_release() {
    std::lock_guard<std::mutex> lock(fc_mutex());
    if (g_fc_refs > 0 && --g_fc_refs == 0 && g_fc_config != nullptr) {
        FcConfigDestroy(g_fc_config);
        g_fc_config = nullptr;
    }
}

bool system_find_family(const std::string &family, uint32_t weight, bool italic,
                        SystemFontMatch &out) {
    std::lock_guard<std::mutex> lock(fc_mutex());
    FcConfig *config = fc_config_locked();
    if (config == nullptr) {
        return well_known_sans(family, out);
    }
    FcPattern *pattern = FcPatternCreate();
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8 *>(family.c_str()));
    add_style(pattern, weight, italic);
    FcConfigSubstitute(config, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result = FcResultNoMatch;
    FcPattern *match = FcFontMatch(config, pattern, &result);
    FcPatternDestroy(pattern);
    if (match == nullptr) {
        return false;
    }
    bool ok = false;
    const std::string folded = fold_family(family);
    bool family_ok = is_generic_name(folded);
    FcChar8 *name = nullptr;
    for (int i = 0; !family_ok && FcPatternGetString(match, FC_FAMILY, i, &name) == FcResultMatch;
         ++i) {
        family_ok = fold_family(reinterpret_cast<const char *>(name)) == folded;
    }
    if (family_ok) {
        ok = read_match(match, out);
    }
    FcPatternDestroy(match);
    return ok;
}

bool system_find_fallback(uint32_t codepoint, uint32_t weight, bool italic,
                          const std::string &preferred_family, bool emoji, SystemFontMatch &out) {
    std::lock_guard<std::mutex> lock(fc_mutex());
    FcConfig *config = fc_config_locked();
    if (config == nullptr) {
        return false;
    }
    FcPattern *pattern = FcPatternCreate();
    if (emoji) {
        // fontconfig's "emoji" generic family (Noto Color Emoji, Twemoji,
        // ...), and color fonts first.
        FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8 *>("emoji"));
#ifdef FC_COLOR
        FcPatternAddBool(pattern, FC_COLOR, FcTrue);
#endif
    }
    if (!preferred_family.empty()) {
        FcPatternAddString(pattern, FC_FAMILY,
                           reinterpret_cast<const FcChar8 *>(preferred_family.c_str()));
    }
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8 *>("sans-serif"));
    FcCharSet *charset = FcCharSetCreate();
    FcCharSetAddChar(charset, codepoint);
    FcPatternAddCharSet(pattern, FC_CHARSET, charset);
    add_style(pattern, weight, italic);
    FcConfigSubstitute(config, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result = FcResultNoMatch;
    FcFontSet *set = FcFontSort(config, pattern, FcFalse, nullptr, &result);
    FcPatternDestroy(pattern);
    FcCharSetDestroy(charset);
    bool ok = false;
    if (set != nullptr) {
        // Emoji: a color font covering the character wins over a
        // monochrome one ranked higher; otherwise take the first that covers.
        for (int pass = emoji ? 0 : 1; pass < 2 && !ok; ++pass) {
            for (int i = 0; i < set->nfont && !ok; ++i) {
                FcPattern *font = set->fonts[i];
                FcCharSet *cs = nullptr;
                if (FcPatternGetCharSet(font, FC_CHARSET, 0, &cs) != FcResultMatch || cs == nullptr ||
                    FcCharSetHasChar(cs, codepoint) == FcFalse || !usable_font(font) ||
                    (pass == 0 && !is_color_font(font))) {
                    continue;
                }
                ok = read_match(font, out);
            }
        }
        FcFontSetDestroy(set);
    }
    return ok;
}

#else // neither DirectWrite nor fontconfig

bool system_find_family(const std::string &family, uint32_t, bool, SystemFontMatch &out) {
    return well_known_sans(family, out);
}

bool system_find_fallback(uint32_t, uint32_t, bool, const std::string &, bool, SystemFontMatch &) {
    return false;
}

void system_fonts_retain() {}
void system_fonts_release() {}

#endif
#endif // _WIN32

} // namespace miyov::text
