module;

#include <rstd/macro.hpp>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

module wescene.text;
import eigen;
import wescene.pkg.spec_names;
import wescene.core;
import wescene.types;
import rstd;
import rstd.log;
import wescene.scene;
import wescene.shader_compile;

using rstd::mem::memcpy;

using namespace rstd::prelude;
using namespace rstd::literals;
using rstd::collections::HashMap;
using rstd::collections::HashSet;
using rstd::ffi::CString;
using rstd::path::Path;
using rstd::path::PathBuf;
using rstd::sync::Arc;

namespace owe::text
{

struct AtlasPage::Impl {
    rstd::uint32_t          extent, x {}, y {}, row {};
    String                  url;
    Arc<Vec<rstd::uint8_t>> pixels { Arc<Vec<rstd::uint8_t>>::make() };
    Vec<AtlasDirtyRect>     dirty;
    rstd::uint64_t          serial {}, acknowledged {};
    void                    MarkDirty(AtlasDirtyRect rect) {
        dirty.push(rstd::move(rect));
        ++serial;
    }
    Impl(rstd::uint32_t size, String name, bool white): extent(size), url(rstd::move(name)) {
        if (size < 8 || size > 8192) return;
        pixels->resize(usize(size) * usize(size), 0);
        if (! white) return;
        x = 4;
        for (unsigned y = 0; y < 4; ++y)
            for (unsigned x = 0; x < 4; ++x) (*pixels)[usize(y * size + x)] = 255;
        row = 4;
        MarkDirty(AtlasDirtyRect { 0, 0, 4, 4 });
    }
};
AtlasPage::AtlasPage(rstd::uint32_t extent, String url, bool white)
    : m_impl(Box<Impl>::make(extent, rstd::move(url), white)) {}
AtlasPage::~AtlasPage() = default;
auto AtlasPage::Extent() const -> rstd::uint32_t { return m_impl->extent; }
auto AtlasPage::AtlasUrl() const -> ref<str> { return m_impl->url.as_str(); }
auto AtlasPage::AtlasPixels() const -> slice<rstd::uint8_t> { return m_impl->pixels->as_slice(); }
auto AtlasPage::DirtyRects() const -> slice<AtlasDirtyRect> { return m_impl->dirty.as_slice(); }
auto AtlasPage::SnapshotDirtyUpdates() const -> AtlasUpdateBatch {
    AtlasUpdateBatch batch { .serial = m_impl->serial };
    auto             dirty = DirtyRects();
    if (dirty.is_empty()) return batch;

    auto first = dirty.first().unwrap();
    auto min_x = first->x, min_y = first->y;
    auto max_x = first->x + first->w, max_y = first->y + first->h;
    for (auto& rect : dirty) {
        min_x = rstd::cmp::min(min_x, rect.x);
        min_y = rstd::cmp::min(min_y, rect.y);
        max_x = rstd::cmp::max(max_x, rect.x + rect.w);
        max_y = rstd::cmp::max(max_y, rect.y + rect.h);
    }

    AtlasUpdateRect update { .rect = { min_x, min_y, max_x - min_x, max_y - min_y } };
    Vec<u8>         bytes;
    bytes.reserve(usize(update.rect.w) * usize(update.rect.h));
    for (rstd::uint32_t y = 0; y < update.rect.h; ++y) {
        const auto offset = usize(min_y + y) * usize(m_impl->extent) + usize(min_x);
        bytes.extend_from_slice(slice<u8>::from_raw_parts(
            reinterpret_cast<const byte*>(m_impl->pixels->as_slice().as_raw_ptr() +
                                          offset.to_primitive()),
            usize(update.rect.w)));
    }
    update.bytes = rstd::move(bytes);
    batch.rects.push(rstd::move(update));
    return batch;
}
void AtlasPage::AcknowledgeUpdates(rstd::uint64_t serial) {
    if (serial <= m_impl->acknowledged || serial > m_impl->serial) return;
    // Dirty rectangles are the unacknowledged suffix of consecutive write serials.
    auto entry_serial = m_impl->acknowledged;
    m_impl->dirty.retain([&](const AtlasDirtyRect&) {
        return ++entry_serial > serial;
    });
    m_impl->acknowledged = serial;
}
void AtlasPage::ClearDirtyRects() { AcknowledgeUpdates(m_impl->serial); }
auto AtlasPage::RetainAtlasPixels() const -> owe::ImageDataPtr {
    struct Owner {
        Arc<Vec<rstd::uint8_t>> pixels;
        void                    operator()(rstd::uint8_t*) const noexcept {}
    };
    return ImageDataPtr(m_impl->pixels->data(), Owner { m_impl->pixels.clone() });
}
namespace
{
// Big-endian reads that give 0 past the end, so a damaged font kerns nothing rather than crash.
struct FontBytes {
    const unsigned char* data;
    rstd::size_t         size;
    auto                 U16(rstd::size_t at) const -> rstd::uint32_t {
        return at + 2 <= size ? (rstd::uint32_t(data[at]) << 8) | data[at + 1] : 0;
    }
    auto S16(rstd::size_t at) const -> rstd::int32_t {
        const auto value = rstd::int32_t(U16(at));
        return value >= 0x8000 ? value - 0x10000 : value;
    }
    auto U32(rstd::size_t at) const -> rstd::uint32_t { return (U16(at) << 16) | U16(at + 2); }
};

constexpr rstd::uint32_t Tag(const char (&tag)[5]) {
    return (rstd::uint32_t(tag[0]) << 24) | (rstd::uint32_t(tag[1]) << 16) |
           (rstd::uint32_t(tag[2]) << 8) | rstd::uint32_t(tag[3]);
}

auto ValueRecordSize(rstd::uint32_t format) -> rstd::size_t {
    rstd::size_t size {};
    for (; format; format &= format - 1) size += 2;
    return size;
}

// The glyph's index in an OpenType coverage table, or -1.
auto CoverageIndex(const FontBytes& font, rstd::size_t at, rstd::uint32_t glyph) -> rstd::int64_t {
    const auto    format = font.U16(at), count = font.U16(at + 2);
    rstd::int64_t low {}, high                 = rstd::int64_t(count) - 1;
    while (low <= high) {
        const auto mid = (low + high) / 2;
        if (format == 1) {
            const auto value = font.U16(at + 4 + rstd::size_t(mid) * 2);
            if (value == glyph) return mid;
            if (value < glyph)
                low = mid + 1;
            else
                high = mid - 1;
        } else if (format == 2) {
            const auto range = at + 4 + rstd::size_t(mid) * 6;
            if (glyph < font.U16(range))
                high = mid - 1;
            else if (glyph > font.U16(range + 2))
                low = mid + 1;
            else
                return rstd::int64_t(font.U16(range + 4) + glyph - font.U16(range));
        } else
            return -1;
    }
    return -1;
}

// The glyph's class in an OpenType class definition table (0 when it has none).
auto GlyphClass(const FontBytes& font, rstd::size_t at, rstd::uint32_t glyph) -> rstd::uint32_t {
    const auto format = font.U16(at);
    if (format == 1) {
        const auto start = font.U16(at + 2), count = font.U16(at + 4);
        return glyph >= start && glyph < start + count ? font.U16(at + 6 + (glyph - start) * 2) : 0;
    }
    if (format != 2) return 0;
    rstd::int64_t low {}, high = rstd::int64_t(font.U16(at + 2)) - 1;
    while (low <= high) {
        const auto mid   = (low + high) / 2;
        const auto range = at + 4 + rstd::size_t(mid) * 6;
        if (glyph < font.U16(range))
            high = mid - 1;
        else if (glyph > font.U16(range + 2))
            low = mid + 1;
        else
            return font.U16(range + 4);
    }
    return 0;
}

// A pair adjustment subtable's x advance for the pair, or None when the subtable doesn't cover it.
auto PairAdjustment(const FontBytes& font, rstd::size_t at, rstd::uint32_t left,
                    rstd::uint32_t right) -> Option<rstd::int32_t> {
    const auto coverage = CoverageIndex(font, at + font.U16(at + 2), left);
    if (coverage < 0) return None();
    const auto format1 = font.U16(at + 4), format2 = font.U16(at + 6);
    const auto size1 = ValueRecordSize(format1), size2 = ValueRecordSize(format2);
    // the x advance follows the x and y placements the first value record has
    const auto x_advance = [&](rstd::size_t record) -> rstd::int32_t {
        return format1 & 4 ? font.S16(record + ValueRecordSize(format1 & 3)) : 0;
    };
    if (font.U16(at) == 1) {
        if (rstd::uint32_t(coverage) >= font.U16(at + 8)) return None();
        const auto    set    = at + font.U16(at + 10 + rstd::size_t(coverage) * 2);
        const auto    stride = 2 + size1 + size2;
        rstd::int64_t low {}, high = rstd::int64_t(font.U16(set)) - 1;
        while (low <= high) {
            const auto mid    = (low + high) / 2;
            const auto record = set + 2 + rstd::size_t(mid) * stride;
            const auto second = font.U16(record);
            if (second == right) return Some(x_advance(record + 2));
            if (second < right)
                low = mid + 1;
            else
                high = mid - 1;
        }
        return None();
    }
    if (font.U16(at) != 2) return None();
    const auto class1 = GlyphClass(font, at + font.U16(at + 8), left);
    const auto class2 = GlyphClass(font, at + font.U16(at + 10), right);
    const auto count1 = font.U16(at + 12), count2 = font.U16(at + 14);
    if (class1 >= count1 || class2 >= count2) return Some(rstd::int32_t {});
    return Some(x_advance(at + 16 + (rstd::size_t(class1) * count2 + class2) * (size1 + size2)));
}
} // namespace

auto FontKerning::Read(slice<u8> bytes) -> FontKerning {
    FontKerning kerning;
    const auto* data = reinterpret_cast<const unsigned char*>(bytes.as_raw_ptr());
    const auto  size = rstd::size_t(bytes.len().to_primitive());
    for (rstd::size_t i {}; i < size; ++i)
        kerning.m_bytes.push(static_cast<unsigned char>(data[i]));
    const FontBytes font { data, size };

    // a collection kerns as its first font
    const rstd::size_t start = font.U32(0) == Tag("ttcf") ? font.U32(12) : 0;
    rstd::size_t       gpos {}, kern {};
    for (rstd::size_t i {}, count = font.U16(start + 4); i < count; ++i) {
        const auto record = start + 12 + i * 16;
        const auto tag    = font.U32(record);
        if (tag == Tag("head")) kerning.m_units_per_em = font.U16(font.U32(record + 8) + 18);
        if (tag == Tag("hhea")) {
            const auto hhea      = font.U32(record + 8);
            kerning.m_ascender   = static_cast<rstd::int16_t>(font.U16(hhea + 4));
            kerning.m_descender  = static_cast<rstd::int16_t>(font.U16(hhea + 6));
            kerning.m_line_gap   = static_cast<rstd::int16_t>(font.U16(hhea + 8));
        }
        if (tag == Tag("GPOS")) gpos = font.U32(record + 8);
        if (tag == Tag("kern")) kern = font.U32(record + 8);
    }
    if (kerning.m_units_per_em == 0) kerning.m_units_per_em = 1000;

    if (gpos) {
        // the lookups of every 'kern' feature, applied in lookup order
        Vec<rstd::uint32_t> lookups;
        const auto          features = gpos + font.U16(gpos + 6);
        for (rstd::size_t i {}, count = font.U16(features); i < count; ++i) {
            const auto record = features + 2 + i * 6;
            if (font.U32(record) != Tag("kern")) continue;
            const auto feature = features + font.U16(record + 4);
            for (rstd::size_t j {}, n = font.U16(feature + 2); j < n; ++j) {
                const auto index = font.U16(feature + 4 + j * 2);
                bool       known = false;
                for (const auto lookup : lookups) known |= lookup == index;
                if (! known) lookups.push(rstd::uint32_t(index));
            }
        }
        for (rstd::size_t i = 1; i < rstd::size_t(lookups.len().to_primitive()); ++i)
            for (auto j = i; j > 0 && lookups[rstd::usize(j - 1)] > lookups[rstd::usize(j)]; --j) {
                const auto swap             = lookups[rstd::usize(j)];
                lookups[rstd::usize(j)]     = lookups[rstd::usize(j - 1)];
                lookups[rstd::usize(j - 1)] = swap;
            }
        const auto list = gpos + font.U16(gpos + 8);
        for (const auto index : lookups) {
            if (index >= font.U16(list)) continue;
            const auto lookup = list + font.U16(list + 2 + rstd::size_t(index) * 2);
            const auto type   = font.U16(lookup);
            for (rstd::size_t j {}, n = font.U16(lookup + 4); j < n; ++j) {
                auto subtable = lookup + font.U16(lookup + 6 + j * 2);
                if (type == 9) { // extension: the real subtable sits at a 32-bit offset
                    if (font.U16(subtable + 2) != 2) continue;
                    subtable += font.U32(subtable + 4);
                } else if (type != 2)
                    continue;
                kerning.m_subtables.push(rstd::uint32_t(subtable));
            }
            kerning.m_lookup_ends.push(rstd::uint32_t(kerning.m_subtables.len().to_primitive()));
        }
    }
    if (kerning.m_subtables.is_empty() && kern && font.U16(kern) == 0) {
        // version 0: horizontal format 0 subtables of sorted pairs
        auto at = kern + 4;
        for (rstd::size_t i {}, count = font.U16(kern + 2); i < count && at < size; ++i) {
            const auto coverage = font.U16(at + 4);
            if ((coverage >> 8) == 0 && (coverage & 0x5) == 0x1)
                kerning.m_kern_tables.push(rstd::uint32_t(at));
            at += font.U16(at + 2);
        }
    }
    return kerning;
}

auto FontKerning::LineHeight(double size) const -> double {
    const auto units = double(m_ascender - m_descender + m_line_gap);
    if (units <= 0.0) return 0.0;
    return f64(units * size / double(m_units_per_em) + 0.5).floor().to_primitive();
}
auto FontKerning::Empty() const -> bool {
    return m_subtables.is_empty() && m_kern_tables.is_empty();
}

auto FontKerning::Pair(rstd::uint32_t left, rstd::uint32_t right) const -> rstd::int32_t {
    const FontBytes font { m_bytes.as_slice().as_raw_ptr(),
                           rstd::size_t(m_bytes.len().to_primitive()) };
    rstd::int32_t   total {};
    rstd::size_t    first {};
    for (const auto end : m_lookup_ends) {
        // within a lookup the first subtable that covers the pair applies
        for (auto i = first; i < end; ++i) {
            const auto value = PairAdjustment(font, m_subtables[rstd::usize(i)], left, right);
            if (value.is_some()) {
                total += *value;
                break;
            }
        }
        first = end;
    }
    const auto key = (left << 16) | right;
    for (const auto at : m_kern_tables) {
        rstd::int64_t low {}, high = rstd::int64_t(font.U16(at + 6)) - 1;
        while (low <= high) {
            const auto mid  = (low + high) / 2;
            const auto pair = at + 14 + rstd::size_t(mid) * 6;
            const auto here = font.U32(pair);
            if (here == key) {
                total += font.S16(pair + 4);
                break;
            }
            if (here < key)
                low = mid + 1;
            else
                high = mid - 1;
        }
    }
    return total;
}

struct TextResources::Impl {
    vectext::SystemTextService  service;
    AtlasOptions                options;
    Vec<Arc<AtlasPage>>         pages;
    HashMap<String, AtlasGlyph> glyphs;
    HashMap<String, FontKerning> kerning; // by font source, for fonts that kern
    rstd::uint64_t              id { vectext::new_identity() }, rasters {}, layouts {};
    // the fonts RegisterFont was given, for HintedGlyphBox
    struct Font {
        vectext::FontSource source;
        Vec<u8>             bytes;
        FT_Face             face {};
    };
    Vec<Font>                      fonts;
    FT_Library                     freetype {};
    HashMap<String, array<rstd::int32_t, 4>> hinted_boxes;
    HashMap<String, OutlinedCell>            outlined_cells;
    ~Impl() {
        for (auto& font : fonts)
            if (font.face) FT_Done_Face(font.face);
        if (freetype) FT_Done_FreeType(freetype);
    }
    void                        Initialize() {
        if (options.extent >= 8 && options.extent <= 8192 && options.max_pages &&
            options.max_pages <= 64 &&
            rstd::uint64_t(options.extent) * options.extent * options.max_pages <= 268435456)
            pages.push(
                Arc<AtlasPage>::make(options.extent, rstd::format("text_atlas_{}_0", id), true));
    }
    explicit Impl(AtlasOptions options): options(options) { Initialize(); }
    Impl(vectext::FontCollection collection, AtlasOptions options)
        : service(rstd::move(collection)), options(options) {
        Initialize();
    }
};
TextResources::TextResources(AtlasOptions options): m_impl(Box<Impl>::make(options)) {}
TextResources::TextResources(vectext::FontCollection collection, AtlasOptions options)
    : m_impl(Box<Impl>::make(rstd::move(collection), options)) {}
TextResources::~TextResources() = default;
auto TextResources::RegisterFont(slice<u8> bytes)
    -> Result<vectext::FontSource, vectext::TextError> {
    auto collection = m_impl->service.collection();
    if (collection.is_err()) return Err(collection.unwrap_err());
    auto source = collection->register_font(slice<unsigned char>::from_raw_parts(
        reinterpret_cast<const unsigned char*>(bytes.as_raw_ptr()), bytes.len()));
    if (source.is_ok()) {
        // kept for every font: its line metrics too (FontKerning::LineHeight)
        auto kerning = FontKerning::Read(bytes);
        m_impl->fonts.push(Impl::Font { *source, Vec<u8>::from(bytes) });
        (void)m_impl->kerning.insert(rstd::format("{}:{}", source->collection, source->source),
                                         rstd::move(kerning));
    }
    return source;
}
auto TextResources::Kerning(const vectext::FontSource& source) const -> const FontKerning* {
    auto key   = rstd::format("{}:{}", source.collection, source.source);
    auto found = m_impl->kerning.get(key.as_str());
    return found.is_some() ? &**found : nullptr;
}
auto TextResources::HintedGlyphBox(const vectext::FontSource& font, vectext::Index glyph,
                                   double size) -> Option<array<rstd::int32_t, 4>> {
    auto& im = *m_impl;
    if (! (size > 0) || size > 4096) return None();
    Impl::Font* entry {};
    for (auto& f : im.fonts)
        if (f.source == font) entry = &f;
    if (! entry) return None();
    auto key = rstd::format("{}:{}:{}:{}",
                            font.collection,
                            font.source,
                            glyph,
                            rstd::mem::transmute<rstd::uint64_t>(size));
    if (auto cached = im.hinted_boxes.get(key.as_str()); cached.is_some())
        return Some(array<rstd::int32_t, 4>(**cached));
    if (! im.freetype && FT_Init_FreeType(&im.freetype)) return None();
    if (! entry->face &&
        FT_New_Memory_Face(im.freetype,
                           reinterpret_cast<const FT_Byte*>(entry->bytes.as_slice().as_raw_ptr()),
                           FT_Long(entry->bytes.len().to_primitive()),
                           0,
                           &entry->face))
        return None();
    // hinted, as Wallpaper Engine loads it (FT_LOAD_NO_BITMAP alone)
    if (FT_Set_Char_Size(entry->face, 0, FT_F26Dot6(size * 64 + 0.5), 72, 72) ||
        FT_Load_Glyph(entry->face, FT_UInt(glyph), FT_LOAD_NO_BITMAP) ||
        entry->face->glyph->format != FT_GLYPH_FORMAT_OUTLINE)
        return None();
    FT_BBox cbox;
    FT_Outline_Get_CBox(&entry->face->glyph->outline, &cbox);
    // FT_GLYPH_BBOX_PIXELS: the control box grid-fitted, in pixels
    const auto left = rstd::int32_t(cbox.xMin >> 6), bottom_up = rstd::int32_t(cbox.yMin >> 6),
               right = rstd::int32_t((cbox.xMax + 63) >> 6), top_up = rstd::int32_t((cbox.yMax + 63) >> 6);
    array<rstd::int32_t, 4> box { left, -top_up, right, -bottom_up };
    (void)im.hinted_boxes.insert(rstd::move(key), array<rstd::int32_t, 4>(box));
    return Some(rstd::move(box));
}
auto TextResources::SharedOutlinedCell(const vectext::FontSource& font, vectext::Index glyph,
                                       const OutlinedCell& fresh) -> OutlinedCell {
    auto& im  = *m_impl;
    auto  key = rstd::format("{}:{}:{}", font.collection, font.source, glyph);
    if (auto cached = im.outlined_cells.get(key.as_str()); cached.is_some())
        return OutlinedCell(**cached);
    (void)im.outlined_cells.insert(rstd::move(key), OutlinedCell(fresh));
    return fresh;
}
auto TextResources::Layout(vectext::TextRequest request)
    -> Result<vectext::TextLayout, vectext::TextError> {
    auto result = m_impl->service.layout(request);
    if (result.is_ok()) ++m_impl->layouts;
    return result;
}
auto TextResources::Pages() const -> slice<Arc<AtlasPage>> { return m_impl->pages.as_slice(); }
auto TextResources::RasterCount() const -> rstd::uint64_t { return m_impl->rasters; }
auto TextResources::LayoutCount() const -> rstd::uint64_t { return m_impl->layouts; }
namespace
{
// Wallpaper Engine's text outline (text-outline-stroke): the glyph's outline stroked `radius`
// pixels to either side with mitred joins, filled with the glyph, so square letters keep square
// outlines and points stay pointed. The glyph comes rasterised `trace` times finer; its edge is
// traced at half coverage (marching squares), simplified, and the corners that tracing cut off are
// put back. Each edge becomes a rectangle and each convex corner a mitre, drawn `trace` times finer
// and averaged down.
constexpr int    kOutlineTrace      = 4;
constexpr double kOutlineMiterLimit = 4;

struct OutlinePoint {
    double x {}, y {};
};
auto Length(OutlinePoint a, OutlinePoint b) -> double {
    return f64((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)).sqrt().to_primitive();
}
auto Cross(OutlinePoint a, OutlinePoint b) -> double { return a.x * b.y - a.y * b.x; }

// Closed loops around the glyph's ink, in its pixels (a pixel's centre at x + 0.5), with the ink on
// the left (y down)
auto TraceGlyph(const vectext::GlyphBitmap& glyph) -> Vec<Vec<OutlinePoint>> {
    constexpr double iso = 127.5;
    const int        w = int(glyph.width), h = int(glyph.height), gw = w + 2;
    // samples at the pixels' centres, with an empty one all round
    auto value = [&](int i, int j) -> double {
        if (i < 1 || j < 1 || i > w || j > h) return 0;
        return glyph.coverage[usize((j - 1) * w + i - 1)];
    };
    struct Segment {
        rstd::uint64_t from {}, to {};
        OutlinePoint   start;
    };
    Vec<Segment>                   segments;
    HashMap<rstd::uint64_t, usize> starting;
    const int                      ci[4] { 0, 1, 1, 0 }, cj[4] { 0, 0, 1, 1 };
    for (int j = 0; j <= h; ++j)
        for (int i = 0; i <= w; ++i) {
            bool   in[4];
            double v[4];
            for (int k = 0; k < 4; ++k) {
                v[k]  = value(i + ci[k], j + cj[k]);
                in[k] = v[k] > iso;
            }
            if (in[0] == in[1] && in[1] == in[2] && in[2] == in[3]) continue;
            // the crossing on edge k (corner k to corner k + 1), keyed by the edge's top-left
            // sample and direction
            auto crossing = [&](int k, rstd::uint64_t& key) -> OutlinePoint {
                const int    a = k, b = (k + 1) % 4;
                const double t  = (iso - v[a]) / (v[b] - v[a]);
                const int    i0 = i + rstd::cmp::min(ci[a], ci[b]),
                             j0 = j + rstd::cmp::min(cj[a], cj[b]);
                key             = (rstd::uint64_t(j0 * gw + i0) << 1) | (ci[a] == ci[b] ? 1u : 0u);
                return { i + ci[a] + (ci[b] - ci[a]) * t - 0.5,
                         j + cj[a] + (cj[b] - cj[a]) * t - 0.5 };
            };
            // a segment between edges ea and eb, oriented by corner c so that the ink is on its
            // left
            auto add = [&](int ea, int eb, int c) {
                rstd::uint64_t     ka {}, kb {};
                auto               p = crossing(ea, ka), q = crossing(eb, kb);
                const OutlinePoint corner { i + ci[c] - 0.5, j + cj[c] - 0.5 };
                const bool         left =
                    Cross({ q.x - p.x, q.y - p.y }, { corner.x - p.x, corner.y - p.y }) < 0;
                if (left != in[c]) {
                    const auto point = p;
                    const auto key   = ka;
                    p = q, q = point;
                    ka = kb, kb = key;
                }
                (void)starting.insert(ka, segments.len());
                segments.push(Segment { ka, kb, p });
            };
            int edges[4], count {};
            for (int k = 0; k < 4; ++k)
                if (in[k] != in[(k + 1) % 4]) edges[count++] = k;
            if (count == 2) {
                add(edges[0], edges[1], (edges[0] + 1) % 4);
                continue;
            }
            // a saddle: cut off the corners that differ from the cell's middle
            const bool middle = (v[0] + v[1] + v[2] + v[3]) / 4 > iso;
            for (int k = 0; k < 4; ++k)
                if (in[k] != middle) add((k + 3) % 4, k, k);
        }
    Vec<Vec<OutlinePoint>> loops;
    Vec<bool>              used;
    used.resize(segments.len(), false);
    for (usize s {}; s < segments.len(); ++s) {
        if (used[s]) continue;
        Vec<OutlinePoint> loop;
        for (usize at = s; ! used[at];) {
            used[at] = true;
            loop.push(OutlinePoint(segments[at].start));
            auto next = starting.get(segments[at].to);
            if (next.is_none()) break;
            at = **next;
        }
        if (loop.len() >= usize(3)) loops.push(rstd::move(loop));
    }
    return loops;
}

// A closed loop with the points within `tolerance` of the line through their neighbours dropped
// (Douglas-Peucker)
auto SimplifyLoop(const Vec<OutlinePoint>& loop, double tolerance) -> Vec<OutlinePoint> {
    const usize n = loop.len();
    if (n < usize(4)) return Vec<OutlinePoint>::from(loop.as_slice());
    usize far {};
    for (usize i {}; i < n; ++i)
        if (Length(loop[usize()], loop[i]) > Length(loop[usize()], loop[far])) far = i;
    Vec<bool> keep;
    keep.resize(n + usize(1), false);
    keep[usize()] = keep[far] = keep[n] = true;
    auto point                          = [&](usize i) {
        return loop[i % n];
    };
    struct Span {
        usize a, b;
    };
    Vec<Span> spans;
    spans.push(Span { usize(), far });
    spans.push(Span { far, n });
    while (! spans.is_empty()) {
        auto span = spans.pop().unwrap();
        if (span.b <= span.a + usize(1)) continue;
        const auto a = point(span.a), b = point(span.b);
        const auto ab = Length(a, b);
        double     worst {};
        usize      at {};
        for (usize i = span.a + usize(1); i < span.b; ++i) {
            const auto   p = point(i);
            const double d =
                ab > 1e-9
                    ? rstd::cmp::max(Cross({ b.x - a.x, b.y - a.y }, { p.x - a.x, p.y - a.y }),
                                     -Cross({ b.x - a.x, b.y - a.y }, { p.x - a.x, p.y - a.y })) /
                          ab
                    : Length(a, p);
            if (d > worst) {
                worst = d;
                at    = i;
            }
        }
        if (worst > tolerance) {
            keep[at] = true;
            spans.push(Span { span.a, at });
            spans.push(Span { at, span.b });
        }
    }
    Vec<OutlinePoint> out;
    for (usize i {}; i < n; ++i)
        if (keep[i]) out.push(OutlinePoint(loop[i]));
    return out;
}

// Tracing cuts a sharp corner off: a run of short edges (together shorter than `shortest`) between
// two long ones that turn the same way becomes the long ones' meeting point
auto SharpenLoop(Vec<OutlinePoint> loop, double shortest) -> Vec<OutlinePoint> {
    for (bool changed = true; changed && loop.len() > usize(4);) {
        changed     = false;
        const int n = int(loop.len().to_primitive());
        auto      p = [&](int i) {
            return loop[usize(((i % n) + n) % n)];
        };
        for (int i {}; i < n && ! changed; ++i) {
            // a long edge a-b, then short ones from b to c, then a long one c-d
            const auto a = p(i - 1), b = p(i);
            if (Length(a, b) < 2 * shortest) continue;
            int    k = i;
            double run {};
            while (k - i < n - 3 && Length(p(k), p(k + 1)) < 2 * shortest) {
                run += Length(p(k), p(k + 1));
                ++k;
            }
            const auto c = p(k), d = p(k + 1);
            if (k == i || run >= shortest || Length(c, d) < 2 * shortest) continue;
            const OutlinePoint d0 { b.x - a.x, b.y - a.y }, d1 { d.x - c.x, d.y - c.y };
            const double       den = Cross(d0, d1);
            if (rstd::cmp::max(den, -den) < 1e-6 * Length(a, b) * Length(c, d)) continue;
            // every short edge turns the same way as the corner
            bool same = true;
            for (int m = i - 1; m < k && same; ++m) {
                const auto   u = p(m), v = p(m + 1), w = p(m + 2);
                const double turn = Cross({ v.x - u.x, v.y - u.y }, { w.x - v.x, w.y - v.y });
                same              = turn == 0 || (turn > 0) == (den > 0);
            }
            if (! same) continue;
            const double       s = Cross({ c.x - a.x, c.y - a.y }, d1) / den;
            const OutlinePoint x { a.x + d0.x * s, a.y + d0.y * s };
            if (Length(x, b) > 2 * shortest || Length(x, c) > 2 * shortest) continue;
            Vec<OutlinePoint> out;
            for (int m = k + 1; m < k + 1 + n - (k - i) - 1; ++m) out.push(OutlinePoint(p(m)));
            out.push(OutlinePoint(x));
            loop    = rstd::move(out);
            changed = true;
        }
    }
    return loop;
}

// `fine`: the glyph rasterised `trace` times finer than `scale`. The result is at `scale`, the
// stroke `radius` of its pixels wide on each side.
auto StrokeGlyph(const vectext::GlyphBitmap& fine, int trace, double radius, double scale)
    -> vectext::GlyphBitmap {
    const double f = trace;
    // the glyph's corner in whole fine pixels
    const auto             ox = f64(fine.origin.x + 0.5).floor().to_primitive(),
                           oy = f64(fine.origin.y + 0.5).floor().to_primitive();
    Vec<Vec<OutlinePoint>> polygons;
    for (auto& traced : TraceGlyph(fine)) {
        // in the result's pixels
        for (auto& p : traced) {
            p.x = (p.x + ox) / f;
            p.y = (p.y + oy) / f;
        }
        auto        loop = SharpenLoop(SimplifyLoop(traced, 0.05), 1.5);
        const usize n    = loop.len();
        if (n < usize(3)) continue;
        Vec<OutlinePoint> dir, out; // each edge's direction, and its normal away from the ink
        for (usize i {}; i < n; ++i) {
            const auto a = loop[i], b = loop[(i + usize(1)) % n];
            const auto l = Length(a, b);
            dir.push(l > 1e-9 ? OutlinePoint { (b.x - a.x) / l, (b.y - a.y) / l }
                              : OutlinePoint {});
            out.push(OutlinePoint { -dir[i].y, dir[i].x });
        }
        auto at = [](OutlinePoint p, OutlinePoint d, double k) {
            return OutlinePoint { p.x + d.x * k, p.y + d.y * k };
        };
        for (usize i {}; i < n; ++i) {
            const auto        a = loop[i], b = loop[(i + usize(1)) % n], m = out[i];
            Vec<OutlinePoint> edge;
            edge.push(at(a, m, radius));
            edge.push(at(b, m, radius));
            edge.push(at(b, m, -radius));
            edge.push(at(a, m, -radius));
            polygons.push(rstd::move(edge));
            // the corner at b, where this edge meets the next: a mitre if it turns away from the
            // ink
            const auto n0 = m, n1 = out[(i + usize(1)) % n], d1 = dir[(i + usize(1)) % n];
            if (d1.x * n0.x + d1.y * n0.y >= 0) continue;
            OutlinePoint mid { n0.x + n1.x, n0.y + n1.y };
            const double ml = f64(mid.x * mid.x + mid.y * mid.y).sqrt().to_primitive();
            if (ml < 1e-9) continue;
            mid                     = { mid.x / ml, mid.y / ml };
            const double      reach = 1 / rstd::cmp::max(mid.x * n0.x + mid.y * n0.y, 1e-9);
            Vec<OutlinePoint> mitre;
            mitre.push(OutlinePoint(b));
            mitre.push(at(b, n0, radius));
            if (reach <= kOutlineMiterLimit)
                mitre.push(at(b, mid, radius * reach));
            else {
                // cut square across at the limit
                const auto   d0    = dir[i];
                const double along = radius * (kOutlineMiterLimit - 1 / reach) /
                                     rstd::cmp::max(d0.x * mid.x + d0.y * mid.y, 1e-9);
                mitre.push(at(at(b, n0, radius), d0, along));
                mitre.push(at(at(b, n1, radius), d1, -along));
            }
            mitre.push(at(b, n1, radius));
            polygons.push(rstd::move(mitre));
        }
    }
    // the result's box: the glyph's and every polygon's
    double minx = ox / f, miny = oy / f, maxx = (ox + fine.width) / f,
           maxy = (oy + fine.height) / f;
    for (auto& polygon : polygons)
        for (auto& p : polygon) {
            minx = rstd::cmp::min(minx, p.x);
            maxx = rstd::cmp::max(maxx, p.x);
            miny = rstd::cmp::min(miny, p.y);
            maxy = rstd::cmp::max(maxy, p.y);
        }
    // (a whole pixel's edge, give or take rounding, doesn't add a pixel)
    constexpr double   slack = 1e-3;
    const int          x0    = int(f64(minx + slack).floor().to_primitive()),
                       y0    = int(f64(miny + slack).floor().to_primitive());
    const int          w     = int(f64(maxx - slack).ceil().to_primitive()) - x0;
    const int          h     = int(f64(maxy - slack).ceil().to_primitive()) - y0;
    const int          fw = w * trace, fh = h * trace;
    Vec<unsigned char> stroke;
    stroke.resize(usize(fw * fh), static_cast<unsigned char>(0));
    for (auto& polygon : polygons) {
        double      area {}, lx = polygon[usize()].x, hx = lx, ly = polygon[usize()].y, hy = ly;
        const usize n = polygon.len();
        for (usize k {}; k < n; ++k) {
            const auto a = polygon[k], b = polygon[(k + usize(1)) % n];
            area += Cross(a, b);
            lx = rstd::cmp::min(lx, a.x);
            hx = rstd::cmp::max(hx, a.x);
            ly = rstd::cmp::min(ly, a.y);
            hy = rstd::cmp::max(hy, a.y);
        }
        if (rstd::cmp::max(area, -area) < 1e-12) continue;
        const double sign = area > 0 ? 1 : -1;
        const int    sx0  = rstd::cmp::max(0, int(f64((lx - x0) * f - 0.5).floor().to_primitive()));
        const int sx1 = rstd::cmp::min(fw - 1, int(f64((hx - x0) * f - 0.5).ceil().to_primitive()));
        const int sy0 = rstd::cmp::max(0, int(f64((ly - y0) * f - 0.5).floor().to_primitive()));
        const int sy1 = rstd::cmp::min(fh - 1, int(f64((hy - y0) * f - 0.5).ceil().to_primitive()));
        for (int sy = sy0; sy <= sy1; ++sy)
            for (int sx = sx0; sx <= sx1; ++sx) {
                const OutlinePoint p { x0 + (sx + 0.5) / f, y0 + (sy + 0.5) / f };
                bool               inside = true;
                for (usize k {}; k < n && inside; ++k) {
                    const auto a = polygon[k], b = polygon[(k + usize(1)) % n];
                    inside = sign * Cross({ b.x - a.x, b.y - a.y }, { p.x - a.x, p.y - a.y }) >= 0;
                }
                if (inside) stroke[usize(sy * fw + sx)] = 255;
            }
    }
    // averaged down; the glyph's own coverage where the stroke misses
    Vec<unsigned char> coverage;
    coverage.resize(usize(w * h), static_cast<unsigned char>(0));
    const int gx = x0 * trace - int(ox),
              gy = y0 * trace - int(oy); // a fine pixel's place in the glyph
    for (int y {}; y < h; ++y)
        for (int x {}; x < w; ++x) {
            int sum {};
            for (int sy = y * trace; sy < (y + 1) * trace; ++sy)
                for (int sx = x * trace; sx < (x + 1) * trace; ++sx) {
                    int       v = stroke[usize(sy * fw + sx)];
                    const int u = sx + gx, t = sy + gy;
                    if (v == 0 && u >= 0 && t >= 0 && u < int(fine.width) && t < int(fine.height))
                        v = fine.coverage[usize(t * int(fine.width) + u)];
                    sum += v;
                }
            coverage[usize(y * w + x)] =
                static_cast<unsigned char>((sum + trace * trace / 2) / (trace * trace));
        }
    return vectext::GlyphBitmap { static_cast<rstd::uint32_t>(w),
                                  static_cast<rstd::uint32_t>(h),
                                  { double(x0), double(y0) },
                                  scale,
                                  rstd::move(coverage) };
}
// Where a bitmap's ink starts and ends, to a fraction of a pixel: an edge pixel covered c of the
// way has the edge 1 - c into it (exact for straight edges along the pixels)
void InkEdges(const vectext::GlyphBitmap& bitmap, AtlasGlyph& entry) {
    const int w = int(bitmap.width), h = int(bitmap.height);
    if (! w || ! h) return;
    auto at = [&](int x, int y) {
        return bitmap.coverage[usize(y * w + x)] / 255.0;
    };
    auto column = [&](int x) {
        double c {};
        for (int y = 0; y < h; ++y) c = rstd::cmp::max(c, at(x, y));
        return c;
    };
    auto row = [&](int y) {
        double c {};
        for (int x = 0; x < w; ++x) c = rstd::cmp::max(c, at(x, y));
        return c;
    };
    int l = 0, r = w - 1, t = 0, b = h - 1;
    while (l < r && column(l) == 0) ++l;
    while (r > l && column(r) == 0) --r;
    while (t < b && row(t) == 0) ++t;
    while (b > t && row(b) == 0) --b;
    entry.ink_left   = l + 1 - column(l);
    entry.ink_right  = r + column(r);
    entry.ink_top    = t + 1 - row(t);
    entry.ink_bottom = b + row(b);
}
} // namespace

auto OutlinedGlyphCell(double left, double right, double top, double bottom, double ppem)
    -> OutlinedCell {
    // the atlas's em, in atlas pixels
    constexpr double kAtlasEm = 32;
    const double     w = right - left, h = bottom - top;
    if (! (ppem > 0) || ! (w > 0) || ! (h > 0)) return {};
    // (Wallpaper Engine's single-precision sizes, truncated)
    const float per_px = float(kAtlasEm) / float(ppem);
    OutlinedCell cell;
    cell.atlas_w = rstd::cmp::max(1.0, double(int(float(w) * per_px)));
    cell.atlas_h = rstd::cmp::max(1.0, double(int(float(h) * per_px)));
    cell.scale   = rstd::cmp::max(cell.atlas_w, cell.atlas_h) / rstd::cmp::max(w, h);
    cell.left    = left;
    cell.bottom  = bottom;
    cell.ppem    = ppem;
    return cell;
}

auto OutlinedGlyphPlace(double left, double right, double top, double bottom, double ppem,
                        const OutlinedCell& cell) -> GlyphPlace {
    // the room round each glyph in its cell, in atlas pixels
    constexpr double kAtlasEm = 32, kAtlasRoom = 12;
    const double     w = right - left, h = bottom - top;
    if (! (ppem > 0) || ! (w > 0) || ! (h > 0) || ! (cell.ppem > 0)) return {};
    const double room = ppem * kAtlasRoom / kAtlasEm;
    // the cell (with its room) is drawn on the box grown by room
    const double kx = (w + 2 * room) / (cell.atlas_w + 2 * kAtlasRoom);
    const double ky = (h + 2 * room) / (cell.atlas_h + 2 * kAtlasRoom);
    // a cell made at another size holds the glyph at that size's pixels
    const double r = cell.ppem / ppem;
    GlyphPlace   place;
    place.scale_x  = cell.scale * kx * r;
    place.offset_x = left - room + kx * (kAtlasRoom - cell.scale * cell.left);
    // y is down; the atlas is anchored at the box's bottom
    place.scale_y  = cell.scale * ky * r;
    place.offset_y = bottom + room - ky * (kAtlasRoom + cell.scale * cell.bottom);
    return place;
}

auto OutlinedGlyphPlace(double left, double right, double top, double bottom, double ppem)
    -> GlyphPlace {
    return OutlinedGlyphPlace(
        left, right, top, bottom, ppem, OutlinedGlyphCell(left, right, top, bottom, ppem));
}

auto TextResources::Rasterize(const vectext::FontInstance& font, vectext::Index glyph, double scale,
                              double outline) -> Result<AtlasGlyph, vectext::TextError> {
    auto& im = *m_impl;
    if (! vectext::finite(scale) || scale <= 0 || scale > 64)
        return Err(vectext::TextError::InvalidValue);
    if (! vectext::finite(outline) || outline < 0 || outline > 256)
        return Err(vectext::TextError::InvalidValue);
    auto bits = rstd::mem::transmute<rstd::uint64_t>(scale);
    auto key  = outline > 0 ? rstd::format("{}:{}:{}:outline:{}",
                                           font.id(),
                                           glyph,
                                           bits,
                                           rstd::mem::transmute<rstd::uint64_t>(outline))
                            : rstd::format("{}:{}:{}", font.id(), glyph, bits);
    if (auto cached = im.glyphs.get(key.as_str()); cached.is_some())
        return Ok(AtlasGlyph(**cached));
    // an outline is traced from the glyph rasterised finer
    const int trace  = outline > 0 && scale * kOutlineTrace <= 64 ? kOutlineTrace : 1;
    auto      raster = font.rasterize(glyph, scale * trace);
    if (raster.is_err()) return Err(raster.unwrap_err());
    auto bitmap = rstd::move(raster).unwrap();
    if (outline > 0 && bitmap.width && bitmap.height)
        bitmap = StrokeGlyph(bitmap, trace, outline * scale, scale); // (outline in layer units)
    return Store(rstd::move(bitmap), scale, rstd::move(key));
}
auto TextResources::Store(vectext::GlyphBitmap bitmap, double scale, String key)
    -> Result<AtlasGlyph, vectext::TextError> {
    auto& im = *m_impl;
    auto extent = im.options.extent;
    if (extent < 8 || extent > 8192 || ! im.options.max_pages || im.options.max_pages > 64 ||
        rstd::uint64_t(extent) * extent * im.options.max_pages > 268435456 ||
        bitmap.width > extent - 2 || bitmap.height > extent - 2)
        return Err(vectext::TextError::Limit);
    AtlasGlyph entry {
        .width = bitmap.width, .height = bitmap.height, .origin = bitmap.origin, .scale = scale
    };
    InkEdges(bitmap, entry);
    if (bitmap.width && bitmap.height) {
        usize page {};
        for (;;) {
            if (page == im.pages.len()) {
                if (page == usize(im.options.max_pages)) return Err(vectext::TextError::Limit);
                im.pages.push(
                    Arc<AtlasPage>::make(extent, rstd::format("text_atlas_{}_{}", im.id, page)));
            }
            auto& p = *im.pages[page]->m_impl;
            auto  x = p.x, y = p.y, row = p.row;
            if (x + bitmap.width + 2 > extent) {
                x = 0;
                y += row;
                row = 0;
            }
            if (y + bitmap.height + 2 > extent) {
                ++page;
                continue;
            }
            entry.page = static_cast<rstd::uint32_t>(page.to_primitive());
            entry.x    = x + 1;
            entry.y    = y + 1;
            for (unsigned yy = 0; yy < bitmap.height; ++yy)
                for (unsigned xx = 0; xx < bitmap.width; ++xx)
                    (*p.pixels)[usize((entry.y + yy) * extent + entry.x + xx)] =
                        bitmap.coverage[usize(yy * bitmap.width + xx)];
            p.x   = x + bitmap.width + 2;
            p.y   = y;
            p.row = rstd::cmp::max(row, bitmap.height + 2);
            p.MarkDirty(AtlasDirtyRect { entry.x, entry.y, entry.width, entry.height });
            break;
        }
    }
    ++im.rasters;
    (void)im.glyphs.insert(rstd::move(key), AtlasGlyph(entry));
    return Ok(entry);
}
auto TextResources::RasterizeHinted(const vectext::FontSource& font, vectext::Index glyph,
                                    double hint_size, double size, double scale, double outline)
    -> Result<AtlasGlyph, vectext::TextError> {
    auto& im = *m_impl;
    if (! vectext::finite(scale) || scale <= 0 || scale > 64 || ! vectext::finite(size) ||
        size <= 0 || size > 4096 || ! vectext::finite(hint_size) || hint_size <= 0 ||
        hint_size > 4096)
        return Err(vectext::TextError::InvalidValue);
    if (! vectext::finite(outline) || outline < 0 || outline > 256)
        return Err(vectext::TextError::InvalidValue);
    Impl::Font* entry {};
    for (auto& f : im.fonts)
        if (f.source == font) entry = &f;
    if (! entry) return Err(vectext::TextError::InvalidValue);
    auto key = rstd::format("{}:{}:{}:hinted:{}:{}:{}:{}",
                            font.collection,
                            font.source,
                            glyph,
                            rstd::mem::transmute<rstd::uint64_t>(hint_size),
                            rstd::mem::transmute<rstd::uint64_t>(size),
                            rstd::mem::transmute<rstd::uint64_t>(scale),
                            rstd::mem::transmute<rstd::uint64_t>(outline));
    if (auto cached = im.glyphs.get(key.as_str()); cached.is_some())
        return Ok(AtlasGlyph(**cached));
    if (! im.freetype && FT_Init_FreeType(&im.freetype)) return Err(vectext::TextError::InvalidValue);
    if (! entry->face &&
        FT_New_Memory_Face(im.freetype,
                           reinterpret_cast<const FT_Byte*>(entry->bytes.as_slice().as_raw_ptr()),
                           FT_Long(entry->bytes.len().to_primitive()),
                           0,
                           &entry->face))
        return Err(vectext::TextError::InvalidValue);
    // the outline hinted at the cell's size (as the box is), then scaled: to the size drawn, and finer
    // for an outline's tracing
    const int trace = outline > 0 && scale * kOutlineTrace <= 64 ? kOutlineTrace : 1;
    if (FT_Set_Char_Size(entry->face, 0, FT_F26Dot6(hint_size * 64 + 0.5), 72, 72) ||
        FT_Load_Glyph(entry->face, FT_UInt(glyph), FT_LOAD_NO_BITMAP) ||
        entry->face->glyph->format != FT_GLYPH_FORMAT_OUTLINE)
        return Err(vectext::TextError::InvalidValue);
    FT_Outline& shape = entry->face->glyph->outline;
    const double factor = size / hint_size * scale * trace;
    if (factor * hint_size * 1.5 > 8192) return Err(vectext::TextError::Limit);
    FT_Matrix scaling { FT_Fixed(factor * 65536 + 0.5), 0, 0, FT_Fixed(factor * 65536 + 0.5) };
    FT_Outline_Transform(&shape, &scaling);
    FT_BBox cbox;
    FT_Outline_Get_CBox(&shape, &cbox);
    // the pixel grid round the box (y up here; the bitmap is y down from the baseline)
    const long x0 = cbox.xMin >> 6, x1 = (cbox.xMax + 63) >> 6, y0 = cbox.yMin >> 6,
               y1 = (cbox.yMax + 63) >> 6;
    const long w = x1 - x0, h = y1 - y0;
    vectext::GlyphBitmap fine { static_cast<rstd::uint32_t>(w > 0 ? w : 0),
                                static_cast<rstd::uint32_t>(h > 0 ? h : 0),
                                { double(x0), double(-y1) },
                                scale * trace,
                                {} };
    if (w > 0 && h > 0) {
        fine.coverage.resize(usize(w * h), static_cast<unsigned char>(0));
        FT_Outline_Translate(&shape, -x0 * 64, -y0 * 64);
        FT_Bitmap target {};
        target.rows       = unsigned(h);
        target.width      = unsigned(w);
        target.pitch      = int(w);
        target.buffer     = reinterpret_cast<unsigned char*>(fine.coverage.as_mut_ptr().as_raw_ptr());
        target.num_grays  = 256;
        target.pixel_mode = FT_PIXEL_MODE_GRAY;
        // (rows run from the top down, as the bitmap's do)
        if (FT_Outline_Get_Bitmap(im.freetype, &shape, &target))
            return Err(vectext::TextError::InvalidValue);
    }
    auto bitmap = rstd::move(fine);
    if (outline > 0 && bitmap.width && bitmap.height)
        bitmap = StrokeGlyph(bitmap, trace, outline * scale, scale);
    else
        bitmap.scale = scale; // (no ink: nothing to bring down from the finer pixels)
    return Store(rstd::move(bitmap), scale, rstd::move(key));
}
auto EnsureSceneTextResources(Scene& scene) -> Arc<TextResources> {
    auto existing = scene.ExtensionMut<Arc<TextResources>>();
    if (existing.is_none()) {
        scene.InstallExtension(Box<Arc<TextResources>>::make(Arc<TextResources>::make()));
        existing = scene.ExtensionMut<Arc<TextResources>>();
    }
    return (**existing).clone();
}
auto SceneTextResources(Scene& scene) -> TextResources* {
    auto existing = scene.ExtensionMut<Arc<TextResources>>();
    return existing.is_some() ? (**existing).as_ptr().as_raw_ptr() : nullptr;
}
auto TextResources::RegisterPages(Scene& scene) -> bool {
    for (auto& page : m_impl->pages) {
        auto url = page->AtlasUrl();
        if (scene.Texture(url).is_some()) continue;
        auto image = BuildAtlasImage(*page, url);
        if (image.is_none()) return false;
        SceneTexture texture;
        texture.url    = String::make(url);
        texture.sample = (*image)->header.sample;
        scene.RegisterTexture(String::make(url), rstd::move(texture));
        scene.RegisterRuntimeImage(String::make(url), rstd::move(image).unwrap());
    }
    return true;
}

auto BuildAtlasImage(const AtlasPage& face, ref<str> key) -> Option<Arc<owe::Image>> {
    auto dim = face.Extent();
    auto pix = face.AtlasPixels();
    if (dim == 0 || dim == 0 || pix.is_empty()) return None();

    auto img          = Arc<owe::Image>::make();
    img->content->key = rstd::into(key);

    img->header.width         = static_cast<rstd::int32_t>(dim);
    img->header.height        = static_cast<rstd::int32_t>(dim);
    img->header.mapWidth      = img->header.width;
    img->header.mapHeight     = img->header.height;
    img->header.mipmap_larger = false;
    img->header.mipmap_pow2   = false;
    img->header.type          = owe::ImageType::UNKNOWN;
    img->header.format        = owe::TextureFormat::R8;
    img->header.count         = 1;
    img->header.isSprite      = false;
    img->header.sample        = { owe::TextureWrap::CLAMP_TO_EDGE,
                                  owe::TextureWrap::CLAMP_TO_EDGE,
                                  owe::TextureFilter::LINEAR,
                                  owe::TextureFilter::LINEAR };

    img->content->slots.push(vrento::Image::Slot {});
    auto& slot  = img->content->slots[usize(0)];
    slot.width  = img->header.width;
    slot.height = img->header.height;
    slot.mipmaps.push(ImageData {});
    auto& mip  = slot.mipmaps[usize(0)];
    mip.width  = img->header.width;
    mip.height = img->header.height;
    mip.size   = rstd::as_cast<isize>(pix.len());

    // Retain the live atlas storage even when the face is destroyed before upload.
    mip.data = face.RetainAtlasPixels();

    img->FinalizeContent();
    return Some(rstd::move(img));
}

// -- Text shader ----------------------------------------------------------

namespace
{

constexpr auto kTextShaderHlsl = R"hlsl(
[[vk::binding(0, 1)]] cbuffer ww_Uniforms {
    column_major float4x4 g_ModelViewProjectionMatrix;
    float g_TextOpacity;
};

struct VSInput {
    float3 a_Position : a_Position;
    float2 a_TexCoord : a_TexCoord;
    float4 a_Color    : a_Color;
};
struct PSInput {
    float4 sv_pos : SV_Position;
    float2 v_uv   : TEXCOORD0;
    float4 v_col  : COLOR0;
};

PSInput main_vs(VSInput i) {
    PSInput o;
    o.sv_pos = mul(g_ModelViewProjectionMatrix, float4(i.a_Position, 1.0));
    o.v_uv   = i.a_TexCoord;
    o.v_col  = i.a_Color;
    return o;
}

[[vk::combinedImageSampler]][[vk::binding(1, 1)]]
Texture2D<float4> g_Texture0;
[[vk::combinedImageSampler]][[vk::binding(1, 1)]]
SamplerState g_Texture0_sampler;

float4 main_ps(PSInput i) : SV_Target {
    float a = g_Texture0.Sample(g_Texture0_sampler, i.v_uv).r;
    return float4(i.v_col.rgb, i.v_col.a * a * g_TextOpacity);
}
)hlsl"_str;

constexpr auto kTextCopyBackgroundShaderHlsl = R"hlsl(
[[vk::binding(0, 1)]] cbuffer ww_Uniforms {
    column_major float4x4 g_ModelViewProjectionMatrix;
    column_major float4x4 g_EffectModelViewProjectionMatrix;
};

struct VSInput {
    float3 a_Position : a_Position;
    float2 a_TexCoord : a_TexCoord;
};
struct PSInput {
    float4 sv_pos : SV_Position;
    float4 v_proj : TEXCOORD0;
};

PSInput main_vs(VSInput i) {
    float4 pos = float4(i.a_Position, 1.0);
    PSInput o;
    o.sv_pos = mul(g_ModelViewProjectionMatrix, pos);
    o.v_proj = mul(g_EffectModelViewProjectionMatrix, pos);
    return o;
}

[[vk::combinedImageSampler]][[vk::binding(1, 1)]]
Texture2D<float4> g_Texture0;
[[vk::combinedImageSampler]][[vk::binding(1, 1)]]
SamplerState g_Texture0_sampler;

float4 main_ps(PSInput i) : SV_Target {
    float2 uv = i.v_proj.xy / i.v_proj.w;
    return float4(g_Texture0.Sample(g_Texture0_sampler, uv).rgb, 0.0);
}
)hlsl"_str;

