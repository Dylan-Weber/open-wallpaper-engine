module;

export module wescene.text;
import rstd;
import eigen;
export import vectext;
import wescene.types;
import wescene.scene;

using namespace rstd::prelude;
using rstd::sync::Arc;

export namespace owe::text
{

struct AtlasDirtyRect {
    rstd::uint32_t x {}, y {}, w {}, h {};
};
struct AtlasUpdateRect {
    AtlasDirtyRect rect;
    // Owned R8 rows, tightly packed with row pitch rect.w.
    vrento::texture::TextureUploadPayload bytes;
};
struct AtlasUpdateBatch {
    rstd::uint64_t       serial {};
    Vec<AtlasUpdateRect> rects;
};
struct AtlasOptions {
    rstd::uint32_t extent { 2048 }, max_pages { 16 };
};
struct AtlasGlyph {
    rstd::uint32_t page {}, x {}, y {}, width {}, height {};
    vectext::Point origin;
    double         scale { 1 };
    // where the ink's edges are, to a fraction of a pixel (from the edge pixels' coverage), in
    // the bitmap's pixels from `origin`
    double ink_left {}, ink_top {}, ink_right {}, ink_bottom {};
};
class AtlasPage {
    struct Impl;
    Box<Impl> m_impl;
    friend class TextResources;

public:
    AtlasPage(rstd::uint32_t extent, String url, bool white_cell = false);
    ~AtlasPage();
    auto Extent() const -> rstd::uint32_t;
    auto AtlasUrl() const -> ref<str>;
    auto AtlasPixels() const -> slice<rstd::uint8_t>;
    auto RetainAtlasPixels() const -> owe::ImageDataPtr;
    auto SnapshotDirtyUpdates() const -> AtlasUpdateBatch;
    // Confirm this page's batch only on submission success, never on NotResident or failure.
    void AcknowledgeUpdates(rstd::uint64_t serial);
    auto DirtyRects() const -> slice<AtlasDirtyRect>;
    // Only for synchronous callers without an outstanding snapshot.
    void ClearDirtyRects();
};
// Letter-pair kerning read from a font file: the pair adjustments of its GPOS 'kern' feature, or
// its legacy 'kern' table when it has no such feature, in font units.
class FontKerning {
    Vec<unsigned char>  m_bytes;
    Vec<rstd::uint32_t> m_subtables;   // GPOS pair adjustment subtables, from the file's start
    Vec<rstd::uint32_t> m_lookup_ends; // where each kern lookup's subtables end in m_subtables
    Vec<rstd::uint32_t> m_kern_tables; // legacy format 0 subtables, from the file's start
    rstd::uint32_t      m_units_per_em { 1000 };
    // hhea: ascender, descender (negative) and line gap, in font units; 0 0 0 without the table
    rstd::int32_t m_ascender {}, m_descender {}, m_line_gap {};

public:
    static auto Read(slice<u8> font) -> FontKerning;
    auto        Empty() const -> bool;
    auto        UnitsPerEm() const -> rstd::uint32_t { return m_units_per_em; }
    // How far apart Wallpaper Engine sets this font's lines at `size` pixels: the hhea line height
    // rounded to whole pixels (as FreeType's size metrics have it); 0 without hhea.
    auto LineHeight(double size) const -> double;
    auto        Pair(rstd::uint32_t left, rstd::uint32_t right) const -> rstd::int32_t;
};
// the cell Wallpaper Engine's distance atlas keeps for an outlined glyph (see OutlinedGlyphCell):
// its size in atlas pixels, the scale from the glyph's pixels, and the pixel box and size it was
// made from
// (`hint_size`: the size in pixels an em its outline was hinted at, which the glyph's later sizes are
// drawn from)
struct OutlinedCell {
    double atlas_w {}, atlas_h {}, scale { 1 }, left {}, bottom {}, ppem {}, hint_size {};
};
class TextResources {
    struct Impl;
    Box<Impl> m_impl;
    auto Store(vectext::GlyphBitmap bitmap, double scale, String key)
        -> Result<AtlasGlyph, vectext::TextError>;

public:
    explicit TextResources(AtlasOptions options = {});
    TextResources(vectext::FontCollection collection, AtlasOptions options = {});
    ~TextResources();
    auto RegisterFont(slice<u8> bytes) -> Result<vectext::FontSource, vectext::TextError>;
    // The kerning (and line metrics) of a font RegisterFont took.
    auto Kerning(const vectext::FontSource& source) const -> const FontKerning*;
    // A glyph's box in whole pixels as Wallpaper Engine's distance atlas has it: its hinted
    // outline's control box at `size` pixels an em, grid-fitted (left, top, right, bottom; y down
    // from the baseline). None for a font RegisterFont wasn't given.
    auto HintedGlyphBox(const vectext::FontSource& font, vectext::Index glyph, double size)
        -> Option<array<rstd::int32_t, 4>>;
    // The cell of an outlined glyph of a font RegisterFont was given: the first one stored for it
    // (at whatever size), else `fresh`, which is stored. Wallpaper Engine makes a glyph's cell
    // once, at the first size it draws it, and draws every later size from it.
    auto SharedOutlinedCell(const vectext::FontSource& font, vectext::Index glyph,
                            const OutlinedCell& fresh) -> OutlinedCell;
    auto Layout(vectext::TextRequest request) -> Result<vectext::TextLayout, vectext::TextError>;
    // `outline` > 0: the glyph's outline stroked that many pixels to either side with mitred
    // corners, filled, for a text outline drawn behind it
    auto Rasterize(const vectext::FontInstance& font, vectext::Index glyph, double scale = 1,
                   double outline = 0) -> Result<AtlasGlyph, vectext::TextError>;
    // An outlined glyph as Wallpaper Engine's distance atlas has it: the glyph's outline hinted at
    // `hint_size` pixels an em (the size its cell was made at), scaled to `size` pixels an em, then
    // `scale` pixels to a pixel (as Rasterize's), with `outline` as Rasterize's. For a font
    // RegisterFont was given.
    auto RasterizeHinted(const vectext::FontSource& font, vectext::Index glyph, double hint_size,
                         double size, double scale = 1, double outline = 0)
        -> Result<AtlasGlyph, vectext::TextError>;
    auto Pages() const -> slice<Arc<AtlasPage>>;
    auto RasterCount() const -> rstd::uint64_t;
    auto LayoutCount() const -> rstd::uint64_t;
    auto RegisterPages(Scene& scene) -> bool;
};
struct TextFont {
    Option<vectext::FontSource> source;
    String                      family;
    double                      size { 16 };
};
auto EnsureSceneTextResources(Scene& scene) -> Arc<TextResources>;
auto SceneTextResources(Scene& scene) -> TextResources*;
auto BuildAtlasImage(const AtlasPage& page, ref<str> key) -> Option<Arc<owe::Image>>;

// Lazily compiles the embedded text HLSL shader (one-time, process-wide
// cached) and returns a ready-to-bind SceneShader. The shader expects:
//   - vertex inputs: a_Position (float3), a_TexCoord (float2),
//                    a_Color (float4)
//   - uniform block ww_Uniforms with member g_ModelViewProjectionMatrix
//   - combined image sampler g_Texture0 (R8 atlas; .r = coverage)
// Returns nullptr if the SPIR-V compile fails.
Option<Arc<owe::SceneShader>> GetTextSceneShader();

// Mirrors WE's text-effect background seed draw: sample the current scene into
// the text RT and keep alpha at zero.
Option<Arc<owe::SceneShader>> GetTextCopyBackgroundSceneShader();

// From clip space to the scene texture's coordinates (before the divide by w): the top of the
// screen (NDC y = 1) is the texture's top row (v = 0). The background seed samples the scene
// through it.
auto NdcToTexture() -> Eigen::Matrix4d;

enum class TextUniformOutput : rstd::uint32_t
{
    ModelViewProjection,
    EffectModelViewProjection,
};

struct TextEffectProjectionState {
    Arc<SceneNode>  node;
    array<float, 2> size { 0.0f, 0.0f };
};

struct TextUniformState {
    Arc<SceneNode>                         node;
    Option<Arc<SceneCamera>>               camera;
    Option<Arc<SceneCamera>>               active_camera;
    Option<Arc<TextEffectProjectionState>> effect_projection;

