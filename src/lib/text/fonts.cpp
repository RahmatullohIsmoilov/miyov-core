// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-text: font files, faces and fallback chains.
//
// A Face is one face of one font file, shared by every vx_font of a context.
// Its FreeType face rasterizes glyphs (one FT_Size per pixel size) and its
// HarfBuzz face shapes with HarfBuzz's own OpenType functions, so shaping
// never touches FreeType state. A vx_font is an ordered list of faces: the
// families of its chain first, then system fallback faces appended the
// first time a character needs one.

#include "text_impl.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>

#include FT_TRUETYPE_TABLES_H
#include FT_SIZES_H
#include <hb-ot.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vexel::text {

// ---- lookup trace ----------------------------------------------------------------
//
// VEXEL_FONT_TRACE=1 prints every system font lookup (family or fallback
// character), the face it loaded and how long it took, to stderr. Lookups
// run on the thread that shapes text, inside a frame, so this names the
// frames that paid for one.

namespace {

bool font_trace_on() {
    static const int enabled = [] {
        char *env = nullptr;
#if defined(_MSC_VER)
        size_t len = 0;
        if (_dupenv_s(&env, &len, "VEXEL_FONT_TRACE") != 0) {
            env = nullptr;
        }
#else
        env = std::getenv("VEXEL_FONT_TRACE");
#endif
        const int on = env != nullptr && env[0] != '\0' && std::strcmp(env, "0") != 0 ? 1 : 0;
#if defined(_MSC_VER)
        std::free(env);
#endif
        return on;
    }();
    return enabled != 0;
}

using TraceClock = std::chrono::steady_clock;

double ms_since(TraceClock::time_point t0) {
    return std::chrono::duration<double, std::milli>(TraceClock::now() - t0).count();
}

void trace_lookup(const char *kind, const std::string &what, uint32_t weight, bool italic, double ms,
                  const SystemFontMatch *match) {
    std::fprintf(stderr, "font lookup: %-8s %-12s weight %u%s %7.2f ms -> %s\n", kind, what.c_str(), weight,
                 italic ? " italic" : "", ms, match != nullptr ? match->path.c_str() : "(none)");
    std::fflush(stderr);
}

std::string codepoint_name(uint32_t cp) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "U+%04X", cp);
    return buf;
}

} // namespace

// ---- FontData ------------------------------------------------------------------

FontData::~FontData() {
#if defined(_WIN32)
    if (mapping_ != nullptr) {
        UnmapViewOfFile(data_);
        CloseHandle(static_cast<HANDLE>(mapping_));
    }
#else
    if (mapping_ != nullptr) {
        munmap(mapping_, size_);
    }
#endif
}

std::shared_ptr<FontData> FontData::from_memory(const void *data, size_t size) {
    auto out = std::make_shared<FontData>();
    const auto *bytes = static_cast<const uint8_t *>(data);
    out->owned_.assign(bytes, bytes + size);
    out->data_ = out->owned_.data();
    out->size_ = out->owned_.size();
    return out;
}

std::shared_ptr<FontData> FontData::map_file(const std::string &path_utf8) {
#if defined(_WIN32)
    const int wide_len =
        MultiByteToWideChar(CP_UTF8, 0, path_utf8.c_str(), -1, nullptr, 0);
    if (wide_len <= 0) {
        return nullptr;
    }
    std::wstring wide(static_cast<size_t>(wide_len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path_utf8.c_str(), -1, wide.data(), wide_len);
    HANDLE file = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        static_cast<unsigned long long>(size.QuadPart) > (1ULL << 31)) {
        CloseHandle(file);
        return nullptr;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file);
    if (mapping == nullptr) {
        return nullptr;
    }
    void *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr) {
        CloseHandle(mapping);
        return nullptr;
    }
    auto out = std::make_shared<FontData>();
    out->mapping_ = mapping;
    out->data_ = static_cast<const uint8_t *>(view);
    out->size_ = static_cast<size_t>(size.QuadPart);
    return out;
#else
    const int fd = ::open(path_utf8.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return nullptr;
    }
    struct stat st {};
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > (1LL << 31)) {
        ::close(fd);
        return nullptr;
    }
    void *view = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (view == MAP_FAILED) {
        return nullptr;
    }
    auto out = std::make_shared<FontData>();
    out->mapping_ = view;
    out->data_ = static_cast<const uint8_t *>(view);
    out->size_ = static_cast<size_t>(st.st_size);
    return out;
