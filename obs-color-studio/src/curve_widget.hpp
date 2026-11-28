#pragma once

#include "curve_types.hpp"

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QWidget>

class CurveWidget final : public QWidget {
  Q_OBJECT

public:
  enum class Mode { Rgb, Hue };
  explicit CurveWidget(QWidget *parent = nullptr, Mode mode = Mode::Rgb);

  void set_curve(const rgb_curves::CurvePoints &curve);
  [[nodiscard]] const rgb_curves::CurvePoints &curve() const { return curve_; }
  void set_histogram(const std::array<int, 256> &histogram);
  void set_preview_bin(int bin);
  void set_color(const QColor &color) { color_ = color; update(); }

signals:
  void inspectedInputChanged(int bin);
  void editStarted();
  void editFinished();
  void curveChanged(const rgb_curves::CurvePoints &curve);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void leaveEvent(QEvent *event) override;

private:
  QRectF plot_rect() const;
  QPointF point_to_canvas(const rgb_curves::CurvePoint &point) const;
  rgb_curves::CurvePoint canvas_to_point(const QPointF &canvas_point) const;
  int hit_test_handle(const QPointF &position) const;
  void add_point_at(const QPointF &position);
  void remove_point_at(int index);
  void update_dragged_point(const QPointF &position);
  void inspect_at(const QPointF &position);
  void begin_edit();
  void end_edit();
  void emit_curve_changed();

  [[nodiscard]] rgb_curves::CurvePoints sanitize(rgb_curves::CurvePoints points) const;
  Mode mode_;
  rgb_curves::CurvePoints curve_;
  std::array<int, 256> histogram_{};
  int preview_bin_ = -1;
  QColor color_{232, 232, 232};
  bool edit_in_progress_ = false;
  int active_index_ = -1;
  int hover_index_ = -1;
};
