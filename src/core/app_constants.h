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
} // namespace AppConstants

#endif // APP_CONSTANTS_H
