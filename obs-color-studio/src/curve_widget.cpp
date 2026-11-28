#include "curve_widget.hpp"

#include <QLineF>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>

namespace {

constexpr int kHandleRadius = 6;
constexpr int kMargin = 26;

} // namespace

CurveWidget::CurveWidget(QWidget *parent, Mode mode)
  : QWidget(parent), mode_(mode), curve_(mode == Mode::Hue ? hue_curves::default_curve() : rgb_curves::default_curve())
{
  setMinimumSize(320, 220);
  setMouseTracking(true);
}

void CurveWidget::set_curve(const rgb_curves::CurvePoints &curve)
{
  curve_ = sanitize(curve);
  active_index_ = -1;
  update();
}

rgb_curves::CurvePoints CurveWidget::sanitize(rgb_curves::CurvePoints points) const
{
  return mode_ == Mode::Hue ? hue_curves::sanitize_curve(std::move(points))
                            : rgb_curves::sanitize_curve(std::move(points));
}

void CurveWidget::set_histogram(const std::array<int, 256> &histogram)
{
  if (histogram_ == histogram) return;
  histogram_ = histogram;
  update();
}

void CurveWidget::set_preview_bin(int bin)
{
  if (preview_bin_ == bin) return;
  preview_bin_ = bin;
  update();
}

QRectF CurveWidget::plot_rect() const
{
  return QRectF(kMargin, kMargin, width() - (2.0 * kMargin), height() - (2.0 * kMargin));
}

QPointF CurveWidget::point_to_canvas(const rgb_curves::CurvePoint &point) const
{
  const QRectF rect = plot_rect();
  return {
    rect.left() + (point.x * rect.width()),
    rect.bottom() - (point.y * rect.height()),
  };
}

rgb_curves::CurvePoint CurveWidget::canvas_to_point(const QPointF &canvas_point) const
{
  const QRectF rect = plot_rect();
  const double x = (canvas_point.x() - rect.left()) / rect.width();
  const double y = (rect.bottom() - canvas_point.y()) / rect.height();
  return {rgb_curves::clamp01(x), rgb_curves::clamp01(y)};
}

int CurveWidget::hit_test_handle(const QPointF &position) const
{
  for (size_t index = 0; index < curve_.size(); ++index) {
    const QPointF handle_pos = point_to_canvas(curve_[index]);
    if (QLineF(position, handle_pos).length() <= (kHandleRadius + 3)) {
      return static_cast<int>(index);
    }
  }

  return -1;
}