    explicit TextUniformState(Arc<SceneNode> value): node(rstd::move(value)) {}
};

class TextUniformSource {
public:
    explicit TextUniformSource(Arc<TextUniformState> state): m_state(rstd::move(state)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Arc<TextUniformState> m_state;
};

enum class TextOpacityOutput : rstd::uint32_t
{
    Opacity,
};

class TextOpacityUniformSource {
public:
    explicit TextOpacityUniformSource(Option<Arc<SceneNode>> node): m_node(rstd::move(node)) {}

    auto Describe(mut_ref<dyn<UniformBindingSink>>) const -> Result<empty, UniformError>;
    auto Version(ref<dyn<UniformUpdateContext>>) const -> u64;
    auto Evaluate(ref<dyn<UniformUpdateContext>>, mut_ref<dyn<UniformValueSink>>) const
        -> Result<empty, UniformError>;
    auto AcquireBindingLease() const -> Option<Box<dyn<UniformBindingLease>>> { return None(); }

private:
    Option<Arc<SceneNode>> m_node;
};

enum class TextMeshOrigin
{
    Layout,
    InkBounds,
};

// Text along a path (modes 3 and 4 of a layer's path deformation, PATHS_2_9.md 5.3): its characters or words are each
// moved to a place of their own.
enum class TextPathUnit
{
    None,
    Characters,
    Words,
};

// One unit of the text, as the placer is asked for it: where it lies along the text's advance axis (from the text's
// left edge: the first and last pen of its letters) and how far its line's baseline is from the first line's (up is
// positive, so lines below the first are negative).
struct TextPathRecord {
    float start {};
    float end {};
    float offset {};
};

// Where a unit goes: its origin, which its centre on the advance axis and its first line's baseline are put on
// (`offset` below is taken off its height again), and the axes its advance and its up are turned to. A hidden unit
// is left out of the mesh.
struct TextPathPlacement {
    bool            visible { true };
    array<float, 2> origin { 0.0f, 0.0f };
    array<float, 2> x_axis { 1.0f, 0.0f };
    array<float, 2> y_axis { 0.0f, 1.0f };
};

// Places the units (in order) of a text that goes from `start` to `end` on its advance axis.
using TextPathPlacer =
    dyn<Fn<Vec<TextPathPlacement>(slice<TextPathRecord>, float start, float end)>>;

struct TextLayoutStyle {
    TextMeshOrigin  mesh_origin { TextMeshOrigin::InkBounds };
    array<float, 3> color { 1.0f, 1.0f, 1.0f };
    float           alpha { 1.0f };
    // how much finer than its layer's units outlined text is rasterised (its layer's scale on
    // screen), so it stays sharp as Wallpaper Engine's distance-field outlines do
    float           raster_scale { 1.0f };
    float           brightness { 1.0f };

