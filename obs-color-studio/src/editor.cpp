#include "editor.hpp"
#include "curve_widget.hpp"
#include "secondary_band.hpp"
#include "secondary_wheel.hpp"
#include "settings_files.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QToolButton>
#include <QTabWidget>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMessageBox>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace color_studio {
namespace {
struct SecondaryControl {
  const char *key;
  const char *label;
  double SecondarySettings::*value;
  int minimum = -100;
  int maximum = 100;
  int neutral = 0;
};

constexpr std::array secondary_controls{
  SecondaryControl{"temperature", "Temperature", &SecondarySettings::temperature},
  SecondaryControl{"tint", "Tint", &SecondarySettings::tint},
  SecondaryControl{"contrast", "Contrast", &SecondarySettings::contrast},
  SecondaryControl{"sharpen", "Sharpen", &SecondarySettings::sharpen, 0},
  SecondaryControl{"saturation", "Saturation", &SecondarySettings::saturation, 0, 200, 100},
};
constexpr int secondary_slider_scale = 10;

int slider_position(size_t index, double value)
{
  return static_cast<int>(std::lround(value / controls[index].step));
}
}

class PreviewWidget final : public QWidget {
public:
  PreviewWidget(CurveWidget *curve, std::function<void(const std::array<double, 3> &)> on_sample,
                std::function<void(const std::vector<MaskPoint> &)> on_mask, QWidget *parent)
    : QWidget(parent), curve_(curve), on_sample_(std::move(on_sample)), on_mask_(std::move(on_mask))
  {
    setObjectName("video_preview");
    setAccessibleName("Before and after video preview");
    setMinimumSize(300, 200);
    setFocusPolicy(Qt::ClickFocus);
    setMouseTracking(true);
  }

  void set_frame(PreviewFrame frame)
  {
    frame_ = std::move(frame);
    refresh_guides();
    update_cursor();
    update();
  }

  void set_comparison(bool enabled)
  {
    comparison_ = enabled;
    update_cursor();
    update();
  }

  void set_sampling(PreviewInput input)
  {
    sampling_ = input;
    refresh_guides();
    update_cursor();
    update();
  }

  void show_secondary_mask(bool enabled)
  {
    secondary_matte_ = enabled;
    update_cursor();
    update();
  }

  void set_mask_editor(const MaskSettings &mask, bool visible, bool drawing)
  {
    if (drawing_mask_ != drawing || region_.shape != mask.shape) {
      draft_mask_.clear();
      dragging_mask_ = false;
    }
    region_ = mask;
    show_mask_ = visible;
    drawing_mask_ = drawing;
    update_cursor();
    update();
  }

  bool finish_polygon()
  {
    if (!drawing_mask_ || region_.shape != MaskShape::Polygon) return false;
    auto candidate = region_;
    candidate.points = draft_mask_;
    if (!candidate.has_geometry()) return false;
    on_mask_(candidate.points);
    return true;
  }

  void set_curve_channel(int channel, const rgb_curves::CurvePoints &master)
  {
    if (channel_ == channel && (channel <= 0 || master_ == master)) return;
    channel_ = channel;
    master_ = master;
    if (channel_ < 0) inspected_bin_ = -1;
    refresh_guides();
    update();
  }

  void set_show_tone_range(bool enabled)
  {
    show_tone_range_ = enabled;
    refresh_mask();
    update();
  }

  void set_inspected_bin(int bin)
  {
    if (inspected_bin_ == bin) return;
    inspected_bin_ = bin;
    refresh_mask();
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#181a1e"));
    painter.setPen(QColor("#444"));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
    if (frame_.image.isNull()) {
      painter.setPen(QColor("#ddd"));
      painter.drawText(rect(), Qt::AlignCenter, "Waiting for an active SDR source");
      return;
    }

    const QRectF video = video_rect();
    const int frame_width = image_width();
    const int selected = drawing_mask_ && frame_.comparison ? 0 :
                         (sampling_ready() || (secondary_matte_ && (frame_.input == PreviewInput::SecondaryMask ||
                                                  frame_.input == PreviewInput::SecondaryColorGray)))
                           ? (1 + int(frame_.comparison)) : int(frame_.comparison);
    const QRectF after(selected * frame_width, 0, frame_width, frame_.image.height());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(video, frame_.image, after);
    if (!mask_.isNull()) painter.drawImage(video, mask_);
    if (!show_split()) {
      paint_region(painter, video);
      return;
    }

    const double x = video.left() + split_ * video.width();
    painter.save();
    painter.setClipRect(QRectF(video.left(), video.top(), x - video.left(), video.height()));
    painter.drawImage(video, frame_.image, QRectF(0, 0, frame_width, frame_.image.height()));
    painter.restore();

    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(0, 0, 0, 180), 3));
    painter.drawLine(QPointF(x, video.top()), QPointF(x, video.bottom()));
    painter.setPen(QPen(Qt::white, 1));
    painter.drawLine(QPointF(x, video.top()), QPointF(x, video.bottom()));

    const QPointF handle(x, video.center().y());
    painter.setBrush(QColor("#181a1e"));
    painter.drawEllipse(handle, 11, 11);
    painter.drawLine(handle + QPointF(-4, -3), handle + QPointF(-7, 0));
    painter.drawLine(handle + QPointF(-7, 0), handle + QPointF(-4, 3));
    painter.drawLine(handle + QPointF(4, -3), handle + QPointF(7, 0));
    painter.drawLine(handle + QPointF(7, 0), handle + QPointF(4, 3));
    paint_region(painter, video);
  }

  void mousePressEvent(QMouseEvent *event) override
  {
    if (drawing_mask_ && event->button() == Qt::LeftButton) {
      if (frame_.comparison && !frame_.image.isNull() && video_rect().contains(event->position())) {
        const auto point = mask_point(event->position());
        if (region_.shape == MaskShape::Polygon) {
          if (draft_mask_.size() < max_mask_vertices && (draft_mask_.empty() || !(draft_mask_.back() == point)))
            draft_mask_.push_back(point);
        } else {
          draft_mask_ = {point, point};
          dragging_mask_ = true;
        }
        update();
      }
      event->accept();
      return;
    }
    if (sampling_ != PreviewInput::None && event->button() == Qt::LeftButton) {
      if (sampling_ready() && video_rect().contains(event->position())) {
        sample_at(event->position());
      }
      event->accept();
      return;
    }
    if (event->button() != Qt::LeftButton || !show_split() || !video_rect().contains(event->position())) {
      QWidget::mousePressEvent(event);
      return;
    }
    dragging_ = true;
    move_split(event->position().x());
    event->accept();
  }

  void mouseMoveEvent(QMouseEvent *event) override
  {
    if (dragging_mask_ && event->buttons().testFlag(Qt::LeftButton)) {
      draft_mask_.back() = mask_point(event->position());
      update();
      event->accept();
      return;
    }
    pointer_ = event->position();
    update_preview_bin();
    if (dragging_ && event->buttons().testFlag(Qt::LeftButton)) {
      move_split(event->position().x());
      event->accept();
      return;
    }
    QWidget::mouseMoveEvent(event);
  }

  void leaveEvent(QEvent *event) override
  {
    pointer_.reset();
    update_preview_bin();
    QWidget::leaveEvent(event);
  }

  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (dragging_mask_ && event->button() == Qt::LeftButton) {
      dragging_mask_ = false;
      draft_mask_.back() = mask_point(event->position());
      auto candidate = region_;
      candidate.points = draft_mask_;
      if (candidate.has_geometry()) on_mask_(candidate.points);
      else draft_mask_.clear();
      update();
      event->accept();
      return;
    }
    if (dragging_ && event->button() == Qt::LeftButton) {
      move_split(event->position().x());
      dragging_ = false;
      event->accept();
      return;
    }
    QWidget::mouseReleaseEvent(event);
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if (show_split() && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right)) {
      split_ = std::clamp(split_ + (event->key() == Qt::Key_Left ? -0.02 : 0.02), 0.0, 1.0);
      update();
      event->accept();
      return;
    }
    QWidget::keyPressEvent(event);
  }