#endif
}

void FontData::prefetch() const {
    if (mapping_ == nullptr || data_ == nullptr || size_ == 0) {
        return;
    }
    // One large read ahead of the touches below, so a cold file costs one
    // I/O instead of a page fault per 4 KB (or per readahead window).
#if defined(_WIN32)
    WIN32_MEMORY_RANGE_ENTRY range{};
    range.VirtualAddress = const_cast<uint8_t *>(data_);
    range.NumberOfBytes = size_;
    PrefetchVirtualMemory(GetCurrentProcess(), 1, &range, 0);
#else
    madvise(mapping_, size_, MADV_WILLNEED);
#endif
    // The advice is asynchronous; touching each page waits for it, so the
    // file is resident when this returns.
    constexpr size_t kPage = 4096;
    const volatile uint8_t *bytes = data_;
    uint8_t sum = 0;
    for (size_t off = 0; off < size_; off += kPage) {
        sum = static_cast<uint8_t>(sum ^ bytes[off]);
    }
    sum = static_cast<uint8_t>(sum ^ bytes[size_ - 1]);
    static_cast<void>(sum);
}

// ---- Face ----------------------------------------------------------------------

Face::~Face() {
    if (hb != nullptr) {
        hb_face_destroy(hb);
    }
    if (ft != nullptr) {
        FT_Done_Face(ft); // also frees the FT_Size objects
    }
}

bool ensure_size(Face &face, int32_t pixel_size_26_6, FT_Size &out) {
    auto it = face.sizes.find(pixel_size_26_6);
    if (it == face.sizes.end()) {
        if (face.sizes.size() >= 16) { // a few sizes per face are in use at once
            FT_Done_Size(face.sizes.begin()->second);
            face.sizes.erase(face.sizes.begin());
        }
        FT_Size size = nullptr;
        if (FT_New_Size(face.ft, &size) != 0) {
            return false;
        }
        FT_Activate_Size(size);
        if (FT_Set_Char_Size(face.ft, 0, pixel_size_26_6, 72, 72) != 0) {
            // Bitmap-only faces have fixed strikes; take the closest one.
            if (face.ft->num_fixed_sizes > 0) {
                int best = 0;
                for (int i = 1; i < face.ft->num_fixed_sizes; ++i) {
                    if (std::abs(face.ft->available_sizes[i].y_ppem - pixel_size_26_6) <
                        std::abs(face.ft->available_sizes[best].y_ppem - pixel_size_26_6)) {
                        best = i;
                    }
                }
                FT_Select_Size(face.ft, best);
            } else {
                FT_Done_Size(size);
                return false;
            }
        }
        it = face.sizes.emplace(pixel_size_26_6, size).first;
    }
    FT_Activate_Size(it->second);
    out = it->second;
    return true;
}