Option<Arc<owe::SceneShader>> CompileInlineShader(ref<str> name, ref<str> source) {
    using namespace owe::vulkan;
    const auto                     src = source;
    rstd::array<ShaderCompUnit, 2> units {
        ShaderCompUnit {
            owe::ShaderType::VERTEX, rstd::into(src), "main_vs"_Str, SourceLang::Hlsl },
        ShaderCompUnit {
            owe::ShaderType::FRAGMENT, rstd::into(src), "main_ps"_Str, SourceLang::Hlsl },
    };
    ShaderCompOpt opt {};
    opt.target   = VulkanTarget::Vulkan_1_1;
    opt.optimize = false;

    Vec<Uni_ShaderSpv> spvs;
    if (! CompileAndLinkShaderUnits(units.as_slice(), opt, spvs)) {
        rstd_error("{} shader compile failed", name);
        return None();
    }

    auto shader        = Arc<owe::SceneShader>::make();
    shader->id         = owe::u32();
    shader->name       = rstd::into(name);
    shader->matrix_abi = owe::ShaderMatrixAbi::Hlsl;
    shader->codes.reserve(spvs.len());
    for (auto& spv : spvs) {
        shader->codes.push(rstd::move(spv->spirv));
    }
    shader->sampler_bindings.push(owe::SceneSamplerBinding {
        .texture_slot  = 0,
        .shader_member = "g_Texture0"_Str,
    });
    return Some(rstd::move(shader));
}

} // namespace