private:
  [[nodiscard]] bool show_split() const { return !drawing_mask_ && !secondary_matte_ && sampling_ == PreviewInput::None && comparison_ && frame_.comparison && !frame_.image.isNull(); }

  MaskPoint mask_point(const QPointF &position) const
  {
    const auto video = video_rect();
    if (video.isEmpty()) return {};
    return {std::clamp((position.x() - video.left()) / video.width(), 0.0, 1.0),
            std::clamp((position.y() - video.top()) / video.height(), 0.0, 1.0)};
  }

  void paint_region(QPainter &painter, const QRectF &video)
  {
    if (!show_mask_) return;
    const auto &points = drawing_mask_ ? draft_mask_ : region_.points;
    if (points.empty()) return;
    const auto pixel = [&](const MaskPoint &point) {
      return QPointF(video.left() + point.x * video.width(), video.top() + point.y * video.height());
    };
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipRect(video);
    painter.setPen(QPen(QColor("#ffda69"), 2, Qt::DashLine));
    painter.setBrush(Qt::NoBrush);
    if (region_.shape == MaskShape::Polygon) {
      QPolygonF polygon;
      for (const auto &point : points) polygon << pixel(point);
      if (drawing_mask_) painter.drawPolyline(polygon);
      else painter.drawPolygon(polygon);
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor("#ffda69"));
      for (const auto &point : polygon) painter.drawEllipse(point, 3, 3);
    } else if (points.size() == 2) {
      const auto bounds = QRectF(pixel(points[0]), pixel(points[1])).normalized();
      if (region_.shape == MaskShape::Ellipse) painter.drawEllipse(bounds);
      else painter.drawRect(bounds);
    }
    painter.restore();
  }

  [[nodiscard]] bool sampling_ready() const
  {
    return sampling_ != PreviewInput::None && frame_.input == sampling_ && !frame_.image.isNull();
  }

  [[nodiscard]] int image_width() const
  {
    return frame_.image.width() / (1 + int(frame_.comparison) + int(frame_.input != PreviewInput::None));
  }

  // The atlas stores sRGB-encoded premultiplied pixels.
  static double straight_component(uint8_t value, uint8_t alpha)
  {
    const double encoded = double(value) / 255.0;
    if (alpha == 255) return encoded;
    const double linear = encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
    const double straight = std::min(1.0, linear * 255.0 / alpha);
    return straight <= 0.0031308 ? straight * 12.92 : 1.055 * std::pow(straight, 1.0 / 2.4) - 0.055;
  }

  void refresh_guides()
  {
    std::array<int, 256> histogram{};
    bins_.clear();
    if (channel_ >= 0 && sampling_ == PreviewInput::None && frame_.input == PreviewInput::Rgb && !frame_.image.isNull()) {
      const int width = image_width();
      const int left = width * (1 + int(frame_.comparison));
      const auto master = rgb_curves::prepare_curve(master_);
      const bool use_master = channel_ > 0 && master_ != rgb_curves::default_curve();
      bins_.reserve(size_t(width) * frame_.image.height());
      for (int y = 0; y < frame_.image.height(); ++y) {
        const auto *pixel = frame_.image.constScanLine(y) + left * 4;
        for (int x = 0; x < width; ++x, pixel += 4) {
          if (!pixel[3]) {
            bins_.push_back(-1);
            continue;
          }
          std::array rgb{straight_component(pixel[0], pixel[3]), straight_component(pixel[1], pixel[3]),
                         straight_component(pixel[2], pixel[3])};
          if (use_master) rgb = rgb_curves::apply_master_curve(master, rgb);
          const double value = channel_ == 0 ? 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]
                                             : rgb[size_t(channel_ - 1)];
          const int bin = int(std::lround(value * 255.0));
          ++histogram[size_t(bin)];
          bins_.push_back(static_cast<int16_t>(bin));
        }
      }
    }
    curve_->set_histogram(histogram);
    update_preview_bin();
    refresh_mask();
  }

  void update_preview_bin()
  {
    int bin = -1;
    if (pointer_ && !bins_.empty() && video_rect().contains(*pointer_)) {
      const auto point = frame_point(*pointer_);
      bin = bins_[size_t(point.y()) * image_width() + point.x()];
    }
    curve_->set_preview_bin(bin);
  }

  void refresh_mask()
  {
    if (!show_tone_range_ || inspected_bin_ < 0 || bins_.empty()) {
      mask_ = {};
      return;
    }

    constexpr int bin_radius = 10;
    const int width = image_width();
    const int height = frame_.image.height();
    if (mask_.size() != QSize(width, height)) mask_ = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    if (mask_.isNull()) return;
    for (int y = 0; y < height; ++y) {
      auto *row = reinterpret_cast<QRgb *>(mask_.scanLine(y));
      const auto *bins = bins_.data() + size_t(y) * width;
      for (int x = 0; x < width; ++x) {
        row[x] = bins[x] >= 0 && std::abs(bins[x] - inspected_bin_) <= bin_radius ? 0 : qRgba(0, 0, 0, 170);
      }
    }
  }

  [[nodiscard]] QPoint frame_point(const QPointF &position) const
  {
    const auto video = video_rect();
    return {std::clamp(int((position.x() - video.x()) * image_width() / video.width()), 0, image_width() - 1),
            std::clamp(int((position.y() - video.y()) * frame_.image.height() / video.height()), 0, frame_.image.height() - 1)};
  }

  void sample_at(const QPointF &position)
  {
    const int width = image_width();
    const auto &image = frame_.image;
    const int left = width * (1 + int(frame_.comparison));
    const auto point = frame_point(position);
    const auto area = QRect(0, 0, width, image.height()).intersected(QRect(point - QPoint(2, 2), QSize(5, 5)));
    std::array<double, 3> rgb{};
    int samples = 0;
    for (int row = area.top(); row <= area.bottom(); ++row) {
      for (int col = area.left(); col <= area.right(); ++col) {
        const auto pixel = image.pixel(left + col, row);
        const auto alpha = static_cast<uint8_t>(qAlpha(pixel));
        if (alpha == 0 || (sampling_ == PreviewInput::Rgb && alpha != 255)) continue;
        rgb[0] += straight_component(static_cast<uint8_t>(qRed(pixel)), alpha);
        rgb[1] += straight_component(static_cast<uint8_t>(qGreen(pixel)), alpha);
        rgb[2] += straight_component(static_cast<uint8_t>(qBlue(pixel)), alpha);
        ++samples;
      }
    }
    if (samples > 0) {
      for (auto &value : rgb) value /= samples;
      on_sample_(rgb);
    } else if (sampling_ == PreviewInput::Hue || sampling_ == PreviewInput::Secondary) {
      on_sample_(rgb);
    }
  }

  [[nodiscard]] QRectF video_rect() const
  {
    QSize frame_size = frame_.image.size();
    frame_size.setWidth(image_width());
    const QSize scaled = frame_size.scaled(size() - QSize(2, 2), Qt::KeepAspectRatio);
    return QRectF((width() - scaled.width()) / 2.0, (height() - scaled.height()) / 2.0,
                  scaled.width(), scaled.height());
  }

  void move_split(double x)
  {
    const auto video = video_rect();
    if (video.width() > 0) {
      split_ = std::clamp((x - video.left()) / video.width(), 0.0, 1.0);
      update();
    }
  }

  void update_cursor()
  {
    if ((drawing_mask_ && frame_.comparison && !frame_.image.isNull()) ||
        sampling_ready()) {
      setCursor(Qt::CrossCursor);
    } else if (show_split()) {
      setCursor(Qt::SplitHCursor);
    } else {
      dragging_ = false;
      unsetCursor();
    }
  }

  CurveWidget *curve_;
  std::function<void(const std::array<double, 3> &)> on_sample_;
  std::optional<QPointF> pointer_;
  rgb_curves::CurvePoints master_;
  std::vector<int16_t> bins_;
  QImage mask_;
  int channel_ = -1;
  int inspected_bin_ = -1;
  bool show_tone_range_ = false;
  std::function<void(const std::vector<MaskPoint> &)> on_mask_;
  MaskSettings region_;
  std::vector<MaskPoint> draft_mask_;
  bool show_mask_ = false;
  bool drawing_mask_ = false;
  bool dragging_mask_ = false;
  PreviewFrame frame_;
  double split_ = 0.5;
  bool comparison_ = true;
  PreviewInput sampling_ = PreviewInput::None;
  bool secondary_matte_ = false;
  bool dragging_ = false;
};

