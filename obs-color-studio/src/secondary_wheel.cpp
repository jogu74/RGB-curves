#include "secondary_wheel.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace color_studio {
SecondaryWheel::SecondaryWheel(QWidget *parent) : QWidget(parent)
{
  setMinimumSize(76, 92);
  setMaximumHeight(112);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  setFocusPolicy(Qt::StrongFocus);
  setCursor(Qt::CrossCursor);
  setToolTip("Drag toward a color to tint this tonal range. Click the center or press Home to reset.");
}

void SecondaryWheel::set_chroma(double x, double y)
{
  chroma_ = {x, y};
  update();
}

QRectF SecondaryWheel::disk() const
{
  const double diameter = std::min(width(), height()) - 14.0;
  return {(width() - diameter) / 2, (height() - diameter) / 2, diameter, diameter};
}

void SecondaryWheel::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setOpacity(isEnabled() ? 1.0 : 0.35);
  const auto area = disk();

  QConicalGradient spectrum(area.center(), 0);
  for (int i = 0; i <= 6; ++i) spectrum.setColorAt(i / 6.0, QColor::fromHsv(i * 60 % 360, 205, 232));
  painter.setPen(QPen(hasFocus() ? QColor("#90d7ef") : QColor("#586a82"), 1));
  painter.setBrush(spectrum);
  painter.drawEllipse(area);

  QRadialGradient neutral(area.center(), area.width() / 2.0);
  neutral.setColorAt(0.0, QColor("#687582"));
  neutral.setColorAt(0.55, QColor(104, 117, 130, 153));
  neutral.setColorAt(1.0, QColor(104, 117, 130, 0));
  painter.setPen(Qt::NoPen);
  painter.setBrush(neutral);
  painter.drawEllipse(area);

  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(QColor(255, 255, 255, 150), 1));
  painter.drawEllipse(area.center(), 2, 2);
  const auto marker = area.center() + QPointF(chroma_.x(), -chroma_.y()) * (area.width() * 0.5);
  painter.setPen(QPen(QColor("#172130"), 4));
  painter.drawEllipse(marker, 4, 4);
  painter.setPen(QPen(QColor("#f3f8ff"), 2));
  painter.drawEllipse(marker, 4, 4);
}

void SecondaryWheel::mousePressEvent(QMouseEvent *event)
{
  if (event->button() != Qt::LeftButton) return;
  setFocus(Qt::MouseFocusReason);
  dragging_ = true;
  emit edit_started();
  move_to(event->position());
}

void SecondaryWheel::mouseMoveEvent(QMouseEvent *event)
{
  if (dragging_ && event->buttons().testFlag(Qt::LeftButton)) move_to(event->position());
}

void SecondaryWheel::mouseReleaseEvent(QMouseEvent *event)
{
  if (!dragging_ || event->button() != Qt::LeftButton) return;
  move_to(event->position());
  dragging_ = false;
  emit edit_finished();
}

void SecondaryWheel::keyPressEvent(QKeyEvent *event)
{
  auto point = chroma_;
  constexpr double step = 0.05;
  switch (event->key()) {
  case Qt::Key_Left: point.rx() -= step; break;
  case Qt::Key_Right: point.rx() += step; break;
  case Qt::Key_Up: point.ry() += step; break;
  case Qt::Key_Down: point.ry() -= step; break;
  case Qt::Key_Home: point = {}; break;
  default: QWidget::keyPressEvent(event); return;
  }
  change_chroma(point);
  event->accept();
}

void SecondaryWheel::move_to(QPointF position)
{
  const auto area = disk();
  const auto delta = position - area.center();
  const double radius = area.width() * 0.5;
  change_chroma(std::hypot(delta.x(), delta.y()) <= 3 ? QPointF{} : QPointF(delta.x(), -delta.y()) / radius);
}

void SecondaryWheel::change_chroma(QPointF chroma)
{
  const double magnitude = std::hypot(chroma.x(), chroma.y());
  if (magnitude > 1.0) chroma /= magnitude;
  if (chroma == chroma_) return;
  set_chroma(chroma.x(), chroma.y());
  emit chroma_changed(chroma.x(), chroma.y());
}
} // namespace color_studio