Option<Arc<owe::SceneShader>> GetTextSceneShader() {
    static const auto shader = CompileInlineShader("text"_str, kTextShaderHlsl);
    return shader.clone();
}

auto NdcToTexture() -> Eigen::Matrix4d {
    Eigen::Matrix4d m = Eigen::Matrix4d::Zero();
    m(0, 0)           = 0.5;
    m(0, 3)           = 0.5;
    m(1, 1)           = -0.5;
    m(1, 3)           = 0.5;
    m(2, 2)           = 1.0;
    m(3, 3)           = 1.0;
    return m;
}

Option<Arc<owe::SceneShader>> GetTextCopyBackgroundSceneShader() {
    static const auto shader =
        CompileInlineShader("text_copybackground"_str, kTextCopyBackgroundShaderHlsl);
    return shader.clone();
}

auto TextOpacityUniformSource::Describe(mut_ref<dyn<UniformBindingSink>> sink) const
    -> Result<empty, UniformError> {
    auto result = sink->Bind(
        UniformOutputId { .value = u32(static_cast<rstd::uint32_t>(TextOpacityOutput::Opacity)) },
        "g_TextOpacity"_str,
        UniformValueShape::Float(u32(1)));
    if (result.is_err()) return Err(rstd::move(result).unwrap_err_unchecked());
    return Ok(empty {});
}