Editor::Editor(const StudioSettings &initial, const QString &preset_directory, std::function<void(const StudioSettings &)> on_change,
               std::function<PreviewFrame(bool, PreviewInput)> preview, QWidget *parent)
  : QDialog(parent), settings_(initial), preset_directory_(preset_directory), on_change_(std::move(on_change)),
    preview_provider_(std::move(preview))
{
  setWindowTitle("Color Studio");
  resize(850, 410);

  auto *root = new QVBoxLayout(this);
  auto *body = new QSplitter(Qt::Horizontal, this);
  body->setObjectName("preview_splitter");
  body->setChildrenCollapsible(false);
  body->setHandleWidth(9);
  body->setStyleSheet("QSplitter#preview_splitter::handle { background: palette(mid); margin: 4px 3px; }"
                      "QSplitter#preview_splitter::handle:hover { background: palette(highlight); }");
  root->addWidget(body, 1);

  auto *preview_panel = new QWidget(body);
  auto *preview_column = new QVBoxLayout(preview_panel);
  preview_column->setContentsMargins(0, 0, 0, 0);
  auto *comparison = new QCheckBox("Before/After", preview_panel);
  comparison->setObjectName("before_after");
  comparison->setToolTip("Left: before correction. Right: after correction. Drag the divider to compare.");
  comparison->setChecked(true);
  preview_column->addWidget(comparison);
  auto *tabs = new QTabWidget(body);
  tabs->setObjectName("grading_tabs");
  body->addWidget(preview_panel);
  body->addWidget(tabs);
  body->setStretchFactor(0, 3);
  body->setStretchFactor(1, 2);
  body->handle(1)->setToolTip("Drag to resize the video preview and grading controls.");
  auto *basic_tab = new QWidget(tabs);
  auto *correction = new QVBoxLayout(basic_tab);
  tabs->addTab(basic_tab, "Basic Correction");
  enabled_ = new QCheckBox("Basic Correction", this);
  enabled_->setObjectName("basic_enabled");
  correction->addWidget(enabled_);
  controls_panel_ = new QWidget(this);
  auto *form = new QFormLayout(controls_panel_);
  form->setContentsMargins(0, 0, 0, 0);
  correction->addWidget(controls_panel_);
  correction->addStretch();

  for (size_t i = 0; i < controls.size(); ++i) {
    const auto &control = controls[i];
    auto *row = new QHBoxLayout();
    auto *slider = new QSlider(Qt::Horizontal, this);
    auto *number = new QDoubleSpinBox(this);
    sliders_[i] = slider;
    numbers_[i] = number;
    number->setObjectName(QString::fromLatin1(control.key));
    slider->setObjectName(QString::fromLatin1(control.key) + "_slider");
    slider->setAccessibleName(QString::fromUtf8(control.label));
    slider->setRange(slider_position(i, -control.limit), slider_position(i, control.limit));
    number->setDecimals(i == Exposure ? 2 : 1);
    number->setRange(-control.limit, control.limit);
    number->setSingleStep(control.step);
    number->setKeyboardTracking(false);
    row->addWidget(slider, 1);
    row->addWidget(number);
    auto *label = new QLabel(QString::fromUtf8(control.label), this);
    label->setBuddy(number);
    form->addRow(label, row);

    connect(slider, &QSlider::sliderPressed, this, [this] {
      history_.begin(settings_);
      update_history_buttons();
    });
    connect(slider, &QSlider::sliderReleased, this, [this] {
      history_.commit(settings_);
      update_history_buttons();
    });
    connect(slider, &QSlider::valueChanged, this, [this, i](int value) {
      set_value(i, value * controls[i].step);
    });
    connect(number, &QDoubleSpinBox::valueChanged, this, [this, i](double value) { set_value(i, value); });
  }
  auto *lut_buttons = new QHBoxLayout();
  lut_name_ = new QLabel(this);
  lut_name_->setObjectName("input_lut_name");
  lut_name_->setWordWrap(true);
  lut_name_->setTextFormat(Qt::PlainText);
  auto *choose = new QPushButton("Choose LUT...", this);
  choose->setObjectName("choose_lut");
  remove_lut_ = new QPushButton("Remove", this);
  remove_lut_->setObjectName("remove_lut");
  lut_buttons->addWidget(choose);
  lut_buttons->addWidget(remove_lut_);
  lut_buttons->addStretch();
  form->insertRow(0, "Input LUT", lut_name_);
  form->insertRow(1, lut_buttons);
  connect(choose, &QPushButton::clicked, this, &Editor::choose_lut);
  connect(remove_lut_, &QPushButton::clicked, this, [this] {
    auto next = settings_;
    next.input_lut.reset();
    apply(next, true);
  });

  connect(enabled_, &QCheckBox::toggled, this, [this](bool checked) {
    auto next = settings_;
    next.enabled = checked;
    apply(next, true);
  });

  auto *curves_tab = new QWidget(tabs);
  auto *curves_layout = new QVBoxLayout(curves_tab);
  curves_enabled_ = new QCheckBox("Enable Curves", curves_tab);
  curves_enabled_->setObjectName("curves_enabled");
  curves_layout->addWidget(curves_enabled_);
  curves_panel_ = new QWidget(curves_tab);
  auto *curve_tools = new QVBoxLayout(curves_panel_);
  curve_tools->setContentsMargins(0, 0, 0, 0);
  curves_layout->addWidget(curves_panel_, 1);

  channel_ = new QComboBox(curves_panel_);
  channel_->setObjectName("curve_channel");
  channel_->addItems({"Neutral", "Red", "Green", "Blue"});
  curve_tools->addWidget(channel_);
  curve_ = new CurveWidget(curves_panel_);
  curve_->setObjectName("rgb_curve");
  curve_tools->addWidget(curve_, 1);
  auto *guides = new QLabel("Filled histogram shows input. Dashed line shows curve output.\nHover over the image to locate a tone on the curve.", curves_panel_);
  guides->setWordWrap(true);
  curve_tools->addWidget(guides);
  auto *show_tone_range = new QCheckBox("Show tone range on image", curves_panel_);
  show_tone_range->setObjectName("show_tone_range");
  show_tone_range->setToolTip("Hover over the graph to highlight matching tones in the graded image.");
  curve_tools->addWidget(show_tone_range);
  auto *sample_row = new QHBoxLayout();
  const std::array labels{"Shadow", "Midtone", "Highlight"};
  for (size_t i = 0; i < pipettes_.size(); ++i) {
    auto *button = new QPushButton(labels[i], curves_panel_);
    button->setCheckable(true);
    button->setToolTip("Sample a neutral area in the video preview");
    button->setObjectName(QString("pipette_%1").arg(i));
    pipettes_[i] = button;
    sample_row->addWidget(button);
    connect(button, &QPushButton::clicked, this, [this, i](bool checked) {
      select_sample(checked ? static_cast<rgb_curves::NeutralSample>(i + 1) : rgb_curves::NeutralSample::None);
    });
  }
  curve_tools->addLayout(sample_row);
  sample_status_ = new QLabel(curves_panel_);
  sample_status_->setWordWrap(true);
  curve_tools->addWidget(sample_status_);
  auto *reset_curves = new QPushButton("Reset Curves", curves_panel_);
  curve_tools->addWidget(reset_curves);
  tabs->addTab(curves_tab, "Curves");

  preview_ = new PreviewWidget(curve_, [this](const auto &sample) {
    if (secondary_sampling_) apply_secondary_sample(sample);
    else if (hue_sampling_) apply_hue_sample(sample);
    else apply_sample(sample);
  },
                               [this](const auto &points) { apply_mask_geometry(points); }, preview_panel);
  preview_column->addWidget(preview_, 1);
  body->setSizes({510, 340});
  connect(comparison, &QCheckBox::toggled, this, [this](bool enabled) { preview_->set_comparison(enabled); });
  connect(curve_, &CurveWidget::inspectedInputChanged, preview_, &PreviewWidget::set_inspected_bin);
  connect(show_tone_range, &QCheckBox::toggled, preview_, &PreviewWidget::set_show_tone_range);
  connect(tabs, &QTabWidget::currentChanged, this, [this, tabs, curves_tab] {
    curves_tab_active_ = tabs->currentWidget() == curves_tab;
    select_sample(rgb_curves::NeutralSample::None);
    refresh_curve();
  });
  connect(curves_enabled_, &QCheckBox::toggled, this, [this](bool enabled) {
    auto next = settings_;
    next.curves_enabled = enabled;
    apply(next, true);
  });
  connect(channel_, &QComboBox::currentIndexChanged, this, [this] { refresh_curve(); });
  connect(curve_, &CurveWidget::editStarted, this, [this] {
    history_.begin(settings_);
    update_history_buttons();
  });
  connect(curve_, &CurveWidget::editFinished, this, [this] {
    history_.commit(settings_);
    update_history_buttons();
  });
  connect(curve_, &CurveWidget::curveChanged, this, [this](const rgb_curves::CurvePoints &points) {
    auto next = settings_;
    auto curves = curve_points(next.curves);
    curves[static_cast<size_t>(channel_->currentIndex())] = points;
    next.curves = store_curves(std::move(curves));
    apply(next, !history_.transaction_active());
  });
  connect(reset_curves, &QPushButton::clicked, this, [this] {
    auto next = settings_;
    next.curves.reset();
    select_sample(rgb_curves::NeutralSample::None);
    apply(next, true);
  });

  auto *hue_tab = new QWidget(tabs);
  auto *hue_layout = new QVBoxLayout(hue_tab);
  hue_enabled_ = new QCheckBox("Enable Hue Curves", hue_tab);
  hue_enabled_->setObjectName("hue_enabled");
  hue_layout->addWidget(hue_enabled_);
  hue_controls_ = new QWidget(hue_tab);
  auto *hue_tools = new QVBoxLayout(hue_controls_);
  hue_tools->setContentsMargins(0, 0, 0, 0);
  hue_layout->addWidget(hue_controls_, 1);
  hue_channel_ = new QComboBox(hue_controls_);
  hue_channel_->setObjectName("hue_channel");
  hue_channel_->addItems({"Hue vs Sat", "Hue vs Hue", "Hue vs Luma"});
  hue_tools->addWidget(hue_channel_);
  hue_curve_ = new CurveWidget(hue_controls_, CurveWidget::Mode::Hue);
  hue_curve_->setObjectName("hue_curve");
  hue_tools->addWidget(hue_curve_, 1);
  hue_pipette_ = new QPushButton("Pick Hue", hue_controls_);
  hue_pipette_->setObjectName("pick_hue");
  hue_pipette_->setCheckable(true);
  hue_pipette_->setToolTip("Add or locate a point on the selected curve using a color from the preview");
  hue_tools->addWidget(hue_pipette_);
  hue_sample_status_ = new QLabel(hue_controls_);
  hue_sample_status_->setWordWrap(true);
  hue_tools->addWidget(hue_sample_status_);
  auto *reset_hue = new QPushButton("Reset Hue Curves", hue_controls_);
  hue_tools->addWidget(reset_hue);
  tabs->addTab(hue_tab, "Hue Curves");

  connect(hue_enabled_, &QCheckBox::toggled, this, [this](bool enabled) {
    auto next = settings_;
    next.hue_enabled = enabled;
    apply(next, true);
  });
  connect(hue_channel_, &QComboBox::currentIndexChanged, this, [this] {
    hue_curve_->set_preview_bin(-1);
    if (!hue_sampling_) hue_sample_status_->clear();
    refresh_hue_curve();
  });
  connect(hue_pipette_, &QPushButton::clicked, this, &Editor::set_hue_sampling);
  connect(tabs, &QTabWidget::currentChanged, this, [this, tabs, hue_tab] {
    if (hue_sampling_ && tabs->currentWidget() != hue_tab) set_hue_sampling(false);
  });
  connect(hue_curve_, &CurveWidget::editStarted, this, [this] {
    history_.begin(settings_);
    update_history_buttons();
  });
  connect(hue_curve_, &CurveWidget::editFinished, this, [this] {
    history_.commit(settings_);
    update_history_buttons();
  });
  connect(hue_curve_, &CurveWidget::curveChanged, this, [this](const rgb_curves::CurvePoints &points) {
    auto next = settings_;
    auto curves = hue_points(next.hue);
    curves[static_cast<size_t>(hue_channel_->currentIndex())] = points;
    next.hue = store_hue(std::move(curves));
    apply(next, !history_.transaction_active());
  });
  connect(reset_hue, &QPushButton::clicked, this, [this] {
    auto next = settings_;
    next.hue.reset();
    apply(next, true);
  });

  auto *mask_tab = new QWidget(tabs);
  auto *mask_layout = new QVBoxLayout(mask_tab);
  auto *mask_form = new QFormLayout();
  mask_layout->addLayout(mask_form);
  mask_enabled_ = new QCheckBox("Enable Mask", mask_tab);
  mask_enabled_->setObjectName("mask_enabled");
  mask_form->addRow(mask_enabled_);
  mask_shape_ = new QComboBox(mask_tab);
  mask_shape_->setObjectName("mask_shape");
  mask_shape_->addItems({"Rectangle", "Ellipse", "Polygon"});
  mask_form->addRow("Shape", mask_shape_);
  mask_feather_ = new QDoubleSpinBox(mask_tab);
  mask_feather_->setObjectName("mask_feather");
  mask_feather_->setRange(0, 50);
  mask_feather_->setSingleStep(0.5);
  mask_feather_->setDecimals(1);
  mask_feather_->setSuffix(" %");
  mask_feather_->setToolTip("Transition width as a percentage of the shorter image edge");
  mask_feather_->setKeyboardTracking(false);
  mask_form->addRow("Feather", mask_feather_);
  mask_inverted_ = new QCheckBox("Invert Mask", mask_tab);
  mask_inverted_->setObjectName("mask_inverted");
  mask_form->addRow(mask_inverted_);
  draw_mask_ = new QPushButton("Draw Mask", mask_tab);
  draw_mask_->setObjectName("draw_mask");
  finish_polygon_ = new QPushButton("Finish Polygon", mask_tab);
  finish_polygon_->setObjectName("finish_polygon");
  auto *mask_buttons = new QHBoxLayout();
  mask_buttons->addWidget(draw_mask_);
  mask_buttons->addWidget(finish_polygon_);
  mask_layout->addLayout(mask_buttons);
  mask_status_ = new QLabel(mask_tab);
  mask_status_->setWordWrap(true);
  mask_layout->addWidget(mask_status_);
  auto *reset_mask = new QPushButton("Reset Mask", mask_tab);
  mask_layout->addWidget(reset_mask);
  mask_layout->addStretch();
  tabs->addTab(mask_tab, "Mask");

  connect(tabs, &QTabWidget::currentChanged, this, [this, tabs, mask_tab] {
    mask_tab_active_ = tabs->currentWidget() == mask_tab;
    set_mask_drawing(false);
  });
  connect(mask_enabled_, &QCheckBox::toggled, this, [this](bool enabled) {
    auto next = settings_;
    next.mask.enabled = enabled;
    apply(next, true);
  });
  connect(mask_shape_, &QComboBox::currentIndexChanged, this, [this](int index) {
    auto next = settings_;
    const auto shape = static_cast<MaskShape>(index + 1);
    if (shape == MaskShape::Polygon || next.mask.shape == MaskShape::Polygon) {
      next.mask.points.clear();
      next.mask.enabled = false;
    }
    next.mask.shape = shape;
    set_mask_drawing(false);
    apply(next, true);
  });
  connect(mask_feather_, &QDoubleSpinBox::valueChanged, this, [this](double percent) {
    auto next = settings_;
    next.mask.feather = percent / 100.0;
    apply(next, true);
  });
  connect(mask_inverted_, &QCheckBox::toggled, this, [this](bool inverted) {
    auto next = settings_;
    next.mask.inverted = inverted;
    apply(next, true);
  });
  connect(draw_mask_, &QPushButton::clicked, this, [this] { set_mask_drawing(!mask_drawing_); });
  connect(finish_polygon_, &QPushButton::clicked, this, [this] {
    if (!preview_->finish_polygon()) mask_status_->setText("Add at least three points enclosing an area.");
  });
  connect(reset_mask, &QPushButton::clicked, this, [this] {
    auto next = settings_;
    next.mask = {};
    set_mask_drawing(false);
    apply(next, true);
  });

  auto *secondary_tab = new QWidget(tabs);
  secondary_tab->setObjectName("hsl_secondary_tab");
  auto *secondary_layout = new QVBoxLayout(secondary_tab);
  secondary_layout->setSpacing(6);
  secondary_enabled_ = new QCheckBox("Enable HSL Secondary", secondary_tab);
  secondary_enabled_->setObjectName("secondary_enabled");
  secondary_layout->addWidget(secondary_enabled_);
  secondary_controls_ = new QWidget(secondary_tab);
  auto *secondary_tools = new QVBoxLayout(secondary_controls_);
  secondary_tools->setContentsMargins(0, 0, 0, 0);
  secondary_tools->setSpacing(6);
  auto *secondary_scroll = new QScrollArea(secondary_tab);
  secondary_scroll->setFrameShape(QFrame::NoFrame);
  secondary_scroll->setWidgetResizable(true);
  secondary_scroll->setWidget(secondary_controls_);
  secondary_layout->addWidget(secondary_scroll, 1);

  auto *key = new QGroupBox("Color Key", secondary_controls_);
  auto *key_layout = new QVBoxLayout(key);
  key_layout->setSpacing(2);
  secondary_tools->addWidget(key);
  auto *pick_row = new QHBoxLayout();
  secondary_pipette_ = new QPushButton("Pick Color", key);
  secondary_pipette_->setObjectName("pick_secondary");
  secondary_pipette_->setCheckable(true);
  pick_row->addWidget(secondary_pipette_);
  pick_row->addStretch();
  key_layout->addLayout(pick_row);

  auto *swatches = new QHBoxLayout();
  constexpr std::array swatch_names{"Red", "Yellow", "Green", "Cyan", "Blue", "Magenta", "Neutrals"};
  for (size_t i = 0; i < swatch_names.size(); ++i) {
    const bool neutral = i + 1 == swatch_names.size();
    const QColor color = neutral ? QColor("#cbd0d8") : QColor::fromHsv(int(i) * 60, 215, 220);
    auto *swatch = new QToolButton(key);
    swatch->setFixedSize(24, 19);
    swatch->setAccessibleName(swatch_names[i]);
    swatch->setToolTip(swatch_names[i]);
    swatch->setStyleSheet(QString("QToolButton { background: %1; border: 1px solid #65768e; border-radius: 3px; }"
                                  "QToolButton:hover, QToolButton:focus { border: 2px solid #cbedff; }").arg(color.name()));
    swatches->addWidget(swatch);
    connect(swatch, &QToolButton::clicked, this, [this, i, neutral] {
      auto next = settings_;
      next.secondary.channels = {true, true, true};
      next.secondary.center = {neutral ? 0.0 : double(i) / 6, neutral ? 0.0 : 0.8, 0.5};
      next.secondary.width = {neutral ? 1.0 : 1.0 / 6.0, neutral ? 0.3 : 0.5, 1.0};
      next.secondary.inverted = false;
      set_secondary_sampling(false);
      apply(next, true);
    });
  }
  swatches->addStretch();
  key_layout->addLayout(swatches);

  secondary_status_ = new QLabel(key);
  secondary_status_->setWordWrap(true);
  key_layout->addWidget(secondary_status_);

  const auto number = [this](const QString &name, double minimum, double maximum, const QString &suffix) {
    auto *spin = new QDoubleSpinBox(secondary_controls_);
    spin->setObjectName(name);
    spin->setRange(minimum, maximum);
    spin->setDecimals(1);
    spin->setSuffix(suffix);
    spin->setKeyboardTracking(false);
    return spin;
  };

  auto *numeric = new QWidget(key);
  auto *numeric_layout = new QFormLayout(numeric);
  numeric_layout->setContentsMargins(0, 0, 0, 0);
  const auto range_names = std::array{"Hue", "Saturation", "Lightness"};
  const auto range_ids = std::array{"hue", "sat", "light"};
  for (size_t i = 0; i < range_names.size(); ++i) {
    auto *band_row = new QHBoxLayout();
    auto *name = new QLabel(QString(range_names[i]).left(1), key);
    name->setFixedWidth(16);
    band_row->addWidget(name);
    secondary_bands_[i] = new SecondaryBand(int(i), key);
    secondary_bands_[i]->setObjectName(QString("secondary_%1_band").arg(range_ids[i]));
    secondary_bands_[i]->setAccessibleName(QString("%1 range").arg(range_names[i]));
    band_row->addWidget(secondary_bands_[i], 1);
    secondary_channels_[i] = new QCheckBox(key);
    secondary_channels_[i]->setObjectName(QString("secondary_%1_enabled").arg(range_ids[i]));
    secondary_channels_[i]->setAccessibleName(QString("Use %1 in selection").arg(range_names[i]));
    secondary_channels_[i]->setToolTip(secondary_channels_[i]->accessibleName());
    band_row->addWidget(secondary_channels_[i]);
    key_layout->addLayout(band_row);

    connect(secondary_bands_[i], &SecondaryBand::edit_started, this, [this] {
      history_.begin(settings_);
      update_history_buttons();
    });
    connect(secondary_bands_[i], &SecondaryBand::edit_finished, this, [this] {
      history_.commit(settings_);
      update_history_buttons();
    });
    connect(secondary_bands_[i], &SecondaryBand::range_changed, this, [this, i](double center, double width) {
      auto next = settings_;
      next.secondary.center[i] = center;
      next.secondary.width[i] = width;
      apply(next, !history_.transaction_active());
    });
    connect(secondary_channels_[i], &QCheckBox::toggled, this, [this, i](bool enabled) {
      auto next = settings_;
      next.secondary.channels[i] = enabled;
      apply(next, true);
    });

    const double scale = i == 0 ? 360.0 : 100.0;
    const QString suffix = i == 0 ? QString(QChar(0x00b0)) : " %";
    auto *range = new QHBoxLayout();
    secondary_center_[i] = number(QString("secondary_%1_center").arg(range_ids[i]), 0, scale, suffix);
    secondary_width_[i] = number(QString("secondary_%1_width").arg(range_ids[i]), 0, scale, suffix);
    secondary_center_[i]->setAccessibleName(QString("%1 center").arg(range_names[i]));
    secondary_width_[i]->setAccessibleName(QString("%1 width").arg(range_names[i]));
    range->addWidget(secondary_center_[i], 1);
    range->addWidget(secondary_width_[i], 1);
    numeric_layout->addRow(range_names[i], range);
    connect(secondary_center_[i], &QDoubleSpinBox::valueChanged, this, [this, i, scale](double value) {
      auto next = settings_;
      next.secondary.center[i] = value / scale;
      apply(next, true);
    });
    connect(secondary_width_[i], &QDoubleSpinBox::valueChanged, this, [this, i, scale](double value) {
      auto next = settings_;
      next.secondary.width[i] = value / scale;
      apply(next, true);
    });
  }

  auto *mask_row = new QHBoxLayout();
  show_secondary_mask_ = new QCheckBox("Show Mask", key);
  show_secondary_mask_->setObjectName("show_secondary_mask");
  show_secondary_mask_->setToolTip("Inspect the selection mask. Editing a correction returns to the graded preview.");
  secondary_mask_view_ = new QComboBox(key);
  secondary_mask_view_->setObjectName("secondary_mask_view");
  secondary_mask_view_->addItems({"Color / Gray", "Black / White"});
  mask_row->addWidget(show_secondary_mask_);
  mask_row->addWidget(secondary_mask_view_, 1);
  key_layout->addLayout(mask_row);
  auto *numeric_toggle = new QCheckBox("Numeric ranges (center / width)", key);
  key_layout->addWidget(numeric_toggle);
  key_layout->addWidget(numeric);
  numeric->hide();
  connect(numeric_toggle, &QCheckBox::toggled, numeric, &QWidget::setVisible);

  auto *refine = new QGroupBox("Refine Selection", secondary_controls_);
  auto *refine_layout = new QFormLayout(refine);
  secondary_tools->addWidget(refine);
  secondary_feather_ = number("secondary_feather", 0, 50, " %");
  refine_layout->addRow("Feather", secondary_feather_);
  secondary_inverted_ = new QCheckBox("Invert Selection", refine);
  secondary_inverted_->setObjectName("secondary_invert");
  refine_layout->addRow(secondary_inverted_);

  auto *correction_group = new QGroupBox("Local Correction", secondary_controls_);
  auto *local_layout = new QVBoxLayout(correction_group);
  secondary_tools->addWidget(correction_group);
  auto *wheel_view = new QComboBox(correction_group);
  wheel_view->setObjectName("secondary_wheel_view");
  wheel_view->setAccessibleName("Color wheel layout");
  wheel_view->addItems({"One Wheel", "Three Wheels"});
  local_layout->addWidget(wheel_view, 0, Qt::AlignLeft);
  auto *wheels = new QHBoxLayout();
  std::array<QWidget *, 3> tone_panels{};
  const std::array<QString, 3> tone_names{"Shadows", "Midtones", "Highlights"};
  const auto begin_tone_edit = [this] {
    history_.begin(settings_);
    update_history_buttons();
  };
  const auto end_tone_edit = [this] {
    history_.commit(settings_);
    update_history_buttons();
  };
  const auto apply_correction = [this](const StudioSettings &next) {
    show_secondary_mask_->setChecked(false);
    apply(next, !history_.transaction_active());
  };
  for (size_t i = 0; i < tone_names.size(); ++i) {
    auto *panel = new QWidget(correction_group);
    tone_panels[i] = panel;
    auto *column = new QVBoxLayout(panel);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(2);
    auto *title = new QLabel(tone_names[i], panel);
    title->setAlignment(Qt::AlignCenter);
    column->addWidget(title);
    auto *wheel_row = new QHBoxLayout();
    wheel_row->setSpacing(0);
    wheel_row->addStretch();
    auto *wheel = new SecondaryWheel(panel);
    wheel->setObjectName("secondary_wheel_" + tone_names[i].toLower());
    wheel->setAccessibleName(tone_names[i] + " tint");
    wheel->setMaximumWidth(112);
    secondary_wheels_[i] = wheel;
    wheel_row->addWidget(wheel, 1);
    auto *level = new QSlider(Qt::Vertical, panel);
    level->setRange(-100, 100);
    level->setSingleStep(1);
    level->setPageStep(10);
    level->setObjectName("secondary_level_" + tone_names[i].toLower());
    level->setAccessibleName(tone_names[i] + " exposure");
    level->setToolTip(tone_names[i] + " exposure");
    secondary_tone_levels_[i] = level;
    wheel_row->addWidget(level);
    wheel_row->addStretch();
    column->addLayout(wheel_row);
    secondary_tone_values_[i] = new QLabel(panel);
    secondary_tone_values_[i]->setAlignment(Qt::AlignCenter);
    column->addWidget(secondary_tone_values_[i]);
    wheels->addWidget(panel, 1);
    panel->setVisible(i == 1);

    connect(wheel, &SecondaryWheel::edit_started, this, begin_tone_edit);
    connect(wheel, &SecondaryWheel::edit_finished, this, end_tone_edit);
    connect(wheel, &SecondaryWheel::chroma_changed, this, [this, i, apply_correction](double x, double y) {
      auto next = settings_;
      next.secondary.tones[i].x = x;
      next.secondary.tones[i].y = y;
      apply_correction(next);
    });
    connect(level, &QSlider::sliderPressed, this, begin_tone_edit);
    connect(level, &QSlider::sliderReleased, this, end_tone_edit);
    connect(level, &QSlider::valueChanged, this, [this, i, apply_correction](int value) {
      auto next = settings_;
      next.secondary.tones[i].lightness = value / 100.0;
      apply_correction(next);
    });
  }
  connect(wheel_view, &QComboBox::currentIndexChanged, this, [tone_panels](int index) {
    tone_panels.front()->setVisible(index == 1);
    tone_panels.back()->setVisible(index == 1);
  });
  local_layout->addLayout(wheels);
  auto *local = new QFormLayout();
  local_layout->addLayout(local);
  secondary_lightness_ = number("secondary_lightness", -1, 1, " EV");
  secondary_lightness_->setDecimals(2);
  secondary_lightness_->setSingleStep(0.05);
  local->addRow("Lightness", secondary_lightness_);
  for (size_t i = 0; i < secondary_controls.size(); ++i) {
    const auto &control = secondary_controls[i];
    const auto name = QString("secondary_%1").arg(control.key);
    auto *row = new QHBoxLayout();
    auto *slider = new QSlider(Qt::Horizontal, correction_group);
    slider->setRange(control.minimum * secondary_slider_scale, control.maximum * secondary_slider_scale);
    slider->setSingleStep(secondary_slider_scale);
    slider->setPageStep(secondary_slider_scale * 10);
    slider->setObjectName(name + "_slider");
    slider->setAccessibleName(control.label);
    secondary_sliders_[i] = slider;
    auto *value = number(name, control.minimum, control.maximum, "");
    value->setAccessibleName(control.label);
    secondary_numbers_[i] = value;
    auto *label = new QLabel(control.label, correction_group);
    label->setBuddy(value);
    row->addWidget(slider, 1);
    row->addWidget(value);
    local->addRow(label, row);

    connect(slider, &QSlider::sliderPressed, this, begin_tone_edit);
    connect(slider, &QSlider::sliderReleased, this, end_tone_edit);
    const auto update_control = [this, control, apply_correction](double amount) {
      auto next = settings_;
      next.secondary.*control.value = (amount - control.neutral) / 100.0;
      apply_correction(next);
    };
    connect(slider, &QSlider::valueChanged, this, [update_control](int amount) {
      update_control(double(amount) / secondary_slider_scale);
    });
    connect(value, &QDoubleSpinBox::valueChanged, this, update_control);
  }
  auto *reset_secondary = new QPushButton("Reset HSL Secondary", secondary_controls_);
  secondary_tools->addWidget(reset_secondary, 0, Qt::AlignRight);
  secondary_tools->addStretch();
  tabs->addTab(secondary_tab, "HSL Secondary");

  connect(secondary_enabled_, &QCheckBox::toggled, this, [this](bool enabled) {
    auto next = settings_;
    next.secondary.enabled = enabled;
    apply(next, true);
  });
  connect(secondary_inverted_, &QCheckBox::toggled, this, [this](bool inverted) {
    auto next = settings_;
    next.secondary.inverted = inverted;
    apply(next, true);
  });
  connect(secondary_feather_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
    auto next = settings_;
    next.secondary.feather = value / 100.0;
    apply(next, true);
  });
  connect(secondary_lightness_, &QDoubleSpinBox::valueChanged, this, [this, apply_correction](double value) {
    auto next = settings_;
    next.secondary.lightness = value;
    apply_correction(next);
  });
  connect(secondary_pipette_, &QPushButton::clicked, this, &Editor::set_secondary_sampling);
  connect(show_secondary_mask_, &QCheckBox::toggled, this, [this] { refresh_secondary(); });
  connect(reset_secondary, &QPushButton::clicked, this, [this] {
    auto next = settings_;
    next.secondary = {};
    set_secondary_sampling(false);
    apply(next, true);
  });
  connect(tabs, &QTabWidget::currentChanged, this,
          [this, tabs, secondary_tab, comparison, other_comparison = true, secondary_comparison = false](int) mutable {
    const bool entering_secondary = tabs->currentWidget() == secondary_tab;
    if (entering_secondary != secondary_tab_active_) {
      if (secondary_tab_active_) secondary_comparison = comparison->isChecked();
      else other_comparison = comparison->isChecked();
      secondary_tab_active_ = entering_secondary;
      comparison->setChecked(entering_secondary ? secondary_comparison : other_comparison);
    }
    if (!secondary_tab_active_ && secondary_sampling_) set_secondary_sampling(false);
    refresh_secondary();
  });

  auto *vignette_tab = new QWidget(tabs);
  vignette_tab->setObjectName("vignette_tab");
  auto *vignette_layout = new QVBoxLayout(vignette_tab);
  auto *vignette_form = new QFormLayout();
  vignette_layout->addLayout(vignette_form);
  const std::array<QString, vignette_controls.size()> vignette_help{
    "Negative values darken the edges. Positive values brighten them.",
    "Higher values move the effect farther from the center.",
    "Higher values make the shape more circular.",
    "Higher values soften the transition at the edges.",
  };
  for (size_t i = 0; i < vignette_controls.size(); ++i) {
    const auto &control = vignette_controls[i];
    const auto name = QString("vignette_%1").arg(control.key);
    auto *row = new QHBoxLayout();
    auto *slider = new QSlider(Qt::Horizontal, vignette_tab);
    slider->setObjectName(name + "_slider");
    slider->setRange(control.minimum, 100);
    slider->setAccessibleName(control.label);
    slider->setToolTip(vignette_help[i]);
    vignette_sliders_[i] = slider;
    auto *value = new QSpinBox(vignette_tab);
    value->setObjectName(name);
    value->setRange(control.minimum, 100);
    value->setKeyboardTracking(false);
    value->setAccessibleName(control.label);
    value->setToolTip(vignette_help[i]);
    vignette_numbers_[i] = value;
    auto *label = new QLabel(control.label, vignette_tab);
    label->setBuddy(value);
    row->addWidget(slider, 1);
    row->addWidget(value);
    vignette_form->addRow(label, row);
    connect(slider, &QSlider::sliderPressed, this, [this] {
      history_.begin(settings_);
      update_history_buttons();
    });
    connect(slider, &QSlider::sliderReleased, this, [this] {
      history_.commit(settings_);
      update_history_buttons();
    });
    const auto set_vignette = [this, control](int amount) {
      auto next = settings_;
      next.vignette.*control.value = amount;
      apply(next, !history_.transaction_active());
    };
    connect(slider, &QSlider::valueChanged, this, set_vignette);
    connect(value, &QSpinBox::valueChanged, this, set_vignette);
  }
  auto *reset_vignette = new QPushButton("Reset Vignette", vignette_tab);
  vignette_layout->addWidget(reset_vignette, 0, Qt::AlignRight);
  vignette_layout->addStretch();
  connect(reset_vignette, &QPushButton::clicked, this, [this] {
    auto next = settings_;
    next.vignette = {};
    apply(next, true);
  });
  tabs->addTab(vignette_tab, "Vignette");

  auto *preset_actions = new QHBoxLayout();
  auto *load = new QPushButton("Load Preset...", this);
  auto *save = new QPushButton("Save Preset...", this);
  load->setObjectName("load_preset");
  save->setObjectName("save_preset");
  preset_actions->addWidget(load);
  preset_actions->addWidget(save);
  preset_actions->addStretch();
  root->addLayout(preset_actions);
  connect(load, &QPushButton::clicked, this, &Editor::open_preset);
  connect(save, &QPushButton::clicked, this, &Editor::write_preset);

  auto *footer = new QHBoxLayout();
  undo_ = new QPushButton("Undo", this);
  redo_ = new QPushButton("Redo", this);
  auto *reset = new QPushButton("Reset Basic Correction", this);
  reset->setObjectName("reset_basic");
  const auto undo = [this] {
    StudioSettings previous;
    if (history_.undo(settings_, previous)) apply(previous, false);
  };
  const auto redo = [this] {
    StudioSettings next;
    if (history_.redo(settings_, next)) apply(next, false);
  };
  connect(undo_, &QPushButton::clicked, this, undo);
  connect(redo_, &QPushButton::clicked, this, redo);
  connect(new QShortcut(QKeySequence::Undo, this), &QShortcut::activated, this, undo);
  connect(new QShortcut(QKeySequence::Redo, this), &QShortcut::activated, this, redo);
  connect(reset, &QPushButton::clicked, this, [this] {
    auto next = settings_;
    next.values = {};
    next.input_lut.reset();
    apply(next, true);
  });
  footer->addWidget(undo_);
  footer->addWidget(redo_);
  correction->insertWidget(correction->count() - 1, reset, 0, Qt::AlignRight);
  footer->addStretch();
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  footer->addWidget(buttons);
  root->addLayout(footer);

  select_sample(rgb_curves::NeutralSample::None);
  apply(initial, false);
  auto *timer = new QTimer(this);
  timer->setInterval(33);
  connect(timer, &QTimer::timeout, this, [this, comparison] {
    const auto input = secondary_sampling_ ? PreviewInput::Secondary :
                       secondary_tab_active_ && settings_.secondary.enabled && show_secondary_mask_->isChecked()
                         ? (secondary_mask_view_->currentIndex() == 0 ? PreviewInput::SecondaryColorGray : PreviewInput::SecondaryMask) :
                       hue_sampling_ ? PreviewInput::Hue :
                       curves_tab_active_ && settings_.curves_enabled ? PreviewInput::Rgb : PreviewInput::None;
    auto frame = preview_provider_(comparison->isChecked() || mask_drawing_, input);
    if (frame.image.cacheKey() != last_frame_key_) {
      last_frame_key_ = frame.image.cacheKey();
      preview_->set_frame(std::move(frame));
      frame_age_.start();
    } else if (last_frame_key_ && frame_age_.isValid() && frame_age_.hasExpired(750)) {
      preview_->set_frame({});
      frame_age_.invalidate();
    }
  });
  timer->start();
}