void CurveWidget::paintEvent(QPaintEvent *event)
{
  Q_UNUSED(event);

  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillRect(rect(), QColor(28, 28, 28));

  const QRectF rect = plot_rect();
  painter.setPen(QPen(QColor(110, 110, 110), 1.0));
  painter.drawRect(rect);

  painter.setPen(QPen(QColor(90, 90, 90), 1.0, Qt::DashLine));
  for (int i = 1; i < 4; ++i) {
    const double x = rect.left() + (rect.width() * i / 4.0);
    const double y = rect.top() + (rect.height() * i / 4.0);
    painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
  }

  painter.setPen(QPen(QColor(62, 62, 62), 1.0));
  if (mode_ == Mode::Hue) {
    painter.drawLine(QPointF(rect.left(), rect.center().y()), QPointF(rect.right(), rect.center().y()));
    QLinearGradient spectrum(rect.bottomLeft(), rect.bottomRight());
    for (int i = 0; i <= 6; ++i) {
      spectrum.setColorAt(double(i) / 6.0, QColor::fromHsv((i * 60) % 360, 240, 235));
    }
    painter.fillRect(QRectF(rect.left(), rect.bottom() + 5, rect.width(), 8), spectrum);
  } else {
    painter.drawLine(rect.bottomLeft(), rect.topRight());
  }

  if (mode_ == Mode::Rgb && !curve_.empty()) {
    const QPointF first = point_to_canvas(curve_.front());
    const QPointF last = point_to_canvas(curve_.back());
    painter.setPen(QPen(QColor(140, 140, 140, 160), 1.0, Qt::DotLine));
    painter.drawLine(QPointF(rect.left(), first.y()), first);
    painter.drawLine(last, QPointF(rect.right(), last.y()));
  }

  const auto prepared = rgb_curves::prepare_curve(curve_);
  const auto hue = mode_ == Mode::Hue ? hue_curves::prepare_curve(curve_) : hue_curves::PreparedCurve{};
  const auto sample = [&](double x) {
    return mode_ == Mode::Hue ? hue_curves::sample_prepared_curve(hue, x)
                              : rgb_curves::sample_prepared_curve(prepared, x);
  };
  std::array<int, 256> output{};
  for (size_t i = 0; i < histogram_.size(); ++i) {
    const auto bin = size_t(std::lround(255.0 * rgb_curves::sample_prepared_curve(prepared, double(i) / 255.0)));
    output[bin] += histogram_[i];
  }

  const int peak = std::max(*std::max_element(histogram_.begin(), histogram_.end()),
                            *std::max_element(output.begin(), output.end()));
  if (peak > 0) {
    const double scale = 0.85 / std::log1p(peak);
    const auto draw = [&](const auto &bins, const QColor &fill, const QPen &pen) {
      QPainterPath path;
      if (fill.isValid()) path.moveTo(rect.bottomLeft());
      else path.moveTo(point_to_canvas({0.0, std::log1p(bins.front()) * scale}));
      for (size_t i = 0; i < bins.size(); ++i) {
        const auto height = std::log1p(bins[i]) * scale;
        path.lineTo(point_to_canvas({double(i) / 255.0, height}));
      }
      if (fill.isValid()) {
        path.lineTo(rect.bottomRight());
        path.closeSubpath();
        painter.fillPath(path, fill);
      } else {
        painter.strokePath(path, pen);
      }
    };
    auto fill = color_;
    fill.setAlpha(48);
    painter.save();
    painter.setClipRect(rect);
    draw(histogram_, fill, QPen());
    auto outline = color_;
    outline.setAlpha(170);
    draw(output, QColor(), QPen(outline, 1.0, Qt::DashLine));
    painter.restore();
  }

  QPainterPath curve_path;
  bool first = true;
  for (int i = 0; i <= 255; ++i) {
    const double x = static_cast<double>(i) / 255.0;
    const double y = sample(x);
    const QPointF p = point_to_canvas({x, y});
    if (first) {
      curve_path.moveTo(p);
      first = false;
    } else {
      curve_path.lineTo(p);
    }
  }

  painter.setPen(QPen(color_, 2.2));
  painter.drawPath(curve_path);

  if (preview_bin_ >= 0) {
    const double x = double(preview_bin_) / 255.0;
    const auto point = point_to_canvas({x, sample(x)});
    const QColor marker(255, 216, 96);
    painter.setPen(QPen(marker, 1.0, Qt::DashLine));
    painter.drawLine(QPointF(point.x(), rect.bottom()), QPointF(point.x(), rect.top()));
    painter.setPen(QPen(QColor(18, 18, 18), 1.0));
    painter.setBrush(marker);
    painter.drawEllipse(point, 4.5, 4.5);
  }

  for (size_t index = 0; index < curve_.size(); ++index) {
    const QPointF p = point_to_canvas(curve_[index]);
    const bool highlighted = static_cast<int>(index) == active_index_ || static_cast<int>(index) == hover_index_;
    painter.setBrush(highlighted ? QColor(255, 216, 96) : QColor(240, 240, 240));
    painter.setPen(QPen(QColor(18, 18, 18), 1.0));
    painter.drawEllipse(p, kHandleRadius, kHandleRadius);
  }
}

