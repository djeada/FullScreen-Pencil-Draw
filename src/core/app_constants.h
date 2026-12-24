// app_constants.h
#ifndef APP_CONSTANTS_H
#define APP_CONSTANTS_H

#include <QString>

namespace AppConstants {
inline const QString OrganizationName = "FullScreenPencilDraw";
inline const QString ApplicationName = "FullScreenPencilDraw";
/// QGraphicsItem::data() key marking a highlighter stroke, whose width and
/// translucency follow different rules from a pen stroke.
inline constexpr int HighlighterDataKey = 0x484c49; // "HLI"

/// Set on curved arrows and Bezier paths: lines that can be dashed, unlike
/// freehand strokes, which are paths as well.
inline constexpr int CurveDataKey = 0x435256; // "CRV"

/** @brief Set on text written as the label of a line or arrow. */
inline constexpr int LineLabelDataKey = 0x4c4c42; // "LLB"

/** @brief A picture's own opacity (0-1), on top of its layer's. */
inline constexpr int ItemOpacityDataKey = 0x4f5041; // "OPA"

/** @brief What the strokes of a shape drawn by hand follow from; see
 *  sketch_look.h, which also gives the item the effect that paints it. */
inline constexpr int SketchDataKey = 0x534b54; // "SKT"
} // namespace AppConstants

#endif // APP_CONSTANTS_H