void Editor::set_value(size_t index, double value)
{
  auto next = settings_;
  next.values[index] = value;
  apply(next, !history_.transaction_active());
}

void Editor::apply(const StudioSettings &settings, bool record)
{
  const bool changed = !(settings_ == settings);
  if (record) history_.record(settings_, settings);
  settings_ = settings;
  const QSignalBlocker enabled_blocker(enabled_);
  enabled_->setChecked(settings_.enabled);
  controls_panel_->setEnabled(settings_.enabled);
  const auto &lut = settings_.input_lut;
  const QString name = lut ? QString::fromStdString(lut->name) : QString();
  lut_name_->setText(lut ? QString("%1 (%2 x %2 x %2)").arg(name.isEmpty() ? "Embedded LUT" : name).arg(lut->size) : "None");
  remove_lut_->setEnabled(bool(lut));
  for (size_t i = 0; i < controls.size(); ++i) {
    const QSignalBlocker slide(sliders_[i]);
    const QSignalBlocker number(numbers_[i]);
    sliders_[i]->setValue(slider_position(i, settings_.values[i]));
    numbers_[i]->setValue(settings_.values[i]);
  }
  {
    const QSignalBlocker curves_blocker(curves_enabled_);
    curves_enabled_->setChecked(settings_.curves_enabled);
    curves_panel_->setEnabled(settings_.curves_enabled);
  }
  if (!settings_.curves_enabled && sample_ != rgb_curves::NeutralSample::None)
    select_sample(rgb_curves::NeutralSample::None);
  refresh_curve();
  {
    const QSignalBlocker hue_blocker(hue_enabled_);
    hue_enabled_->setChecked(settings_.hue_enabled);
    hue_controls_->setEnabled(settings_.hue_enabled);
    if (!settings_.hue_enabled && hue_sampling_) set_hue_sampling(false);
  }
  refresh_hue_curve();
  refresh_mask();
  refresh_secondary();
  for (size_t i = 0; i < vignette_controls.size(); ++i) {
    const int amount = settings_.vignette.*vignette_controls[i].value;
    const QSignalBlocker slider(vignette_sliders_[i]);
    const QSignalBlocker number(vignette_numbers_[i]);
    vignette_sliders_[i]->setValue(amount);
    vignette_numbers_[i]->setValue(amount);
  }
  update_history_buttons();
  if (changed) on_change_(settings_);
}

