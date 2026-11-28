#include "secondary_band.hpp"

#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace color_studio {
namespace {
double wrap(double value) { return value - std::floor(value); }
double screen_edge(double value) { return value >= 0.0 && value <= 1.0 ? value : wrap(value); }
}

SecondaryBand::SecondaryBand(int channel, QWidget *parent) : QWidget(parent), channel_(channel)
{
  setMinimumSize(140, 39);
  setMaximumHeight(43);
  setFocusPolicy(Qt::StrongFocus);
  setCursor(Qt::SizeHorCursor);
  setToolTip("Drag the handles to resize the selection, or drag the band to move it.");
}

void SecondaryBand::set_range(double center, double width, double feather, double hue)
{
  feather_ = feather;
  hue_ = hue;
  if (width >= 1.0) {
    low_ = 0.0;
    high_ = 1.0;
  } else {
    low_ = center - width * 0.5;
    high_ = center + width * 0.5;
    if (channel_ != 0) {
      low_ = std::clamp(low_, 0.0, 1.0);
      high_ = std::clamp(high_, 0.0, 1.0);
    }
  }
  update();
}

QRectF SecondaryBand::track() const
{
  return QRectF(9, 17, width() - 18, 13);
}

double SecondaryBand::coordinate(double value) const
{
  return track().left() + value * track().width();
}

void SecondaryBand::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setOpacity(isEnabled() ? 1.0 : 0.35);
  const auto bar = track();
  QLinearGradient spectrum(bar.topLeft(), bar.topRight());
  if (channel_ == 0) {
    for (int i = 0; i <= 6; ++i) spectrum.setColorAt(double(i) / 6, QColor::fromHsv((i * 60) % 360, 235, 235));
  } else {
    for (int i = 0; i <= 4; ++i) {
      const double amount = double(i) / 4;
      spectrum.setColorAt(amount, QColor::fromHslF(wrap(hue_), channel_ == 1 ? amount : 0.75,
                                                  channel_ == 1 ? 0.52 : amount));
    }
  }

  painter.setPen(Qt::NoPen);
  painter.setBrush(spectrum);
  painter.drawRoundedRect(bar, 5, 5);
  painter.save();
  painter.setClipRect(bar);
  painter.fillRect(bar, QColor(9, 14, 24, 155));
  const bool full = high_ - low_ >= 1.0;
  const auto segment = [&](double from, double to, const QBrush &brush) {
    if (to > from) painter.fillRect(QRectF(coordinate(from), bar.top(), (to - from) * bar.width(), bar.height()), brush);
  };
  for (int offset = channel_ == 0 && !full ? -1 : 0; offset <= (channel_ == 0 && !full ? 1 : 0); ++offset) {
    const double start = low_ + offset;
    const double end = high_ + offset;
    if (feather_ > 0 && !full) {
      QLinearGradient fade_in(coordinate(start - feather_), 0, coordinate(start), 0);
      fade_in.setColorAt(0, QColor(175, 218, 255, 0));
      fade_in.setColorAt(1, QColor(175, 218, 255, 135));
      QLinearGradient fade_out(coordinate(end), 0, coordinate(end + feather_), 0);
      fade_out.setColorAt(0, QColor(175, 218, 255, 135));
      fade_out.setColorAt(1, QColor(175, 218, 255, 0));
      segment(start - feather_, start, fade_in);
      segment(end, end + feather_, fade_out);
    }
    segment(start, end, spectrum);
    segment(start, end, QColor(215, 237, 255, 72));
  }
  painter.restore();
  painter.setPen(QPen(hasFocus() ? QColor("#90d7ef") : QColor("#586a82"), 1));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(bar, 5, 5);
  const double start = channel_ == 0 && !full ? screen_edge(low_) : low_;
  const double end = channel_ == 0 && !full ? screen_edge(high_) : high_;
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor("#ddecff"));
  for (double value : {start, end}) {
    painter.drawRoundedRect(QRectF(coordinate(value) - 3, 11, 6, 24), 3, 3);
  }
}

void SecondaryBand::mousePressEvent(QMouseEvent *event)
{
  if (event->button() != Qt::LeftButton) return;
  const auto bar = track();
  const double position = std::clamp((event->position().x() - bar.left()) / bar.width(), 0.0, 1.0);
  const bool wrapped = channel_ == 0 && high_ - low_ < 1.0;
  const double start = wrapped ? screen_edge(low_) : low_;
  const double end = wrapped ? screen_edge(high_) : high_;
  const double left_distance = std::abs(event->position().x() - coordinate(start));
  const double right_distance = std::abs(event->position().x() - coordinate(end));
  initial_low_ = low_;
  initial_high_ = high_;
  origin_ = position;
  if (std::min(left_distance, right_distance) <= 10) {
    handle_ = left_distance <= right_distance ? Handle::Start : Handle::End;
  } else {
    handle_ = Handle::Body;
    const double unwrapped = wrapped && position < low_ ? position + 1.0 :
                             wrapped && position > high_ ? position - 1.0 : position;
    if (unwrapped < low_ || unwrapped > high_) {
      origin_ = wrapped ? wrap((low_ + high_) * 0.5) : (low_ + high_) * 0.5;
    }
  }
  setFocus(Qt::MouseFocusReason);
  emit edit_started();
  update_drag(position);
  event->accept();
}

void SecondaryBand::mouseMoveEvent(QMouseEvent *event)
{
  if (handle_ == Handle::None || !event->buttons().testFlag(Qt::LeftButton)) return;
  update_drag((event->position().x() - track().left()) / track().width());
}

void SecondaryBand::mouseReleaseEvent(QMouseEvent *event)
{
  if (handle_ == Handle::None || event->button() != Qt::LeftButton) return;
  update_drag((event->position().x() - track().left()) / track().width());
  handle_ = Handle::None;
  emit edit_finished();
}

void SecondaryBand::keyPressEvent(QKeyEvent *event)
{
  if (event->key() != Qt::Key_Left && event->key() != Qt::Key_Right) {
    QWidget::keyPressEvent(event);
    return;
  }
  double delta = event->key() == Qt::Key_Left ? -0.01 : 0.01;
  if (channel_ != 0) delta = std::clamp(delta, -low_, 1.0 - high_);
  set_bounds(low_ + delta, high_ + delta);
  event->accept();
}

void SecondaryBand::update_drag(double position)
{
  double low = initial_low_;
  double high = initial_high_;
  double delta = position - origin_;
  if (handle_ == Handle::Start) {
    low = std::clamp(low + delta, channel_ == 0 ? high - 1.0 : 0.0, high);
  } else if (handle_ == Handle::End) {
    high = std::clamp(high + delta, low, channel_ == 0 ? low + 1.0 : 1.0);
  } else {
    if (channel_ != 0) delta = std::clamp(delta, -low, 1.0 - high);
    low += delta;
    high += delta;
  }
  set_bounds(low, high);
}

void SecondaryBand::set_bounds(double low, double high)
{
  const double width = std::clamp(high - low, 0.0, 1.0);
  if (width >= 1.0 && high_ - low_ >= 1.0) return;
  if (std::abs(low - low_) < 1e-9 && std::abs(high - high_) < 1e-9) return;
  const double center = (low + high) * 0.5;
  emit range_changed(channel_ == 0 ? wrap(center) : center, width);
}
} // namespace color_studio
