module;

#include <algorithm>
#include <cmath>

module wescene.path;
import eigen;
import rstd;

using namespace owe;
using namespace owe::path;
using namespace rstd::prelude;

// Wallpaper Engine's FUN_1401c1040 (the glyphs' place on the path) with FUN_140297f90 (the window the text
// slides in): a unit's centre is `(start + end) / 2 + (S - text_start)` along the path, S being the window's
// start for a window the length of the text.
auto owe::path::PlacePathText(const PathCurve& curve, const PathDeformSettings& settings,
                              float text_start, float text_end, slice<PathTextUnit> units,
                              bool turn_units) -> Vec<PathTextPlacement> {
    Vec<PathTextPlacement> placed;
    placed.resize(units.len(), PathTextPlacement {});
    const float total = curve.Length();
    const float size  = text_end - text_start;
    if (! curve.Valid() || ! (total > 0.0f) || ! std::isfinite(size)) return placed;

    float p = std::isfinite(settings.progress) ? std::min(std::max(settings.progress, 0.0f), 1.0f)
                                               : 0.0f;
    const bool closed = curve.Closed();
    float      start {}, end {};
    if (closed) {
        end   = p != 1.0f ? p * total : 0.0f;
        start = end - size;
    } else {
        const float s0 = settings.align_start ? 0.0f : -size;
        const float e0 = settings.align_start ? size : 0.0f;
        const float s1 = settings.align_end ? total - size : total;
        const float e1 = settings.align_end ? total : total + size;
        start          = (1.0f - p) * s0 + p * s1;
        end            = (1.0f - p) * e0 + p * e1;
    }
    // the text is off the path altogether
    if (! closed && ((! settings.align_start && p <= 0.0f) || (! settings.align_end && p >= 1.0f)))
        return placed;
    (void)end;

    const float shift = start - text_start;
    for (usize index {}; index < units.len(); ++index) {
        const auto& unit = units[index];
        if (! (unit.start <= unit.end)) continue;
        // an open path shows what lies within its length
        if (! closed && (unit.start + shift < 0.0f || unit.end + shift > total)) continue;
        const float centre = (unit.start + unit.end) * 0.5f + shift;
        auto        at     = curve.Evaluate(centre / total, true);
        if (at.is_none()) continue;
        const auto& evaluation = *at;
        auto&       place      = placed[index];
        place.visible          = true;
        // the normal is the tangent turned a quarter; the unit's line offset moves it along that
        place.position = Eigen::Vector2f(
            evaluation.position.x() - evaluation.tangent.y() * unit.offset,
            evaluation.position.y() + evaluation.tangent.x() * unit.offset);
        place.tangent = turn_units ? Eigen::Vector2f(evaluation.tangent.x(), evaluation.tangent.y())
                                   : Eigen::Vector2f(1.0f, 0.0f);
    }
    return placed;
}
