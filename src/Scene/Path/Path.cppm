module;

export module wescene.path;
import eigen;
import rstd;
import wescene.json;

using namespace rstd::prelude;

export namespace owe::path
{

// Wallpaper Engine 2.9's path objects (a scene object with a "path" key): a Bezier curve of
// points, each with an incoming and an outgoing handle (offsets from the point). The curve is
// flattened into a polyline whose cumulative length makes a progress of 0..1 a fraction of the
// distance (PATHS_2_9.md section 1). Layers following or deforming along a path and the particle
// elements (layerpath, movementpath, forcepath) all evaluate it through PathCurve.

// A point's handles, in the order the editor lists them.
enum class HandleMode : rstd::uint8_t
{
    Auto        = 0, // computed from the neighbours
    Mirror      = 1, // incoming is minus outgoing
    Independent = 2, // both as authored
    Corner      = 3, // none
};

struct PathPoint {
    Eigen::Vector3f position { Eigen::Vector3f::Zero() };
    // offsets from `position`
    Eigen::Vector3f incoming { Eigen::Vector3f::Zero() };
    Eigen::Vector3f outgoing { Eigen::Vector3f::Zero() };
    HandleMode      mode { HandleMode::Auto };
};

struct PathDefinition {
    bool           closed { false };
    // the flattening tolerance: 0 coarse, 1 (the default), 2 fine
    int            quality { 1 };
    Vec<PathPoint> points;

    // A scene object's "path" (an object, or a string holding one) and "pathquality". Without
    // points the path has two: the origin and 200 along x.
    static auto FromJson(const owe::Json& object) -> PathDefinition;
};

// A point of the flattened curve: where, which way it runs (unit), and how far along.
struct PathSample {
    Eigen::Vector3f position { Eigen::Vector3f::Zero() };
    Eigen::Vector3f tangent { Eigen::Vector3f::UnitX() };
    float           distance {};
};

struct PathEvaluation {
    Eigen::Vector3f position { Eigen::Vector3f::Zero() };
    Eigen::Vector3f tangent { Eigen::Vector3f::UnitX() };
};

// The nearest point of the path to a point, in the space the path was moved to.
struct PathNearest {
    float           progress {};
    Eigen::Vector3f position { Eigen::Vector3f::Zero() };
    Eigen::Vector3f tangent { Eigen::Vector3f::UnitX() };
    float           distance_squared {};
};

// `position` moved by `matrix`, `tangent` turned by it and normalised; None when the tangent
// does not survive (not finite, or squared length at most 1e-12).
auto TransformEvaluation(const Eigen::Matrix4f& matrix, const PathEvaluation& evaluation)
    -> Option<PathEvaluation>;

class PathCurve {
public:
    // Resolves the handles (Auto, Mirror, Corner) and flattens the curve.
    static auto Build(const PathDefinition&) -> PathCurve;

    // The curve is shared by what follows it (the layers, the particle emitter and operators of one path object),
    // and a path whose points are animated changes its shape while they hold it: Rebuild flattens the
    // definition again into this very curve and counts a new Revision(). Consumers read the curve afresh each
    // frame and rebuild what they derived from it (a deformed layer's strip) when the revision moved. Not
    // thread safe: the scene's frame updates it before it draws.
    void Rebuild(const PathDefinition&) const;
    auto Revision() const noexcept -> rstd::uint64_t { return m_revision; }

    auto Closed() const noexcept -> bool { return m_closed; }
    // The curve's length in its own units; a progress is a fraction of it.
    auto Length() const noexcept -> float { return m_length; }
    // Whether the path is long enough (over 1e-6) to be followed.
    auto Valid() const noexcept -> bool { return m_length > 1e-6f; }
    // The points with their handles resolved.
    auto Points() const noexcept -> slice<PathPoint> { return m_points.as_slice(); }
    auto Samples() const noexcept -> slice<PathSample> { return m_samples.as_slice(); }

    // The place and direction at `progress` (0..1, a fraction of the length). A closed path
    // wraps when `wrap` is set; otherwise (and for an open path) the progress is held to 0..1.
    // None for a path without samples.
    auto Evaluate(float progress, bool wrap) const -> Option<PathEvaluation>;