std::string fold_family(const std::string &family) {
    std::string out;
    out.reserve(family.size());
    for (char c : family) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

namespace {

std::string trim(const std::string &s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (std::isspace(static_cast<unsigned char>(s[b])) != 0 || s[b] == '"' ||
                     s[b] == '\'')) {
        ++b;
    }
    while (e > b && (std::isspace(static_cast<unsigned char>(s[e - 1])) != 0 || s[e - 1] == '"' ||
                     s[e - 1] == '\'')) {
        --e;
    }
    return s.substr(b, e - b);
}

std::vector<std::string> split_chain(const char *chain) {
    std::vector<std::string> out;
    if (chain == nullptr) {
        return out;
    }
    std::string current;
    for (const char *p = chain;; ++p) {
        if (*p == ',' || *p == '\0') {
            std::string name = trim(current);
            if (!name.empty()) {
                out.push_back(name);
            }
            current.clear();
            if (*p == '\0') {
                break;
            }
        } else {
            current.push_back(*p);
        }
    }
    return out;
}

// Load (or find) the face `key` from `data`. Returns nullptr when FreeType
// cannot use it (unsupported format, bitmap-only color fonts).
Face *load_face(vx_text_context &ctx, const std::string &key, const std::shared_ptr<FontData> &data,
                int index, const std::string &family) {
    auto found = ctx.faces.find(key);
    if (found != ctx.faces.end()) {
        return found->second.get();
    }
    if (!data || data->size() == 0 ||
        data->size() > static_cast<size_t>(std::numeric_limits<FT_Long>::max())) {
        return nullptr;
    }
    auto face = std::make_unique<Face>();
    face->data = data;
    face->key = key;
    if (FT_New_Memory_Face(ctx.library, data->data(), static_cast<FT_Long>(data->size()), index,
                           &face->ft) != 0) {
        face->ft = nullptr;
        return nullptr;
    }
    // Scalable outlines (TrueType, CFF, COLR layers), plus bitmap-only
    // color fonts (CBDT/sbix PNG strikes) when built with libpng: the atlas
    // scales their one strike to any size.
#if defined(VEXEL_HAVE_PNG_GLYPHS)
    const bool usable = FT_IS_SCALABLE(face->ft) || (FT_HAS_COLOR(face->ft) && FT_HAS_FIXED_SIZES(face->ft));
#else
    const bool usable = FT_IS_SCALABLE(face->ft);
#endif
    if (!usable) {
        return nullptr;
    }
    FT_Select_Charmap(face->ft, FT_ENCODING_UNICODE);
    hb_blob_t *blob = hb_blob_create(reinterpret_cast<const char *>(data->data()),
                                     static_cast<unsigned int>(data->size()),
                                     HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    face->hb = hb_face_create(blob, static_cast<unsigned int>(index));
    hb_blob_destroy(blob);
    face->units_per_em = static_cast<float>(std::max<FT_UShort>(face->ft->units_per_EM, 1));
    face->italic = (face->ft->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
    face->bold = (face->ft->style_flags & FT_STYLE_FLAG_BOLD) != 0;
    if (const auto *os2 = static_cast<const TT_OS2 *>(FT_Get_Sfnt_Table(face->ft, FT_SFNT_OS2));
        os2 != nullptr && os2->version != 0xFFFFU) {
        face->bold = face->bold || os2->usWeightClass >= 600;
    }
    face->color = FT_HAS_COLOR(face->ft);
    face->family = !family.empty() ? family
                   : face->ft->family_name != nullptr ? std::string(face->ft->family_name)
                                                       : key;
    face->serial = ctx.next_face_serial++;
    Face *raw = face.get();
    ctx.faces.emplace(key, std::move(face));
    return raw;
}

Face *load_system(vx_text_context &ctx, const SystemFontMatch &m) {
    const std::string key = m.path + "#" + std::to_string(m.index);
    auto found = ctx.faces.find(key);
    if (found != ctx.faces.end()) {
        return found->second.get();
    }
    auto data = FontData::map_file(m.path);
    return data ? load_face(ctx, key, data, m.index, m.family) : nullptr;
}

Face *resolve_family(vx_text_context &ctx, const std::string &name, uint32_t weight,
                     bool italic) {
    const std::string folded = fold_family(name);
    if (auto mem = ctx.memory_fonts.find(folded); mem != ctx.memory_fonts.end()) {
        return load_face(ctx, "mem:" + folded, mem->second, 0, ctx.registered_names[folded]);
    }
    if (auto file = ctx.file_fonts.find(folded); file != ctx.file_fonts.end()) {
        const std::string key = file->second + "#0";
        if (auto f = ctx.faces.find(key); f != ctx.faces.end()) {
            return f->second.get();
        }
        auto data = FontData::map_file(file->second);
        return data ? load_face(ctx, key, data, 0, ctx.registered_names[folded]) : nullptr;
    }
    const std::string cache_key =
        folded + "|" + std::to_string(weight) + (italic ? "|i" : "|n");
    if (auto cached = ctx.family_cache.find(cache_key); cached != ctx.family_cache.end()) {
        if (cached->second.empty()) {
            return nullptr;
        }
        auto f = ctx.faces.find(cached->second);
        if (f != ctx.faces.end()) {
            return f->second.get();
        }
    }
    const auto t0 = TraceClock::now();
    SystemFontMatch match;
    Face *face = nullptr;
    const bool found = system_find_family(name, weight, italic, match);
    if (found) {
        face = load_system(ctx, match);
    }
    if (font_trace_on()) {
        trace_lookup("family", name, weight, italic, ms_since(t0), face != nullptr ? &match : nullptr);
    }
    ctx.family_cache[cache_key] = face != nullptr ? face->key : std::string();
    return face;
}

bool make_font_face(vx_font &font, Face *face, FontFace &out) {
    out.face = face;
    out.hb = hb_font_create(face->hb);
    if (out.hb == nullptr || out.hb == hb_font_get_empty()) {
        return false;
    }
    const int scale = static_cast<int>(std::lround(font.size * 64.0f));
    hb_font_set_scale(out.hb, scale, scale);
    out.synth_bold = font.weight >= VX_FONT_WEIGHT_SEMIBOLD && !face->bold;
    out.synth_italic = font.italic && !face->italic;
    if (out.synth_bold) {
        hb_font_set_synthetic_bold(out.hb, 0.02f, 0.0f, false);
    }
    if (out.synth_italic) {
        hb_font_set_synthetic_slant(out.hb, 0.2f);
    }
    hb_position_t asc = 0;
    hb_position_t desc = 0;
    hb_position_t gap = 0;
    hb_ot_metrics_get_position_with_fallback(out.hb, HB_OT_METRICS_TAG_HORIZONTAL_ASCENDER, &asc);
    hb_ot_metrics_get_position_with_fallback(out.hb, HB_OT_METRICS_TAG_HORIZONTAL_DESCENDER,
                                             &desc);
    hb_ot_metrics_get_position_with_fallback(out.hb, HB_OT_METRICS_TAG_HORIZONTAL_LINE_GAP, &gap);
    out.ascent = static_cast<float>(asc) / 64.0f;
    out.descent = std::fabs(static_cast<float>(desc) / 64.0f);
    out.line_gap = std::max(0.0f, static_cast<float>(gap) / 64.0f);
    if (out.ascent + out.descent <= 0.0f) {
        out.ascent = font.size * 0.8f;
        out.descent = font.size * 0.2f;
    }
    return true;
}

int32_t add_face(vx_font &font, Face *face) {
    for (size_t i = 0; i < font.faces.size(); ++i) {
        if (font.faces[i].face == face) {
            return static_cast<int32_t>(i);
        }
    }
    FontFace ff;
    if (!make_font_face(font, face, ff)) {
        if (ff.hb != nullptr) {
            hb_font_destroy(ff.hb);
        }
        return -1;
    }
    font.faces.push_back(ff);
    return static_cast<int32_t>(font.faces.size() - 1);
}

} // namespace

vx_result create_font(vx_text_context &ctx, const vx_font_desc &desc, vx_font *&out) {
    auto font = std::make_unique<vx_font>();
    font->context = &ctx;
    font->size = desc.size;
    font->weight = desc.weight == 0 ? static_cast<uint32_t>(VX_FONT_WEIGHT_REGULAR)
                                    : std::clamp<uint32_t>(desc.weight, 1U, 1000U);
    font->italic = desc.italic;
    std::vector<std::string> chain = split_chain(desc.family);
    if (chain.empty()) {
        chain.emplace_back("sans-serif");
    }
    font->preferred_fallback = chain.front();
    for (const std::string &name : chain) {
        if (Face *face = resolve_family(ctx, name, font->weight, font->italic)) {
            add_face(*font, face);
        }
    }
    if (font->faces.empty()) {
        if (Face *face = resolve_family(ctx, "sans-serif", font->weight, font->italic)) {
            add_face(*font, face);
        }
    }
    if (font->faces.empty()) {
        return VX_ERROR_NOT_FOUND;
    }
    font->chain_size = font->faces.size();
    ++ctx.live_fonts;
    out = font.release(); // ownership passes to the caller
    return VX_OK;
}

namespace {
// Marks the color-emoji lookups in fallback_by_codepoint (code points stay
// below 0x110000).
constexpr uint32_t kEmojiLookupBit = 0x80000000U;
} // namespace

int32_t face_for_cluster(vx_font &font, const std::string &text, size_t begin, size_t end,
                         int32_t preferred) {
    uint32_t cps[16];
    size_t n = 0;
    uint32_t base = 0;
    bool have_base = false;
    bool vs16 = false; // U+FE0F: emoji presentation requested
    bool vs15 = false; // U+FE0E: text presentation requested
    for (size_t i = begin; i < end && n < 16;) {
        size_t len = 1;
        const uint32_t cp = decode_utf8(text.data(), text.size(), i, &len);
        i += len;
        vs16 = vs16 || cp == 0xFE0FU;
        vs15 = vs15 || cp == 0xFE0EU;
        if (is_default_ignorable(cp) || cp < 0x20U || cp == 0x7FU) {
            continue;
        }
        if (!have_base) {
            base = cp;
            have_base = true;
        }
        cps[n++] = cp;
    }
    const int32_t fallback_choice = preferred >= 0 ? preferred : 0;
    if (!have_base) {
        return fallback_choice;
    }
    auto covers_all = [&](const FontFace &ff) {
        for (size_t k = 0; k < n; ++k) {
            if (!ff.face->has_codepoint(cps[k])) {
                return false;
            }
        }
        return true;
    };
    // Emoji show in color when any color font has them: a color face in the
    // chain, else a system color emoji font (Noto Color Emoji, Segoe UI
    // Emoji, ...), before any monochrome face that happens to cover them.
    const bool emoji = !vs15 && (vs16 || is_emoji_presentation(base));
    if (emoji) {
        for (size_t i = 0; i < font.faces.size(); ++i) {
            if (font.faces[i].face->color && covers_all(font.faces[i])) {
                return static_cast<int32_t>(i);
            }
        }
        for (size_t i = 0; i < font.faces.size(); ++i) {
            if (font.faces[i].face->color && font.faces[i].face->has_codepoint(base)) {
                return static_cast<int32_t>(i);
            }
        }
        const uint32_t key = base | kEmojiLookupBit;
        int32_t chosen = -1;
        if (auto cached = font.fallback_by_codepoint.find(key); cached != font.fallback_by_codepoint.end()) {
            chosen = cached->second;
        } else {
            const auto t0 = TraceClock::now();
            SystemFontMatch match;
            if (system_find_fallback(base, font.weight, font.italic, font.preferred_fallback, true, match)) {
                if (Face *face = load_system(*font.context, match);
                    face != nullptr && face->color && face->has_codepoint(base)) {
                    chosen = add_face(font, face);
                }
            }
            if (font_trace_on()) {
                trace_lookup("emoji", codepoint_name(base), font.weight, font.italic, ms_since(t0),
                             chosen >= 0 ? &match : nullptr);
            }
            font.fallback_by_codepoint[key] = chosen;
        }
        if (chosen >= 0) {
            return chosen;
        }
    }
    // Text next to an emoji does not stay in the emoji font: its spaces and
    // digits are much wider than the text font's.
    if (preferred >= 0 && static_cast<size_t>(preferred) < font.faces.size() &&
        !font.faces[static_cast<size_t>(preferred)].face->color &&
        covers_all(font.faces[static_cast<size_t>(preferred)])) {
        return preferred;
    }
    for (size_t i = 0; i < font.faces.size(); ++i) {
        if (!font.faces[i].face->color && covers_all(font.faces[i])) {
            return static_cast<int32_t>(i);
        }
    }
    for (size_t i = 0; i < font.faces.size(); ++i) {
        if (covers_all(font.faces[i])) {
            return static_cast<int32_t>(i);
        }
    }
    for (size_t i = 0; i < font.faces.size(); ++i) {
        if (font.faces[i].face->has_codepoint(base)) {
            return static_cast<int32_t>(i);
        }
    }
    if (auto cached = font.fallback_by_codepoint.find(base);
        cached != font.fallback_by_codepoint.end()) {
        return cached->second >= 0 ? cached->second : fallback_choice;
    }
    const auto t0 = TraceClock::now();
    int32_t chosen = -1;
    SystemFontMatch match;
    if (system_find_fallback(base, font.weight, font.italic, font.preferred_fallback, false, match)) {
        if (Face *face = load_system(*font.context, match); face != nullptr &&
                                                            face->has_codepoint(base)) {
            chosen = add_face(font, face);
        }
    }
    if (font_trace_on()) {
        trace_lookup("fallback", codepoint_name(base), font.weight, font.italic, ms_since(t0),
                     chosen >= 0 ? &match : nullptr);
    }
    font.fallback_by_codepoint[base] = chosen;
    return chosen >= 0 ? chosen : fallback_choice;
}

} // namespace vexel::text

vx_font::~vx_font() {
    for (auto &ff : faces) {
        if (ff.hb != nullptr) {
            hb_font_destroy(ff.hb);
        }
    }
    if (context != nullptr && context->live_fonts > 0) {
        --context->live_fonts;
    }
}