void CurveWidget::mousePressEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton) {
    active_index_ = hit_test_handle(event->position());
    if (active_index_ < 0) {
      if (!plot_rect().contains(event->position())) {
        return;
      }
      begin_edit();
      add_point_at(event->position());
      active_index_ = hit_test_handle(event->position());
    } else {
      begin_edit();
    }
    inspect_at(event->position());
    event->accept();
    update();
    return;
  }

  if (event->button() == Qt::RightButton) {
    const int index = hit_test_handle(event->position());
    if (index >= 0) {
      begin_edit();
      remove_point_at(index);
      end_edit();
      event->accept();
    }
  }
}

void CurveWidget::mouseMoveEvent(QMouseEvent *event)
{
  hover_index_ = hit_test_handle(event->position());
  if (active_index_ >= 0) {
    update_dragged_point(event->position());
  }
  inspect_at(event->position());
  update();
}

void CurveWidget::mouseReleaseEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton) {
    active_index_ = -1;
    inspect_at(event->position());
    end_edit();
    event->accept();
    update();
    return;
  }

  QWidget::mouseReleaseEvent(event);
}

void CurveWidget::mouseDoubleClickEvent(QMouseEvent *event)
{
  if (event->button() == Qt::LeftButton) {
    const bool started_here = !edit_in_progress_;
    begin_edit();
    remove_point_at(hit_test_handle(event->position()));
    if (started_here) {
      end_edit();
    }
    event->accept();
  }
}

void CurveWidget::leaveEvent(QEvent *event)
{
  Q_UNUSED(event);
  hover_index_ = -1;
  if (active_index_ < 0) emit inspectedInputChanged(-1);
  update();
}

void CurveWidget::inspect_at(const QPointF &position)
{
  if (active_index_ >= 0 && size_t(active_index_) < curve_.size()) {
    emit inspectedInputChanged(int(std::lround(curve_[size_t(active_index_)].x * 255.0)));
  } else {
    emit inspectedInputChanged(plot_rect().contains(position)
                                 ? int(std::lround(canvas_to_point(position).x * 255.0)) : -1);
  }
}

void CurveWidget::add_point_at(const QPointF &position)
{
  if (!plot_rect().contains(position)) {
    return;
  }

  auto point = canvas_to_point(position);
  if (mode_ == Mode::Hue) {
    point.x = std::min(point.x, 0.999999);
    hue_curves::add_neutral_neighbors(curve_, point.x);
  }
  curve_.push_back(point);
  curve_ = sanitize(std::move(curve_));
  emit_curve_changed();
}

void CurveWidget::remove_point_at(int index)
{
  if (index < 0 || index >= static_cast<int>(curve_.size()) || (mode_ == Mode::Rgb && curve_.size() <= 2)) {
    return;
  }

  curve_.erase(curve_.begin() + index);
  curve_ = sanitize(std::move(curve_));
  emit_curve_changed();
  update();
}

void CurveWidget::update_dragged_point(const QPointF &position)
{
  if (active_index_ < 0 || active_index_ >= static_cast<int>(curve_.size())) {
    return;
  }

  auto point = canvas_to_point(position);
  point.sample = curve_[static_cast<size_t>(active_index_)].sample;
  point.x = rgb_curves::constrain_drag_x(curve_, static_cast<size_t>(active_index_), point.x);

  if (mode_ == Mode::Hue) point.x = std::min(point.x, 0.999999);
  curve_[static_cast<size_t>(active_index_)] = point;
  curve_ = sanitize(std::move(curve_));
  emit_curve_changed();
}

void CurveWidget::begin_edit()
{
  if (edit_in_progress_) {
    return;
  }

  edit_in_progress_ = true;
  emit editStarted();
}

void CurveWidget::end_edit()
{
  if (!edit_in_progress_) {
    return;
  }

  edit_in_progress_ = false;
  emit editFinished();
}

void CurveWidget::emit_curve_changed()
{
  emit curveChanged(curve_);
  update();
}