    // The nearest point to `point` among the segments within `low`..`high` of the progress (in
    // either order), measured with the path moved by `to_space`. The progress is still along the
    // path's own length.
    auto Nearest(const Eigen::Matrix4f& to_space, const Eigen::Vector3f& point, float low,
                 float high) const -> Option<PathNearest>;

private:
    // mutable: Rebuild changes a curve that is shared as a constant
    mutable bool             m_closed { false };
    mutable float            m_length {};
    mutable Vec<PathPoint>   m_points;
    mutable Vec<PathSample>  m_samples;
    mutable rstd::uint64_t   m_revision {};
};

// ---------------------------------------------------------------------------------------------------------------
// Layers deformed along a path (PATHS_2_9.md section 5.2): an image layer's quad becomes a ribbon of quads along
// the curve, which genericimage4's PATHDEFORMATION combo draws.
// ---------------------------------------------------------------------------------------------------------------

enum class PathDeformMode : rstd::uint8_t
{
    FixedLength = 0, // a strip of the layer's length sliding along the path with the progress
    Stretch     = 1, // from the start to the progress
    Reveal      = 2, // the whole path, uncovered by the progress in the shader
    Characters  = 3, // text only: each character on the path
    Words       = 4, // text only: each word on the path
};

enum class PathDeformOrientation : rstd::uint8_t
{
    PathPlane    = 0, // the ribbon lies in the path's plane
    CameraFacing = 1, // the ribbon turns to the camera
};

// A layer's "pathdeform*" keys.
struct PathDeformSettings {
    bool                  enabled { false };
    int                   source { 0 }; // the path object's id
    PathDeformMode        mode { PathDeformMode::FixedLength };
    PathDeformOrientation orientation { PathDeformOrientation::PathPlane };
    float                 progress { 1.0f };
    bool                  align_start { true }; // "Start fully in view"
    bool                  align_end { true };   // "Finish fully in view"
    float                 width { 0.0f };       // <= 0: the layer's height
    float                 length { 0.0f };      // <= 0: the layer's width
    float                 feather { 0.0f };     // the reveal's soft edge

    static auto FromJson(const owe::Json& object) -> PathDeformSettings;

    // the ribbon's width and strip's length, each at most 1e8
    auto ResolvedWidth(float layer_height) const -> float;
    auto ResolvedLength(float layer_width) const -> float;
};

// One vertex of the ribbon, in WE's layout (0x38 bytes): a_Position, a_Normal, a_Tangent4, a_TexCoord (u along
// the strip, v across: 0 on the +side, 1 on the -side) and a_TexCoordC1 (x: the path distance, negative before
// the path's start, which the shader cuts).
struct PathDeformVertex {
    Eigen::Vector3f position { Eigen::Vector3f::Zero() };
    Eigen::Vector3f normal { Eigen::Vector3f::UnitZ() };
    Eigen::Vector4f tangent { 1.0f, 0.0f, 0.0f, 1.0f };
    Eigen::Vector2f uv { Eigen::Vector2f::Zero() };
    Eigen::Vector2f distance { Eigen::Vector2f::Zero() };
};

// Two vertices (+side first) for each point along the strip, in the path's own space.
struct PathDeformStrip {
    Vec<PathDeformVertex>     vertices;
    Vec<rstd::uint32_t>       indices;
    // the strip's length along the path (U covers it)
    float                     length {};
};

// The ribbon of `settings.mode`'s interval (None when it is empty, or the path or sizes are not usable). The
// camera-facing orientation is not built (it needs the camera): it is drawn in the path's plane.
auto BuildPathDeformStrip(const PathCurve&, const PathDeformSettings&, float width, float length)
    -> Option<PathDeformStrip>;

// g_PathDeformationReveal: (the distance up to which the strip shows, the feather width), (-1, 0) when the
// reveal is off; `strip_length` is the strip's length.
struct PathDeformReveal {
    float x { -1.0f };
    float y { 0.0f };
};
auto PathDeformRevealFor(const PathDeformSettings&, float strip_length) -> PathDeformReveal;

// ---------------------------------------------------------------------------------------------------------------
// Layers whose origin follows a path (PATHS_2_9.md section 5.1): "pathfollow" with a "pathsource" object and a
// "pathprogress" along it, and "pathalign" to turn with it.
// ---------------------------------------------------------------------------------------------------------------

struct PathFollowSettings {
    bool  enabled { false };
    int   source { 0 }; // the path object's id
    float progress { 0.0f };
    bool  align { false };

    static auto FromJson(const owe::Json& object) -> PathFollowSettings;
};

// Where a follower is, in the space the path object sits in: its place, and (when aligned) the turn about z
// that points it along the path.
struct PathFollowPose {
    Eigen::Vector3f position { Eigen::Vector3f::Zero() };
    float           angle {};
};

// The pose at the settings' progress of `curve` moved by `placement` (the path object's transform); a closed
// path wraps, an open one holds its ends. None for a path without length.
auto EvaluatePathFollow(const PathCurve&, const Eigen::Matrix4f& placement, const PathFollowSettings&)
    -> Option<PathFollowPose>;

} // namespace owe::path