auto TextOpacityUniformSource::Version(ref<dyn<UniformUpdateContext>> context) const -> u64 {
    return context->Frame()->revision;
}

auto TextOpacityUniformSource::Evaluate(ref<dyn<UniformUpdateContext>>,
                                        mut_ref<dyn<UniformValueSink>> sink) const
    -> Result<empty, UniformError> {
    const auto id =
        UniformOutputId { .value = u32(static_cast<rstd::uint32_t>(TextOpacityOutput::Opacity)) };
    if (! sink->Wants(id)) return Ok(empty {});
    const float opacity = m_node.is_some() ? (**m_node).EffectiveAlpha() : 1.0f;
    const auto  value   = UniformValue(ShaderValue(opacity));
    return sink->Write(id, value.View());
}

auto TextUniformSource::Describe(rstd::mut_ref<rstd::dyn<UniformBindingSink>> sink) const
    -> rstd::Result<rstd::empty, UniformError> {
    auto bind = [&](TextUniformOutput output, ref<str> name) {
        return sink->Bind(
            UniformOutputId {
                .value = rstd::u32(static_cast<rstd::uint32_t>(output)),
            },
            name,
            UniformValueShape::Matrix(rstd::u32(4), rstd::u32(4)));
    };
    auto model = bind(TextUniformOutput::ModelViewProjection, G_MVP);
    if (model.is_err()) return rstd::Err(rstd::move(model).unwrap_err_unchecked());
    auto effect = bind(TextUniformOutput::EffectModelViewProjection, G_EMVP);
    if (effect.is_err()) return rstd::Err(rstd::move(effect).unwrap_err_unchecked());
    return rstd::Ok(rstd::empty {});
}