void Editor::refresh_curve()
{
  const auto index = static_cast<size_t>(channel_->currentIndex());
  const std::array colors{QColor(232, 232, 232), QColor(244, 103, 103), QColor(107, 220, 149), QColor(103, 167, 250)};
  const auto &points = curve_points(settings_.curves);
  if (curve_->curve() != points[index]) curve_->set_curve(points[index]);
  curve_->set_color(colors[index]);
  preview_->set_curve_channel(curves_tab_active_ && settings_.curves_enabled ? int(index) : -1, points[0]);
}

void Editor::refresh_hue_curve()
{
  const auto &curve = hue_points(settings_.hue)[static_cast<size_t>(hue_channel_->currentIndex())];
  if (hue_curve_->curve() != curve) hue_curve_->set_curve(curve);
}

void Editor::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Escape && (mask_drawing_ || hue_sampling_ || secondary_sampling_ || sample_ != rgb_curves::NeutralSample::None)) {
    if (mask_drawing_) set_mask_drawing(false);
    else if (hue_sampling_) set_hue_sampling(false);
    else if (secondary_sampling_) set_secondary_sampling(false);
    else select_sample(rgb_curves::NeutralSample::None);
    event->accept();
    return;
  }
  QDialog::keyPressEvent(event);
}

void Editor::refresh_mask()
{
  const auto &mask = settings_.mask;
  const QSignalBlocker enabled(mask_enabled_);
  const QSignalBlocker shape(mask_shape_);
  const QSignalBlocker inverted(mask_inverted_);
  const QSignalBlocker feather(mask_feather_);
  mask_enabled_->setEnabled(mask.has_geometry());
  mask_enabled_->setChecked(mask.enabled);
  mask_shape_->setCurrentIndex(static_cast<int>(mask.shape) - 1);
  mask_inverted_->setChecked(mask.inverted);
  mask_feather_->setValue(mask.feather * 100.0);
  draw_mask_->setText(mask_drawing_ ? "Cancel Drawing" : mask.has_geometry() ? "Redraw Mask" : "Draw Mask");
  finish_polygon_->setVisible(mask_drawing_ && mask.shape == MaskShape::Polygon);
  preview_->set_mask_editor(mask, mask_tab_active_, mask_drawing_);
}