    bool            opaquebackground { false };
    array<float, 3> background_color { 0.0f, 0.0f, 0.0f };
    float           background_brightness { 1.0f };

    // `outline`: the letters grown by `outline_thickness` (layer units), drawn behind them in
    // `outline_color`
    bool            outline { false };
    array<float, 3> outline_color { 0.0f, 0.0f, 0.0f };
    float           outline_thickness { 0.0f };

    String halign; // "left" / "right" / contains-substring; default = center
    float  padding { 0.0f };
    float  padding_y { -1.0f }; // above and below; below 0: as padding

    // Text-flow limits from the layer (`maxwidth` / `maxrows`, gated by
    // `limitwidth` / `limitrows`). `wrap_width` is in the same pixel space
    // as the glyph advances; 0 means no wrapping, 0 rows means no limit.
    float          wrap_width { 0.0f };
    rstd::uint32_t max_rows { 0 };
    bool           row_limit_ellipsis { false };

    // Characters or words each put where `path_placer` says, in the layer's own space (no background box)
    // rather than laid out in a line. The text's vertical alignment ("top", "bottom", else centre) decides which
    // part of the text sits on the path: its top, its first baseline, or its middle.
    TextPathUnit            path_unit { TextPathUnit::None };
    Option<Arc<TextPathPlacer>> path_placer;
    String                  path_valign;
};

struct TextLayoutMetrics {
    float text_width { 0.0f };
    float text_height { 0.0f };
    float source_width { 0.0f };
    float source_height { 0.0f };
    float source_center_x { 0.0f };
    float source_center_y { 0.0f };
    float padding { 0.0f };
    float padding_y { -1.0f }; // above and below; below 0: as padding
    // How much further below the text than above it a background box reaches: the last line's
    // line gap (0 without a background).
    float background_gap { 0.0f };
    // How far a background box reaches above the line to take in the ink that rises past it (0
    // without a background).
    float background_overflow { 0.0f };
    // the last line's descent below its baseline
    float descent { 0.0f };
};

// How far text's box moves from the layer's origin for its alignment: left, right, top and bottom
// put that edge of the box on the origin; centred text sits with its baseline half the font's
// ascent below the origin, its box half the descent below it.
auto TextAnchorOffset(ref<str> horizontal, ref<str> vertical, float width, float height,
                      float descent) -> array<float, 2>;
// The pixel size text is laid out at: Wallpaper Engine's em is 4 scene units a point and its
// letters are drawn 25/24 of that (measured: an H of 20 to 200 points is 4.2% taller than at 4
// units a point), not rounded to a whole pixel; 1 to 1024.
auto PointsToPixels(double points) -> double;

struct TextGeometryPolicy {
    float frame_width { 1.0f };
    float frame_height { 1.0f };
    bool  dynamic { false };
    bool  has_effect { false };
    bool  frame_bound { false };
    bool  preserve_text_bbox { false };
};

struct TextGeometry {
    float rt_width { 1.0f };
    float rt_height { 1.0f };
    float draw_width { 1.0f };
    float draw_height { 1.0f };
    float draw_offset_x { 0.0f };
    float draw_offset_y { 0.0f };
    float uv_source_width { 1.0f };
    float uv_source_height { 1.0f };
    float effect_frame_width { 1.0f };
    float effect_frame_height { 1.0f };
};

// Where Wallpaper Engine draws an outlined glyph (text-outline-offset): outlined text comes from a
// signed distance atlas whose glyphs are stored at 32 pixels an em. The glyph's whole-pixel box
// (left..right, top..bottom, y down, at `ppem` pixels an em) has its atlas sizes truncated and is
// scaled by the larger, with 12 atlas pixels round it, then drawn on the box grown by 12 / 32 em:
// a point x of the glyph is drawn at scale_x * x + offset_x (and the same for y).
struct GlyphPlace {
    double scale_x { 1 }, offset_x {}, scale_y { 1 }, offset_y {};
};
// the cell for a glyph whose whole-pixel box (y down, from the pen's baseline) is left..right by
// top..bottom, at `ppem` pixels an em
auto OutlinedGlyphCell(double left, double right, double top, double bottom, double ppem)
    -> OutlinedCell;
// where the glyph, at `ppem` with that box, is drawn from `cell` (its own, unless an earlier size
// made one)
auto OutlinedGlyphPlace(double left, double right, double top, double bottom, double ppem,
                        const OutlinedCell& cell) -> GlyphPlace;
auto OutlinedGlyphPlace(double left, double right, double top, double bottom, double ppem)
    -> GlyphPlace;

TextGeometry ResolveTextGeometry(const TextGeometryPolicy& policy,
                                 const TextLayoutMetrics&  metrics);

class TextLayouter {
public:
    TextLayouter(Arc<TextResources> resources, TextFont font, Arc<SceneMesh> mesh,
                 TextLayoutStyle style, rstd::size_t peak_quads, Scene* scene = nullptr);
    ~TextLayouter();
    TextLayouter(const TextLayouter&)            = delete;
    TextLayouter& operator=(const TextLayouter&) = delete;

    auto SetText(ref<str> utf8) -> Result<empty, vectext::TextError>;
    auto SetPixelSize(double size) -> Result<empty, vectext::TextError>;
    auto SetHorizontalAlign(ref<str> align) -> Result<empty, vectext::TextError>;
    auto Layout() const -> const Option<vectext::TextLayout>&;

    // For ParseTextObj's initial-bbox log; reflects the most recent layout.
    float             TextWidth() const noexcept;
    float             TextHeight() const noexcept;
    float             SourceWidth() const noexcept;
    float             SourceHeight() const noexcept;
    owe::SceneMesh&   Mesh() const noexcept;
    TextLayoutMetrics Metrics() const noexcept;

private:
    struct Impl;
    Box<Impl> m_impl;
};

} // namespace owe::text