auto TextUniformSource::Version(rstd::ref<rstd::dyn<UniformUpdateContext>> context) const
    -> rstd::u64 {
    return context->Frame()->revision;
}

auto TextUniformSource::Evaluate(rstd::ref<rstd::dyn<UniformUpdateContext>>,
                                 rstd::mut_ref<rstd::dyn<UniformValueSink>> sink) const
    -> rstd::Result<rstd::empty, UniformError> {
    if (m_state->camera.is_none()) return rstd::Ok(rstd::empty {});

    auto write = [&](TextUniformOutput      output,
                     const Eigen::Matrix4d& matrix) -> rstd::Result<rstd::empty, UniformError> {
        const auto id = UniformOutputId {
            .value = rstd::u32(static_cast<rstd::uint32_t>(output)),
        };
        if (! sink->Wants(id)) return rstd::Ok(rstd::empty {});
        const auto value = UniformValue(ShaderValue::fromMatrix(matrix));
        return sink->Write(id, value.View());
    };

    m_state->node->UpdateTrans();
    const Eigen::Matrix4d model  = (**m_state->camera).GetViewProjectionMatrix() *
                                   m_state->node->ModelTrans() * m_state->node->GeometryTransform();
    auto                  result = write(TextUniformOutput::ModelViewProjection, model);
    if (result.is_err()) return result;

    if (! m_state->effect_projection) return rstd::Ok(rstd::empty {});
    auto& projection_node = *(*m_state->effect_projection)->node;
    projection_node.UpdateTrans();
    Eigen::Matrix4d effect_model =
        projection_node.ModelTrans() * projection_node.GeometryTransform();
    const auto& size = (*m_state->effect_projection)->size;
    if (size[rstd::usize(0)] > 0.0f && size[rstd::usize(1)] > 0.0f) {
        effect_model =
            effect_model *
            Eigen::Affine3d(Eigen::Scaling(static_cast<double>(size[rstd::usize(0)]) * 0.5,
                                           static_cast<double>(size[rstd::usize(1)]) * 0.5,
                                           1.0))
                .matrix();
    }
    const Eigen::Matrix4d effect_view = m_state->active_camera.is_some()
                                            ? (**m_state->active_camera).GetViewProjectionMatrix()
                                            : (**m_state->camera).GetViewProjectionMatrix();
    return write(TextUniformOutput::EffectModelViewProjection,
                 NdcToTexture() * effect_view * effect_model);
}