void Editor::refresh_secondary()
{
  const auto &settings = settings_.secondary;
  const QSignalBlocker enabled(secondary_enabled_);
  const QSignalBlocker inverted(secondary_inverted_);
  const QSignalBlocker feather(secondary_feather_);
  const QSignalBlocker lightness(secondary_lightness_);
  secondary_enabled_->setChecked(settings.enabled);
  secondary_inverted_->setChecked(settings.inverted);
  secondary_feather_->setValue(settings.feather * 100.0);
  for (size_t i = 0; i < secondary_controls.size(); ++i) {
    const auto &control = secondary_controls[i];
    const double amount = settings.*control.value * 100.0 + control.neutral;
    const QSignalBlocker slider(secondary_sliders_[i]);
    const QSignalBlocker number(secondary_numbers_[i]);
    secondary_sliders_[i]->setValue(int(std::lround(amount * secondary_slider_scale)));
    secondary_numbers_[i]->setValue(amount);
  }
  secondary_lightness_->setValue(settings.lightness);
  for (size_t i = 0; i < settings.center.size(); ++i) {
    const QSignalBlocker center(secondary_center_[i]);
    const QSignalBlocker width(secondary_width_[i]);
    const double scale = i == 0 ? 360.0 : 100.0;
    const QSignalBlocker channel(secondary_channels_[i]);
    secondary_channels_[i]->setChecked(settings.channels[i]);
    secondary_bands_[i]->setEnabled(settings.channels[i]);
    secondary_bands_[i]->set_range(settings.center[i], settings.width[i], settings.feather, settings.center[0]);
    secondary_center_[i]->setValue(settings.center[i] * scale);
    secondary_width_[i]->setValue(settings.width[i] * scale);
    const auto &tone = settings.tones[i];
    secondary_wheels_[i]->set_chroma(tone.x, tone.y);
    const QSignalBlocker level(secondary_tone_levels_[i]);
    secondary_tone_levels_[i]->setValue(int(std::lround(tone.lightness * 100)));
    secondary_tone_values_[i]->setText(QString::number(tone.lightness, 'f', 2) + " EV");
  }
  secondary_controls_->setEnabled(settings.enabled);
  if (!settings.enabled && secondary_sampling_) set_secondary_sampling(false);
  preview_->show_secondary_mask(secondary_tab_active_ && settings_.secondary.enabled && show_secondary_mask_->isChecked() && !secondary_sampling_);
}

