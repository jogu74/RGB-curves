#pragma once

#include "basic_settings.hpp"
#include "edit_history.hpp"

#include <QDialog>
#include <QElapsedTimer>
#include <QImage>
#include <functional>

class CurveWidget;
class QKeyEvent;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;

namespace color_studio {
enum class PreviewInput { None, Rgb, Hue, Secondary, SecondaryMask, SecondaryColorGray };

struct PreviewFrame {
  QImage image;
  bool comparison = false;
  PreviewInput input = PreviewInput::None;
};

class PreviewWidget;
class SecondaryBand;
class SecondaryWheel;
class Editor final : public QDialog {
public:
  Editor(const StudioSettings &initial, const QString &preset_directory, std::function<void(const StudioSettings &)> on_change,
         std::function<PreviewFrame(bool, PreviewInput)> preview, QWidget *parent);
  [[nodiscard]] const StudioSettings &settings() const { return settings_; }

protected:
  void keyPressEvent(QKeyEvent *event) override;

private:
  void set_value(size_t index, double value);
  void apply(const StudioSettings &settings, bool record);
  void update_history_buttons();
  void choose_lut();
  void open_preset();
  void write_preset();
  void refresh_curve();
  void refresh_hue_curve();
  void refresh_mask();
  void refresh_secondary();
  void set_secondary_sampling(bool enabled);
  void apply_secondary_sample(const std::array<double, 3> &sample);
  void set_mask_drawing(bool drawing);
  void apply_mask_geometry(const std::vector<MaskPoint> &points);
  void select_sample(rgb_curves::NeutralSample sample);
  void apply_sample(const std::array<double, 3> &sample);
  void set_hue_sampling(bool enabled);
  void apply_hue_sample(const std::array<double, 3> &sample);

  StudioSettings settings_;
  EditHistory<StudioSettings> history_;
  QString preset_directory_;
  std::function<void(const StudioSettings &)> on_change_;
  std::function<PreviewFrame(bool, PreviewInput)> preview_provider_;
  bool curves_tab_active_ = false;
  QElapsedTimer frame_age_;
  qint64 last_frame_key_ = 0;
  PreviewWidget *preview_ = nullptr;
  CurveWidget *curve_ = nullptr;
  CurveWidget *hue_curve_ = nullptr;
  QComboBox *hue_channel_ = nullptr;
  QCheckBox *hue_enabled_ = nullptr;
  QWidget *hue_controls_ = nullptr;
  QPushButton *hue_pipette_ = nullptr;
  QLabel *hue_sample_status_ = nullptr;
  bool hue_sampling_ = false;
  QCheckBox *mask_enabled_ = nullptr;
  QComboBox *mask_shape_ = nullptr;
  QCheckBox *mask_inverted_ = nullptr;
  QDoubleSpinBox *mask_feather_ = nullptr;
  QPushButton *draw_mask_ = nullptr;
  QPushButton *finish_polygon_ = nullptr;
  QLabel *mask_status_ = nullptr;
  bool mask_tab_active_ = false;
  bool mask_drawing_ = false;
  QCheckBox *secondary_enabled_ = nullptr;
  QCheckBox *secondary_inverted_ = nullptr;
  QCheckBox *show_secondary_mask_ = nullptr;
  QComboBox *secondary_mask_view_ = nullptr;
  std::array<SecondaryBand *, 3> secondary_bands_{};
  std::array<QCheckBox *, 3> secondary_channels_{};
  QPushButton *secondary_pipette_ = nullptr;
  QWidget *secondary_controls_ = nullptr;
  QLabel *secondary_status_ = nullptr;
  std::array<QDoubleSpinBox *, 3> secondary_center_{};
  std::array<QDoubleSpinBox *, 3> secondary_width_{};
  QDoubleSpinBox *secondary_feather_ = nullptr;
  std::array<QSlider *, 5> secondary_sliders_{};
  std::array<QDoubleSpinBox *, 5> secondary_numbers_{};
  QDoubleSpinBox *secondary_lightness_ = nullptr;
  std::array<QSlider *, vignette_controls.size()> vignette_sliders_{};
  std::array<QSpinBox *, vignette_controls.size()> vignette_numbers_{};
  std::array<SecondaryWheel *, 3> secondary_wheels_{};
  std::array<QSlider *, 3> secondary_tone_levels_{};
  std::array<QLabel *, 3> secondary_tone_values_{};
  bool secondary_tab_active_ = false;
  bool secondary_sampling_ = false;
  QComboBox *channel_ = nullptr;
  QCheckBox *curves_enabled_ = nullptr;
  QWidget *curves_panel_ = nullptr;
  QLabel *sample_status_ = nullptr;
  std::array<QPushButton *, 3> pipettes_{};
  rgb_curves::NeutralSample sample_ = rgb_curves::NeutralSample::None;
  QCheckBox *enabled_ = nullptr;
  QWidget *controls_panel_ = nullptr;
  QLabel *lut_name_ = nullptr;
  QPushButton *remove_lut_ = nullptr;
  QPushButton *undo_ = nullptr;
  QPushButton *redo_ = nullptr;
  std::array<QSlider *, controls.size()> sliders_{};
  std::array<QDoubleSpinBox *, controls.size()> numbers_{};
};
} // namespace color_studio