auto TextAnchorOffset(ref<str> horizontal, ref<str> vertical, float width, float height,
                      float descent) -> array<float, 2> {
    array<float, 2> offset { 0.0f, 0.0f };
    if (horizontal->contains("left"_str)) offset[usize(0)] += width * 0.5f;
    if (horizontal->contains("right"_str)) offset[usize(0)] -= width * 0.5f;
    if (vertical->contains("top"_str))
        offset[usize(1)] -= height * 0.5f;
    else if (vertical->contains("bottom"_str))
        offset[usize(1)] += height * 0.5f;
    else
        offset[usize(1)] -= descent * 0.5f;
    return offset;
}

auto PointsToPixels(double points) -> double {
    if (! (points > 0.0)) return 1.0; // (and NaN)
    return rstd::cmp::min(1024.0, rstd::cmp::max(1.0, points * 4.0 * 25.0 / 24.0));
}

TextGeometry ResolveTextGeometry(const TextGeometryPolicy& policy,
                                 const TextLayoutMetrics&  metrics) {
    auto positive = [](float value, float fallback) {
        return value > 0.0f ? value : fallback;
    };
    const float frame_w = positive(policy.frame_width, 1.0f);
    const float frame_h = positive(policy.frame_height, 1.0f);
    const float text_w  = positive(metrics.text_width, 1.0f);
    const float text_h  = positive(metrics.text_height, 1.0f);
    const float src_w   = positive(metrics.source_width, text_w);
    const float src_h   = positive(metrics.source_height, text_h);
    const float pad     = rstd::cmp::max(metrics.padding, 0.0f);
    const float pad_y   = metrics.padding_y < 0.0f ? pad : metrics.padding_y;
    const float src_cx  = f32(metrics.source_center_x).is_finite() ? metrics.source_center_x : 0.0f;
    const float src_cy  = f32(metrics.source_center_y).is_finite() ? metrics.source_center_y : 0.0f;

    // The box reaches its background gap below the text; the render target is centred on the
    // text, so it reaches as far above, where the box leaves it clear.
    // Ink above the line grows the box upward; the target reaches as far below.
    const float gap =
        rstd::cmp::max(rstd::cmp::max(metrics.background_gap, metrics.background_overflow), 0.0f);
    const float text_bbox_w = text_w + 2.0f * pad;
    const float text_bbox_h = text_h + 2.0f * pad_y + 2.0f * gap;
    const float src_bbox_w  = src_w + 2.0f * pad;
    const float src_bbox_h  = src_h + 2.0f * pad_y;

    const float dynamic_w = rstd::cmp::max(
        1024.0f, rstd::cmp::max(frame_w * 3.0f, rstd::cmp::max(text_bbox_w, src_bbox_w)));
    const float dynamic_h = rstd::cmp::max(
        256.0f, rstd::cmp::max(frame_h * 2.0f, rstd::cmp::max(text_bbox_h, src_bbox_h)));
    const bool dynamic_effect = policy.dynamic && policy.has_effect;

    const float dynamic_effect_w = rstd::cmp::max(text_bbox_w, frame_w);
    const float dynamic_effect_h = rstd::cmp::max(text_bbox_h, frame_h);
    // Text drawn with its box keeps the whole box (layout and padding) in its render target, as
    // it is drawn and sampled over that box.
    const float static_w =
        policy.preserve_text_bbox ? rstd::cmp::max(text_bbox_w, src_bbox_w) : src_bbox_w;
    const float static_h =
        policy.preserve_text_bbox ? rstd::cmp::max(text_bbox_h, src_bbox_h) : src_bbox_h;
    // An effect works on the text's box and padding, whatever the layer's authored size: a wide
    // text shows whole over a smaller size, and a short one's effect hugs it (text-effect-frame).
    const float effect_w = rstd::cmp::max(text_bbox_w, src_bbox_w);
    const float effect_h = rstd::cmp::max(text_bbox_h, src_bbox_h);
    const float rt_max_w = policy.dynamic ? (! policy.has_effect ? dynamic_w : dynamic_effect_w)
                                          : (policy.has_effect ? effect_w : static_w);
    const float rt_max_h = policy.dynamic ? (! policy.has_effect ? dynamic_h : dynamic_effect_h)
                                          : (policy.has_effect ? effect_h : static_h);

    TextGeometry out;
    // A layer another layer samples has a composite of its text's box too, not of its authored size
    // (text-composite-blend: Wallpaper Engine's sampled text starts at its top left and isn't cut).
    // (script-written text included: not the spare room dynamic text gets)
    out.rt_width  = policy.frame_bound ? rstd::cmp::max(text_bbox_w, src_bbox_w)
                                       : rstd::cmp::max(rt_max_w, src_bbox_w);
    out.rt_height = policy.frame_bound ? rstd::cmp::max(text_bbox_h, src_bbox_h)
                                       : rstd::cmp::max(rt_max_h, src_bbox_h);
    out.effect_frame_width  = frame_w;
    out.effect_frame_height = frame_h;

    if (! policy.has_effect) {
        const bool tight_bbox = ! policy.preserve_text_bbox;
        out.draw_width        = tight_bbox ? src_w : text_bbox_w;
        out.draw_height       = tight_bbox ? src_h : text_bbox_h;
        out.draw_offset_x     = tight_bbox ? src_cx : 0.0f;
        out.draw_offset_y     = tight_bbox ? src_cy : 0.0f;
        out.uv_source_width   = tight_bbox ? src_w : text_bbox_w;
        out.uv_source_height  = tight_bbox ? src_h : text_bbox_h;
        return out;
    }

    if (dynamic_effect) {
        out.draw_width          = dynamic_effect_w;
        out.draw_height         = dynamic_effect_h;
        out.uv_source_width     = out.draw_width;
        out.uv_source_height    = out.draw_height;
        out.effect_frame_width  = out.uv_source_width;
        out.effect_frame_height = out.uv_source_height;
        return out;
    }

    out.draw_width          = effect_w;
    out.draw_height         = effect_h;
    out.uv_source_width     = effect_w;
    out.uv_source_height    = effect_h;
    out.effect_frame_width  = effect_w;
    out.effect_frame_height = effect_h;
    return out;
}