void Editor::set_secondary_sampling(bool enabled)
{
  secondary_sampling_ = enabled;
  secondary_pipette_->setChecked(enabled);
  preview_->set_sampling(enabled ? PreviewInput::Secondary : PreviewInput::None);
  preview_->show_secondary_mask(secondary_tab_active_ && settings_.secondary.enabled && show_secondary_mask_->isChecked() && !enabled);
  secondary_status_->setText(enabled ? "Click a color in the preview. Esc cancels." : "");
}

void Editor::apply_secondary_sample(const std::array<double, 3> &sample)
{
  const auto bounds = std::minmax_element(sample.begin(), sample.end());
  if (*bounds.second - *bounds.first <= 0.02) {
    secondary_status_->setText("Choose a visible area with a distinct color.");
    return;
  }
  const auto color = QColor::fromRgbF(sample[0], sample[1], sample[2]);
  auto next = settings_;
  next.secondary.center = {color.hslHueF(), color.hslSaturationF(), color.lightnessF()};
  next.secondary.width = {1.0 / 6.0, 0.5, 0.5};
  next.secondary.channels = {true, true, true};
  next.secondary.inverted = false;
  set_secondary_sampling(false);
  apply(next, true);
}

void Editor::set_mask_drawing(bool drawing)
{
  mask_drawing_ = drawing;
  mask_status_->setText(!drawing ? QString() : settings_.mask.shape == MaskShape::Polygon
                         ? QString("Click corners in the input preview, then choose Finish Polygon (up to %1 corners).")
                             .arg(max_mask_vertices)
                         : QString("Drag across the input preview to draw the mask."));
  refresh_mask();
}

