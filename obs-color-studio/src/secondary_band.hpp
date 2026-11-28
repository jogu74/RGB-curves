#pragma once

#include <QWidget>

namespace color_studio {
class SecondaryBand final : public QWidget {
  Q_OBJECT
public:
  explicit SecondaryBand(int channel, QWidget *parent = nullptr);
  void set_range(double center, double width, double feather, double hue);

signals:
  void edit_started();
  void edit_finished();
  void range_changed(double center, double width);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  enum class Handle { None, Start, End, Body };
  [[nodiscard]] QRectF track() const;
  [[nodiscard]] double coordinate(double value) const;
  void update_drag(double position);
  void set_bounds(double low, double high);

  int channel_;
  double hue_ = 0;
  double feather_ = 0;
  double low_ = 0;
  double high_ = 1;
  double origin_ = 0;
  double initial_low_ = 0;
  double initial_high_ = 1;
  Handle handle_ = Handle::None;
};
} // namespace color_studio