struct TextLayouter::Impl {
    Arc<TextResources>          resources;
    TextFont                    font;
    Arc<SceneMesh>              mesh;
    TextLayoutStyle             style;
    rstd::size_t                peak;
    Scene*                      scene;
    String                      text;
    Option<vectext::TextLayout> layout;
    TextLayoutMetrics           metrics;
    Vec<rstd::size_t>           capacities;
    Impl(Arc<TextResources> r, TextFont f, Arc<SceneMesh> m, TextLayoutStyle s, rstd::size_t p,
         Scene* sc)
        : resources(rstd::move(r)),
          font(rstd::move(f)),
          mesh(rstd::move(m)),
          style(rstd::move(s)),
          peak(p),
          scene(sc) {}
    auto Update(ref<str> next, double size, ref<str> alignment)
        -> Result<empty, vectext::TextError> {
        vectext::TextRequest request;
        request.bytes        = Some(next->as_bytes());
        request.invalid_text = vectext::InvalidText::Replace;
        request.family       = font.family.is_empty() ? "sans"_str : font.family.as_str();
        request.source       = font.source;
        request.size         = size;
        if (style.wrap_width > 0) request.width = Some(double(style.wrap_width));
        request.tabs       = vectext::TextTabs::Ignore;
        request.whitespace = vectext::TextWhitespace::TrimWrap;
        request.max_lines  = style.max_rows;
        request.overflow   = style.row_limit_ellipsis ? vectext::TextOverflow::ThreeDots
                                                      : vectext::TextOverflow::Clip;
        request.alignment  = alignment->contains("left"_str)    ? vectext::TextAlignment::Left
                             : alignment->contains("right"_str) ? vectext::TextAlignment::Right
                                                                : vectext::TextAlignment::Center;
        auto built         = resources->Layout(request);
        if (built.is_err()) return Err(built.unwrap_err());
        auto output = rstd::move(built).unwrap();
        struct Quad {
            AtlasGlyph      atlas;
            float           left, right, bottom, top;
            array<float, 4> color;
            // text along a path: the glyph it belongs to (-1 for a background box), and, once placed, its four
            // corners (top left, top right, bottom right, bottom left)
            int             glyph { -1 };
            bool            placed { false };
            float           corners[8] {};
        };
        // text along a path: where each glyph's pen is along the text's advance axis and its baseline
        struct PathGlyph {
            float start {}, end {}, baseline {};
            int   line {};
        };
        Vec<PathGlyph> path_glyphs;
        const bool     along_path = style.path_unit != TextPathUnit::None && style.path_placer.is_some();
        Vec<Quad>         quads;
        TextLayoutMetrics measured;
        const auto        bounds = output.typographic_bounds();
        // Wallpaper Engine places text by its ink, not its advances: a line spans from its pen,
        // or from ink that hangs left of it, to its ink's right edge; lines align against the
        // widest span, and ink left of a pen moves every line right by that much. Wrapped text
        // is no wider than its lines either.
        // It also moves the pen by whole pixels, each letter's advance rounded down, and kerns
        // letter pairs (text-kerning).
        const auto  glyphs  = output.glyphs();
        const auto* kerning = font.source.is_some() ? resources->Kerning(*font.source) : nullptr;
        const auto  kern    = [&](usize index, usize end) -> float {
            if (kerning == nullptr || index + usize(1) >= end) return 0.0f;
            const auto& left  = glyphs[index];
            const auto& right = glyphs[index + usize(1)];
            if (left.missing || right.missing || left.synthetic || right.synthetic ||
                left.font != right.font)
                return 0.0f;
            return float(kerning->Pair(rstd::uint32_t(left.glyph), rstd::uint32_t(right.glyph)) *
                         size / kerning->UnitsPerEm());
        };
        // A line's leading spaces don't move its pen, and a line ending in spaces reaches to the pen
        // of its last one (text-pair-advance: Wallpaper Engine measures a line by its advances but
        // the last, plus the last letter's ink, and a space has none).
        Vec<float> glyph_pen;   // each glyph's pen, from its line's start
        Vec<float> line_first;  // how far that moves each line's first letter
        Vec<float> line_shift;  // how far that moves each line's last letter
        Vec<float> line_spaces; // where a line ending in spaces reaches: its last space's pen
        glyph_pen.resize(glyphs.len(), 0.0f);
        for (auto& line : output.lines()) {
            float pen {}, first {}, shift {}, spaces {};
            bool  inked {};
            for (auto index = usize(line.glyph_start); index < usize(line.glyph_end); ++index) {
                const auto& glyph = glyphs[index];
                glyph_pen[index]  = pen;
                if (glyph.drawable) {
                    shift = pen - float(glyph.position.x - line.logical.x);
                    if (! inked) first = shift;
                    inked = true;
                    spaces = 0.0f;
                } else if (! inked) {
                    continue; // a leading space
                } else {
                    spaces = pen; // a space after ink: the line reaches its pen if no ink follows
                }
                pen += f32(float(glyph.advance) + kern(index, usize(line.glyph_end)))
                           .floor()
                           .to_primitive();
            }
            line_first.push(float(first));
            line_shift.push(float(shift));
            line_spaces.push(float(spaces));
        }
        const auto span = [&](usize index) -> array<float, 2> {
            const auto& line = output.lines()[index];
            if (line.ink.width == 0) return { 0.0f, 0.0f };
            const float ink = float(line.ink.x - line.logical.x);
            return { ink + line_first[index],
                     rstd::cmp::max(ink + float(line.ink.width) + line_shift[index],
                                    line_spaces[index]) };
        };
        Vec<float> line_pen; // where each line's pen starts, from the text's left edge
        measured.text_width = float(bounds.width);
        if (! output.lines().is_empty()) {
            float hang {}, ink_right {}, widest {};
            for (usize index {}; index < output.lines().len(); ++index) {
                const auto [left, right] = span(index);
                hang                     = rstd::cmp::min(hang, left);
                ink_right                = rstd::cmp::max(ink_right, right);
                widest = rstd::cmp::max(widest, right - rstd::cmp::min(left, 0.0f));
            }
            const float share = request.alignment == vectext::TextAlignment::Center  ? 0.5f
                                : request.alignment == vectext::TextAlignment::Right ? 1.0f
                                                                                     : 0.0f;
            for (usize index {}; index < output.lines().len(); ++index) {
                const auto [left, right] = span(index);
                line_pen.push(
                    float(share * (widest - (right - rstd::cmp::min(left, 0.0f))) - hang));
            }
            measured.text_width = ink_right - hang;
        }
        // Wallpaper Engine moves down a line by the font's line height in whole pixels, where owe's
        // lines are its ascent and descent each rounded up (text-composite-lines: DejaVu at 20
        // points, 97 against 98); each line is lifted by the difference, and the text is that much
        // shorter.
        Vec<float> line_lift;
        {
            float lift {};
            for (usize index {}; index < output.lines().len(); ++index) {
                const auto& line = output.lines()[index];
                if (index > usize() && kerning != nullptr) {
                    const auto& above = output.lines()[index - usize(1)];
                    const float step  = float(line.baseline - above.baseline);
                    const float whole = float(kerning->LineHeight(size));
                    if (whole > 0.0f && step > whole) lift += step - whole;
                }
                line_lift.push(float(lift));
            }
        }
        measured.text_height = float(bounds.height) -
                               (line_lift.is_empty() ? 0.0f : line_lift[line_lift.len() - usize(1)]);
        // (text along a path) each glyph's pen from the text's left edge, and its line's baseline
        // in the layout's units (y up, as the quads are)
        if (along_path) {
            path_glyphs.resize(glyphs.len(), PathGlyph {});
            for (usize line_index {}; line_index < output.lines().len(); ++line_index) {
                const auto& line     = output.lines()[line_index];
                const float baseline = measured.text_height / 2 - float(line.baseline - bounds.y) +
                                       line_lift[line_index];
                for (auto index = usize(line.glyph_start); index < usize(line.glyph_end); ++index) {
                    const auto& glyph = glyphs[index];
                    auto&       entry = path_glyphs[index];
                    entry.start       = line_pen[line_index] + glyph_pen[index];
                    entry.end         = entry.start + f32(float(glyph.advance) +
                                                          kern(index, usize(line.glyph_end)))
                                                          .floor()
                                                          .to_primitive();
                    entry.baseline = baseline;
                    entry.line     = int(line_index.to_primitive());
                }
            }
        }
        measured.source_width  = measured.text_width;
        measured.source_height = measured.text_height;
        measured.padding       = style.padding;
        measured.padding_y     = style.padding_y;
        if (style.opaquebackground)
            measured.background_gap =
                rstd::cmp::max(float(output.logical_bounds().height - bounds.height), 0.0f);
        if (! output.lines().is_empty())
            measured.descent = float(output.lines()[output.lines().len() - usize(1)].descent);
        auto pages = resources->Pages();
        if (pages.is_empty()) return Err(vectext::TextError::Limit);
        if (style.opaquebackground && ! along_path) {
            auto pad   = style.padding;
            auto pad_y = style.padding_y < 0.0f ? pad : style.padding_y;
            quads.push(Quad { AtlasGlyph { .x = 1, .y = 1, .width = 2, .height = 2 },
                              -measured.text_width / 2 - pad,
                              measured.text_width / 2 + pad,
                              -measured.text_height / 2 - pad_y - measured.background_gap,
                              measured.text_height / 2 + pad_y,
                              { style.background_color[usize()] * style.background_brightness,
                                style.background_color[usize(1)] * style.background_brightness,
                                style.background_color[usize(2)] * style.background_brightness,
                                1.0f } });
        }
        // Wallpaper Engine's outline: each letter grown by the thickness, in the outline colour,
        // behind the letters (text-outline). It doesn't count towards the ink's bounds.
        const bool outlined = style.outline && style.outline_thickness > 0;
        Vec<Quad>  outlines;
        bool       have_bounds {};
        float      minx {}, maxx {}, miny {}, maxy {};
        for (usize index {}; index < glyphs.len(); ++index) {
            const auto& glyph = glyphs[index];
            if (! glyph.drawable) continue;
            // outlined text on a scaled layer is rasterised finer (Wallpaper Engine's distance atlas
            // stays sharp at any scale); the glyph's bitmap is then in raster_scale pixels a unit
            const double rs     = outlined ? rstd::cmp::max(1.0, double(style.raster_scale)) : 1.0;
            auto         raster = resources->Rasterize(output.fonts()[usize(glyph.font)], glyph.glyph, rs);
            if (raster.is_err()) return Err(raster.unwrap_err());
            auto atlas = raster.unwrap();
            if (! atlas.width || ! atlas.height) continue;
            // its corner and ink, in layer units
            const double ox = atlas.origin.x / rs, oy = atlas.origin.y / rs;
            float left = line_pen[usize(glyph.line)] + glyph_pen[index] + float(ox) -
                         measured.text_width / 2;
            float top =
                measured.text_height / 2 - float(glyph.position.y - bounds.y + oy) +
                line_lift[usize(glyph.line)];
            float right  = left + float(atlas.width / atlas.scale),
                  bottom = top - float(atlas.height / atlas.scale);
            if (! have_bounds) {
                minx        = left;
                maxx        = right;
                miny        = bottom;
                maxy        = top;
                have_bounds = true;
            } else {
                minx = rstd::cmp::min(minx, left);
                maxx = rstd::cmp::max(maxx, right);
                miny = rstd::cmp::min(miny, bottom);
                maxy = rstd::cmp::max(maxy, top);
            }
            float fill_left = left, fill_right = right, fill_bottom = bottom, fill_top = top;
            if (outlined) {
                // the letter and its outline are drawn where Wallpaper Engine's distance atlas has
                // them (text-outline-offset), from the letter's hinted box in whole pixels; for a
                // font without its file (a system font), the ink's edges rounded as hinting has them
                auto round = [](double v) {
                    return f64(v + 0.5).floor().to_primitive();
                };
                double box[4] { round(ox + atlas.ink_left / rs),
                                round(oy + atlas.ink_top / rs),
                                round(ox + atlas.ink_right / rs),
                                round(oy + atlas.ink_bottom / rs) };
                bool   hinted_font = false;
                if (font.source.is_some() && glyph.font == 0)
                    if (auto hinted = resources->HintedGlyphBox(*font.source, glyph.glyph, size);
                        hinted.is_some()) {
                        for (int i = 0; i < 4; ++i) box[i] = double((*hinted)[usize(i)]);
                        hinted_font = true;
                    }
                // (Wallpaper Engine draws a font's glyph from the cell of the first size it drew it at)
                auto cell      = OutlinedGlyphCell(box[0], box[2], box[1], box[3], round(size));
                cell.hint_size = size;
                if (hinted_font && cell.ppem > 0)
                    cell = resources->SharedOutlinedCell(*font.source, glyph.glyph, cell);
                const auto place =
                    OutlinedGlyphPlace(box[0], box[2], box[1], box[3], round(size), cell);
                // the letter and its outline are the glyph's outline hinted at the cell's size
                // (which is where Wallpaper Engine's atlas takes them from: a bar of 2.4 pixels at
                // 29 an em is 3 there, and 12 at 117), else the glyph as rasterised
                auto shape = AtlasGlyph(atlas);
                Option<AtlasGlyph> hinted_shape, hinted_grown;
                if (hinted_font && cell.hint_size > 0) {
                    auto flat = resources->RasterizeHinted(
                        *font.source, glyph.glyph, cell.hint_size, size, rs);
                    auto grown_h = resources->RasterizeHinted(
                        *font.source, glyph.glyph, cell.hint_size, size, rs, style.outline_thickness);
                    if (flat.is_ok() && grown_h.is_ok()) {
                        hinted_shape = Some(flat.unwrap());
                        hinted_grown = Some(grown_h.unwrap());
                    }
                }
                AtlasGlyph outline;
                if (hinted_shape.is_some()) {
                    shape   = *hinted_shape;
                    outline = *hinted_grown;
                } else {
                    auto grown = resources->Rasterize(
                        output.fonts()[usize(glyph.font)], glyph.glyph, rs, style.outline_thickness);
                    if (grown.is_err()) return Err(grown.unwrap_err());
                    outline = grown.unwrap();
                }
                // a glyph point x (y down) is at left - origin.x + x (top + origin.y - y)
                auto px = [&](double x) {
                    return float(place.scale_x * x + place.offset_x - x);
                };
                auto py = [&](double y) {
                    return float(place.scale_y * y + place.offset_y - y);
                };
                const double sx = shape.origin.x / rs, sy = shape.origin.y / rs;
                const float  sleft = left + float(sx - ox);
                const float  stop  = top - float(sy - oy);
                const double ow = shape.width / shape.scale, oh = shape.height / shape.scale;
                const double gx = outline.origin.x / rs, gy = outline.origin.y / rs;
                const double gw = outline.width / outline.scale,
                             gh = outline.height / outline.scale;
                fill_left       = sleft + px(sx);
                fill_right      = sleft + float(ow) + px(sx + ow);
                fill_top        = stop - py(sy);
                fill_bottom     = stop - float(oh) - py(sy + oh);
                float out_left  = sleft + float(gx - sx);
                float out_top   = stop - float(gy - sy);
                outlines.push(Quad { outline,
                                     out_left + px(gx),
                                     out_left + float(gw) + px(gx + gw),
                                     out_top - float(gh) - py(gy + gh),
                                     out_top - py(gy),
                                     { style.outline_color[usize()],
                                       style.outline_color[usize(1)],
                                       style.outline_color[usize(2)],
                                       style.alpha } });
                outlines[outlines.len() - usize(1)].glyph = int(index.to_primitive());
                // the letter itself (below) is the hinted one
                atlas = shape;
            }
            quads.push(Quad { atlas,
                              fill_left,
                              fill_right,
                              fill_bottom,
                              fill_top,
                              { style.color[usize()],
                                style.color[usize(1)],
                                style.color[usize(2)],
                                style.alpha } });
            quads[quads.len() - usize(1)].glyph = int(index.to_primitive());
            if (quads.len() > usize(peak)) return Err(vectext::TextError::Limit);
        }
        if (! outlines.is_empty()) {
            // behind the letters, after a background box
            const usize first = style.opaquebackground ? usize(1) : usize();
            Vec<Quad>   ordered;
            for (usize i {}; i < first; ++i) ordered.push(Quad(quads[i]));
            for (auto& quad : outlines) ordered.push(Quad(quad));
            for (usize i = first; i < quads.len(); ++i) ordered.push(Quad(quads[i]));
            quads = rstd::move(ordered);
        }
        if (quads.len() > usize(peak)) return Err(vectext::TextError::Limit);
        // The background box takes in ink that rises above the line (the text keeps its place).
        if (style.opaquebackground && have_bounds && maxy > measured.text_height / 2) {
            measured.background_overflow = maxy - measured.text_height / 2;
            quads[usize()].top += measured.background_overflow;
        }
        if (have_bounds && style.wrap_width <= 0) {
            measured.source_width    = rstd::cmp::max(maxx - minx, 1.0f);
            measured.source_height   = rstd::cmp::max(maxy - miny, 1.0f);
            measured.source_center_x = (minx + maxx) / 2;
            measured.source_center_y = (miny + maxy) / 2;
            if (style.mesh_origin == TextMeshOrigin::InkBounds && ! along_path)
                for (auto& quad : quads) {
                    quad.left -= measured.source_center_x;
                    quad.right -= measured.source_center_x;
                    quad.bottom -= measured.source_center_y;
                    quad.top -= measured.source_center_y;
                }
        }
        // Text along a path: each character or word goes where the placer puts it. A unit's quads keep their
        // place relative to its centre on the advance axis, with the text's first baseline (moved by the text's
        // vertical alignment) on the path, and turn with the unit.
        if (along_path) {
            // the units: the drawn glyphs, or the runs of them a space doesn't break
            Vec<int>             unit_of;
            Vec<TextPathRecord>  records;
            unit_of.resize(glyphs.len(), -1);
            float first_baseline {}, ascent {}, last_offset {};
            bool  first {true};
            int   previous_line = -1, previous_glyph = -1;
            for (usize index {}; index < glyphs.len(); ++index) {
                const auto& glyph = glyphs[index];
                if (! glyph.drawable) continue;
                const auto& entry = path_glyphs[index];
                if (first) {
                    first_baseline = entry.baseline;
                    ascent         = float(output.lines()[usize(glyph.line)].ascent);
                    first          = false;
                }
                const bool joins = style.path_unit == TextPathUnit::Words && ! records.is_empty() &&
                                   entry.line == previous_line &&
                                   previous_glyph == int(index.to_primitive()) - 1;
                if (joins) {
                    auto& record = records[records.len() - usize(1)];
                    record.start = rstd::cmp::min(record.start, entry.start);
                    record.end   = rstd::cmp::max(record.end, entry.end);
                } else {
                    records.push(TextPathRecord { .start  = entry.start,
                                                  .end    = entry.end,
                                                  .offset = entry.baseline - first_baseline });
                }
                last_offset            = entry.baseline - first_baseline;
                unit_of[index]         = int(records.len().to_primitive()) - 1;
                previous_line          = entry.line;
                previous_glyph         = int(index.to_primitive());
            }
            float text_start {}, text_end {};
            for (usize i {}; i < records.len(); ++i) {
                text_start = i == usize() ? records[i].start : rstd::cmp::min(text_start, records[i].start);
                text_end   = i == usize() ? records[i].end : rstd::cmp::max(text_end, records[i].end);
            }
            auto placements = (**style.path_placer)(records.as_slice(), text_start, text_end);
            // the part of the text on the path: the first baseline, the text's top (an ascent below it) or
            // the middle of the block of lines (FUN_14028a8c0 / FUN_1401bd2f0's alignment shift)
            const float shift = style.path_valign.as_str().contains("top"_str)
                                    ? -ascent
                                : style.path_valign.as_str().contains("bottom"_str)
                                    ? 0.0f
                                    : -(ascent + last_offset) * 0.5f;
            Vec<Quad> kept;
            for (usize i {}; i < quads.len(); ++i) {
                auto& quad = quads[i];
                if (quad.glyph < 0) continue;
                const int unit = unit_of[usize(quad.glyph)];
                if (unit < 0 || usize(unit) >= placements.len()) continue;
                const auto& place = placements[usize(unit)];
                if (! place.visible) continue;
                const auto& record = records[usize(unit)];
                const float centre = (record.start + record.end) * 0.5f;
                // the quad's x from the text's left edge (the quads are centred on the text)
                const float x_from_edge = measured.text_width / 2;
                const float xs[4] { quad.left, quad.right, quad.right, quad.left };
                const float ys[4] { quad.top, quad.top, quad.bottom, quad.bottom };
                for (int corner = 0; corner < 4; ++corner) {
                    const float dx = xs[corner] + x_from_edge - centre;
                    const float dy = ys[corner] - first_baseline - record.offset + shift;
                    quad.corners[corner * 2]     = place.origin[usize()] + place.x_axis[usize()] * dx +
                                                   place.y_axis[usize()] * dy;
                    quad.corners[corner * 2 + 1] = place.origin[usize(1)] + place.x_axis[usize(1)] * dx +
                                                   place.y_axis[usize(1)] * dy;
                }
                quad.placed = true;
                kept.push(Quad(quad));
            }
            quads = rstd::move(kept);
        }
        Vec<SceneMesh::Submesh> parts;
        Vec<rstd::size_t>       next_capacities;
        bool                    topology {};
        usize                   begin {};
        do {
            auto page = begin < quads.len() ? quads[begin].atlas.page : 0;
            auto end  = begin;
            while (end < quads.len() && quads[end].atlas.page == page) ++end;
            auto count      = (end - begin).to_primitive();
            auto part_index = parts.len();
            // The capacity grows in steps (8, 16, 32, ...), not by a letter at a time: a bigger capacity changes the mesh's
            // layout and rebuilds the render graph (24 ms with 100 text layers), a text within it only updates data.
            rstd::size_t capacity = 8;
            while (capacity < count) capacity *= 2;
            if (part_index < capacities.len() && part_index < mesh->Submeshes().len() &&
                mesh->Submeshes()[part_index].material_slot == u32(page))
                capacity = rstd::cmp::max(capacity, capacities[part_index]);
            if (part_index >= capacities.len() || capacity != capacities[part_index] ||
                part_index >= mesh->Submeshes().len() ||
                mesh->Submeshes()[part_index].material_slot != u32(page))
                topology = true;
            next_capacities.push(rstd::size_t(capacity));
            Vec<float>          positions, uv, colors;
            Vec<rstd::uint32_t> indices;
            positions.resize(usize(capacity * 12), 0);
            uv.resize(usize(capacity * 8), 0);
            colors.resize(usize(capacity * 16), 0);
            indices.resize(usize(capacity * 6), 0);
            auto extent = float(resources->Pages()[usize(page)]->Extent());
            for (auto i = begin; i < end; ++i) {
                auto& q = quads[i];
                auto  n = (i - begin).to_primitive();
                float pos[] { q.left,  q.top,    0, q.right, q.top,    0,
                              q.right, q.bottom, 0, q.left,  q.bottom, 0 };
                if (q.placed)
                    for (unsigned corner = 0; corner < 4; ++corner) {
                        pos[corner * 3]     = q.corners[corner * 2];
                        pos[corner * 3 + 1] = q.corners[corner * 2 + 1];
                    }
                auto  l = q.atlas.x / extent, r = (q.atlas.x + q.atlas.width) / extent;
                auto  t = q.atlas.y / extent, b = (q.atlas.y + q.atlas.height) / extent;
                float tex[] { l, t, r, t, r, b, l, b };
                for (unsigned j = 0; j < 12; ++j) positions[usize(n * 12 + j)] = pos[j];
                for (unsigned j = 0; j < 8; ++j) uv[usize(n * 8 + j)] = tex[j];
                for (unsigned j = 0; j < 16; ++j) colors[usize(n * 16 + j)] = q.color[usize(j % 4)];
                unsigned order[] { 0, 1, 2, 0, 2, 3 };
                for (unsigned j = 0; j < 6; ++j)
                    indices[usize(n * 6 + j)] = static_cast<rstd::uint32_t>(n * 4 + order[j]);
            }
            SceneMesh::Submesh part;
            part.material_slot   = u32(page);
            part.preserve_output = ! parts.is_empty();
            SceneVertexArray vertex({ { .name = "a_Position"_Str, .type = VertexType::FLOAT3 },
                                      { .name = "a_TexCoord"_Str, .type = VertexType::FLOAT2 },
                                      { .name = "a_Color"_Str, .type = VertexType::FLOAT4 } },
                                    usize(capacity * 4));
            vertex.SetVertex(WE_IN_POSITION, positions.as_slice());
            vertex.SetVertex(WE_IN_TEXCOORD, uv.as_slice());
            vertex.SetVertex(WE_IN_COLOR, colors.as_slice());
            part.vertex_arrays.push(rstd::move(vertex));
            SceneIndexArray index(usize(capacity * 6));
            index.Assign(usize(), indices.as_slice());
            index.SetRenderDataCount(usize(count * 6));
            part.index_arrays.push(rstd::move(index));
            parts.push(rstd::move(part));
            begin = end;
        } while (begin < quads.len());
        if (scene && ! resources->RegisterPages(*scene)) return Err(vectext::TextError::Raster);
        auto& materials = mesh->MaterialSlots();
        if (materials.is_empty()) materials.push(Arc<SceneMaterial>::make());
        for (usize i = materials.len(); i < resources->Pages().len(); ++i) {
            auto material = Arc<SceneMaterial>::make(*materials[usize()]);
            material->texture_sources.clear();
            material->textures.clear();
            material->textures.push(String::make(resources->Pages()[i]->AtlasUrl()));
            materials.push(rstd::move(material));
            topology = true;
        }
        if (materials[usize()]->textures.is_empty())
            materials[usize()]->textures.push(
                String::make(resources->Pages()[usize()]->AtlasUrl()));
        topology = topology || parts.len() != mesh->Submeshes().len();
        if (topology)
            mesh->Submeshes() = rstd::move(parts);
        else
            for (usize i {}; i < parts.len(); ++i) {
                auto& target = mesh->Submeshes()[i];
                auto& vertex = parts[i].vertex_arrays[usize()];
                target.vertex_arrays[usize()].SetVertexs(
                    usize(), slice<float>::from_raw_parts(vertex.Data(), vertex.DataSize()));
                auto& index = parts[i].index_arrays[usize()];
                target.index_arrays[usize()].Assign(
                    usize(),
                    slice<rstd::uint32_t>::from_raw_parts(index.Data(), index.DataCount()));
                target.index_arrays[usize()].SetRenderDataCount(index.RenderDataCount());
            }
        capacities   = rstd::move(next_capacities);
        text         = String::make(next);
        font.size    = size;
        style.halign = String::make(alignment);
        layout       = Some(rstd::move(output));
        metrics      = measured;
        if (topology)
            mesh->SetLayoutDirty();
        else
            mesh->SetDirty();
        return Ok(empty {});
    }
};
TextLayouter::TextLayouter(Arc<TextResources> resources, TextFont font, Arc<SceneMesh> mesh,
                           TextLayoutStyle style, rstd::size_t peak, Scene* scene)
    : m_impl(Box<Impl>::make(rstd::move(resources), rstd::move(font), rstd::move(mesh),
                             rstd::move(style), peak, scene)) {}
