#pragma once

#include <QPointF>
#include <QWidget>

namespace color_studio {
class SecondaryWheel final : public QWidget {
  Q_OBJECT
public:
  explicit SecondaryWheel(QWidget *parent = nullptr);
  void set_chroma(double x, double y);

signals:
  void edit_started();
  void chroma_changed(double x, double y);
  void edit_finished();

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  QRectF disk() const;
  void move_to(QPointF position);
  void change_chroma(QPointF chroma);

  QPointF chroma_;
  bool dragging_ = false;
};
} // namespace color_studio