void Editor::apply_mask_geometry(const std::vector<MaskPoint> &points)
{
  auto next = settings_;
  next.mask.points = points;
  next.mask.enabled = true;
  set_mask_drawing(false);
  apply(next, true);
}

void Editor::select_sample(rgb_curves::NeutralSample sample)
{
  sample_ = sample;
  for (size_t i = 0; i < pipettes_.size(); ++i) {
    pipettes_[i]->setChecked(size_t(sample) == i + 1);
  }
  preview_->set_sampling(sample != rgb_curves::NeutralSample::None ? PreviewInput::Rgb : PreviewInput::None);
  sample_status_->setText(sample == rgb_curves::NeutralSample::None
                             ? "Choose a pipette to neutralize a tonal range."
                             : "Click a neutral area in the preview. Esc cancels.");
}

void Editor::apply_sample(const std::array<double, 3> &sample)
{
  const auto &points = curve_points(settings_.curves);
  auto updated = rgb_curves::neutralize_sample(points, rgb_curves::prepare_curve(points[0]), sample, sample_);
  if (!updated) {
    sample_status_->setText("Choose another area. This sample overlaps a point or falls outside the curve range.");
    return;
  }
  auto next = settings_;
  next.curves = store_curves(std::move(*updated));
  apply(next, true);
  if (channel_->currentIndex() == 0) channel_->setCurrentIndex(1);
  select_sample(rgb_curves::NeutralSample::None);
}

void Editor::set_hue_sampling(bool enabled)
{
  hue_sampling_ = enabled;
  hue_pipette_->setChecked(enabled);
  preview_->set_sampling(enabled ? PreviewInput::Hue : PreviewInput::None);
  hue_sample_status_->setText(enabled ? "Click a color in the preview. Esc cancels." : "");
}

void Editor::apply_hue_sample(const std::array<double, 3> &sample)
{
  const auto bounds = std::minmax_element(sample.begin(), sample.end());
  if (*bounds.second - *bounds.first <= 0.02) {
    hue_sample_status_->setText("Choose an area with a distinct color.");
    return;
  }
  const double hue = QColor::fromRgbF(sample[0], sample[1], sample[2]).hsvHueF();
  const auto index = static_cast<size_t>(hue_channel_->currentIndex());
  auto curves = hue_points(settings_.hue);
  auto &points = curves[index];
  const auto distance = [hue](const auto &point) {
    const double delta = std::abs(point.x - hue);
    return std::min(delta, 1.0 - delta);
  };
  const auto nearest = std::min_element(points.begin(), points.end(), [&](const auto &a, const auto &b) {
    return distance(a) < distance(b);
  });
  double selected = hue;
  if (nearest != points.end() && distance(*nearest) <= 1.0 / 256.0) {
    selected = nearest->x;
  } else {
    const double value = hue_curves::sample_prepared_curve(hue_curves::prepare_curve(points), hue);
    hue_curves::add_neutral_neighbors(points, hue);
    points.push_back({hue, value});
    points = hue_curves::sanitize_curve(std::move(points));
    auto next = settings_;
    next.hue = store_hue(std::move(curves));
    apply(next, true);
  }
  set_hue_sampling(false);
  hue_curve_->set_preview_bin(int(std::lround(selected * 255.0)));
  hue_sample_status_->setText(QString("Sampled %1 degrees. Drag the point to adjust this hue.")
                                .arg(int(std::lround(hue * 360.0)) % 360));
}

void Editor::choose_lut()
{
  const auto path = QFileDialog::getOpenFileName(this, "Choose Input LUT", {}, "3D Cube LUT (*.cube)");
  if (path.isEmpty()) return;
  QFile file(path);
  QString error;
  std::shared_ptr<const CubeLut> lut;
  if (file.open(QIODevice::ReadOnly)) {
    lut = parse_cube(QFileInfo(path).fileName().toStdString(), file.read(max_cube_bytes + 1).toStdString(), error);
  } else {
    error = file.errorString();
  }
  if (!lut) {
    QMessageBox::warning(this, "Could not load Input LUT", error);
    return;
  }

  auto next = settings_;
  next.input_lut = std::move(lut);
  apply(next, true);
}

void Editor::open_preset()
{
  const auto path = QFileDialog::getOpenFileName(this, "Load Color Studio Preset", preset_directory_,
                                                "Color Studio Preset (*.json)");
  if (path.isEmpty()) return;
  QString error;
  const auto preset = load_preset(path, error);
  if (preset) {
    apply(*preset, true);
  } else {
    QMessageBox::warning(this, "Could not load preset", error);
  }
}

void Editor::write_preset()
{
  if (!preset_directory_.isEmpty()) QDir().mkpath(preset_directory_);
  const auto initial = QDir(preset_directory_).filePath("Color Studio.json");
  auto path = QFileDialog::getSaveFileName(this, "Save Color Studio Preset", initial, "Color Studio Preset (*.json)");
  if (path.isEmpty()) return;
  if (!path.endsWith(".json", Qt::CaseInsensitive)) {
    path += ".json";
    if (QFileInfo::exists(path) &&
        QMessageBox::question(this, "Replace Preset?", "A preset with this name already exists. Replace it?",
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
  }
  QString error;
  if (!save_preset(path, settings_, error)) {
    QMessageBox::warning(this, "Could not save preset", error);
  }
}

void Editor::update_history_buttons()
{
  undo_->setEnabled(history_.can_undo());
  redo_->setEnabled(history_.can_redo());
}

} // namespace color_studio