TextLayouter::~TextLayouter() = default;
auto TextLayouter::SetText(ref<str> text) -> Result<empty, vectext::TextError> {
    if (m_impl->layout.is_some() && text == m_impl->text.as_str()) return Ok(empty {});
    return m_impl->Update(text, m_impl->font.size, m_impl->style.halign.as_str());
}
auto TextLayouter::SetPixelSize(double size) -> Result<empty, vectext::TextError> {
    if (m_impl->layout.is_some() && size == m_impl->font.size) return Ok(empty {});
    return m_impl->Update(m_impl->text.as_str(), size, m_impl->style.halign.as_str());
}
auto TextLayouter::SetHorizontalAlign(ref<str> alignment) -> Result<empty, vectext::TextError> {
    if (m_impl->layout.is_some() && alignment == m_impl->style.halign.as_str()) return Ok(empty {});
    return m_impl->Update(m_impl->text.as_str(), m_impl->font.size, alignment);
}
auto  TextLayouter::Layout() const -> const Option<vectext::TextLayout>& { return m_impl->layout; }
float TextLayouter::TextWidth() const noexcept { return m_impl->metrics.text_width; }
float TextLayouter::TextHeight() const noexcept { return m_impl->metrics.text_height; }
float TextLayouter::SourceWidth() const noexcept { return m_impl->metrics.source_width; }
float TextLayouter::SourceHeight() const noexcept { return m_impl->metrics.source_height; }
auto  TextLayouter::Metrics() const noexcept -> TextLayoutMetrics { return m_impl->metrics; }
auto  TextLayouter::Mesh() const noexcept -> SceneMesh& { return *m_impl->mesh; }

} // namespace owe::text
