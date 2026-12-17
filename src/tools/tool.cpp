/**
 * @file tool.cpp
 * @brief Abstract base class for all drawing tools implementation.
 */
#include "tool.h"
#include "../core/scene_renderer.h"

Tool::Tool(SceneRenderer *renderer) : renderer_(renderer) {}

Tool::~Tool() = default;

void Tool::activate() {}

void Tool::deactivate() {}

void Tool::applyStrokeStyle(QPen &pen, Qt::PenStyle style) {
  // Qt's built-in patterns nearly close up under round caps (which add one
  // pen width to every dash), so use wider ones, as the canvas does.
  if (style == Qt::DashLine)
    pen.setDashPattern({3.0, 3.0});
  else if (style == Qt::DotLine)
    pen.setDashPattern({0.1, 2.5});
  else
    pen.setStyle(Qt::SolidLine);
}

QPen Tool::shapePen() const {
  QPen pen = renderer_->currentPen();
  applyStrokeStyle(pen,
                   static_cast<Qt::PenStyle>(
                       renderer_->scene()->property("strokeStyle").toInt()));
  return pen;
}

int Tool::textPointSize() const {
  const int chosen = renderer_->scene()->property("textPointSize").toInt();
  return chosen > 0 ? chosen : qMax(12, renderer_->currentPen().width() * 3);
}
