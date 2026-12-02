#include "editor.hpp"
#include "settings_files.hpp"

#include <QApplication>
#include <QDesktopServices>
#ifdef COLOR_STUDIO_TRIAL
#include <QDateTime>
#include <QMessageBox>
#include <QSettings>
#endif
#include <QJsonDocument>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <obs-module.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <new>
#include <optional>

OBS_DECLARE_MODULE()

namespace {
enum class Pass { Bypass, Identity, SwapRedBlue, Basic };

using namespace color_studio;

struct Settings {
  StudioSettings basic;
  Pass diagnostic = Pass::Bypass;
};

struct Preview {
  std::atomic<uint64_t> request{0};
  std::mutex frame_mutex;
  PreviewFrame frame;
  uint64_t frame_generation = 0;
  uint64_t staged_request = 0;
  gs_texrender_t *target = nullptr;
  gs_stagesurf_t *stage = nullptr;
  QSize size;
};

struct MaskUniforms {
  gs_eparam_t *shape = nullptr;
  gs_eparam_t *count = nullptr;
  gs_eparam_t *bounds = nullptr;
  gs_eparam_t *options = nullptr;
  gs_eparam_t *vertices = nullptr;
};

struct SecondaryUniforms {
  gs_eparam_t *mode = nullptr;
  gs_eparam_t *center = nullptr;
  gs_eparam_t *width = nullptr;
  gs_eparam_t *options = nullptr;
  std::array<gs_eparam_t *, 3> tones{};
  gs_eparam_t *correction = nullptr;
  gs_eparam_t *texel = nullptr;
};

struct Filter {
  obs_source_t *source = nullptr;
  gs_effect_t *effect = nullptr;
  MaskUniforms mask_uniforms;
  SecondaryUniforms secondary_uniforms;
  gs_eparam_t *vignette_options = nullptr;
  gs_eparam_t *vignette_axes = nullptr;
  gs_eparam_t *gain = nullptr;
  gs_eparam_t *lut_image = nullptr;
  gs_eparam_t *lut_size = nullptr;
  gs_eparam_t *lut_minimum = nullptr;
  gs_eparam_t *lut_range = nullptr;
  gs_texture_t *lut_texture = nullptr;
  gs_eparam_t *curve_image = nullptr;
  gs_texture_t *curve_texture = nullptr;
  gs_eparam_t *hue_image = nullptr;
  gs_texture_t *hue_texture = nullptr;
  std::shared_ptr<const HueCurveSet> uploaded_hue;
  std::shared_ptr<const CurveSet> uploaded_curves;
  std::shared_ptr<const CubeLut> uploaded_lut;
  std::array<gs_eparam_t *, controls.size()> parameters{};
  std::mutex settings_mutex;
  Settings settings;
  std::optional<StudioSettings> draft;
  uint64_t preview_generation = 0;
  Preview preview;
};

gs_color_space source_space(Filter *filter)
{
  const gs_color_space spaces[] = {GS_CS_SRGB, GS_CS_SRGB_16F, GS_CS_709_EXTENDED};
  auto *target = obs_filter_get_target(filter->source);
  return target ? obs_source_get_color_space(target, OBS_COUNTOF(spaces), spaces) : GS_CS_SRGB;
}

StudioSettings read_basic(obs_data_t *settings, const std::shared_ptr<const CubeLut> &cached)
{
  StudioSettings basic;
  basic.enabled = obs_data_get_bool(settings, "basic_enabled");
  for (size_t i = 0; i < controls.size(); ++i) {
    const auto &control = controls[i];
    const double value = obs_data_get_double(settings, control.key);
    basic.values[i] = std::isfinite(value) ? std::clamp(value, -control.limit, control.limit) : 0.0;
  }
  const std::string content = obs_data_get_string(settings, "input_lut_cube");
  if (!content.empty()) {
    const std::string name = obs_data_get_string(settings, "input_lut_name");
    if (cached && cached->source == content && cached->name == name) {
      basic.input_lut = cached;
    } else {
      QString error;
      basic.input_lut = parse_cube(name, content, error);
      if (!basic.input_lut) blog(LOG_WARNING, "[color-studio] Invalid saved LUT: %s", qPrintable(error));
    }
  }
  basic.curves_enabled = obs_data_get_bool(settings, "curves_enabled");
  const char *curve_json = obs_data_get_string(settings, "rgb_curves");
  if (*curve_json) {
    CurveSet parsed;
    if (rgb_curves::try_curves_from_json(curve_json, parsed)) {
      basic.curves = store_curves(std::move(parsed));
    }
  }
  basic.hue_enabled = obs_data_get_bool(settings, "hue_enabled");
  const char *hue_json = obs_data_get_string(settings, "hue_curves");
  if (*hue_json) {
    HueCurveSet points;
    if (hue_curves::try_curves_from_json(hue_json, points)) basic.hue = store_hue(std::move(points));
  }
  const char *mask_json = obs_data_get_string(settings, "geometric_mask");
  if (*mask_json) {
    const auto parsed = QJsonDocument::fromJson(QByteArray(mask_json)).object();
    if (const auto mask = mask_from_json(parsed)) basic.mask = *mask;
  }
  const char *secondary_json = obs_data_get_string(settings, "hsl_secondary");
  if (*secondary_json) {
    const auto object = QJsonDocument::fromJson(QByteArray(secondary_json)).object();
    if (const auto secondary = secondary_from_json(object)) basic.secondary = *secondary;
  }
  const char *vignette_json = obs_data_get_string(settings, "vignette");
  if (*vignette_json) {
    const auto object = QJsonDocument::fromJson(QByteArray(vignette_json)).object();
    if (const auto vignette = vignette_from_json(object)) basic.vignette = *vignette;
  }
  return basic;
}

void update(void *data, obs_data_t *settings)
{
  auto *filter = static_cast<Filter *>(data);
  std::shared_ptr<const CubeLut> cached;
  {
    const std::lock_guard lock(filter->settings_mutex);
    cached = filter->settings.basic.input_lut;
  }
  Settings snapshot;
  snapshot.basic = read_basic(settings, cached);
  if (obs_data_get_bool(settings, "force_pass")) {
    snapshot.diagnostic = obs_data_get_bool(settings, "swap_red_blue") ? Pass::SwapRedBlue : Pass::Identity;
  }
  const std::lock_guard lock(filter->settings_mutex);
  filter->settings = snapshot;
}

#ifdef COLOR_STUDIO_TRIAL
constexpr qint64 trial_duration = 7 * 24 * 60 * 60;
constexpr auto trial_start_key = "startedUtc";
constexpr auto trial_shop = "<a href='https://jogu74.itch.io/colorstudio'>Get the full version on itch.io</a>";
enum class TrialState { Ready, Active, Expired, Unavailable };
std::atomic<TrialState> trial_state{TrialState::Ready};
std::atomic<qint64> trial_deadline{0};

void read_trial(bool start)
{
  QSettings record(QSettings::IniFormat, QSettings::UserScope, "Onkel J", "ColorStudio Trial");
  record.setFallbacksEnabled(false);
  record.sync();
  const auto now = QDateTime::currentSecsSinceEpoch();
  if (record.status() != QSettings::NoError) {
    trial_state.store(TrialState::Unavailable);
    return;
  }
  if (!record.contains(trial_start_key)) {
    if (!start) return;
    record.setValue(trial_start_key, now);
    record.sync();
  }

  bool valid = false;
  const auto started = record.value(trial_start_key).toLongLong(&valid);
  if (!valid || started <= 0 || record.status() != QSettings::NoError || started > now) {
    trial_state.store(TrialState::Unavailable);
    return;
  }
  trial_deadline.store(started + trial_duration);
  trial_state.store(now - started < trial_duration ? TrialState::Active : TrialState::Expired);
}

QString trial_status()
{
  QString message;
  switch (trial_state.load()) {
  case TrialState::Ready:
    message = "Your free 7-day trial starts when you first open ColorStudio.";
    break;
  case TrialState::Active: {
    constexpr qint64 hour = 3600;
    constexpr qint64 day = 24 * hour;
    const auto remaining = trial_deadline.load() - QDateTime::currentSecsSinceEpoch();
    if (remaining <= 0)
      message = "Your trial has ended. Grading remains active until you restart OBS.";
    else if (remaining >= day)
      message = remaining == day ? "1 day left in your free trial."
                                 : QString("%1 days left in your free trial.").arg((remaining + day - 1) / day);
    else if (remaining >= hour)
      message = remaining == hour ? "1 hour left in your free trial."
                                  : QString("%1 hours left in your free trial.").arg((remaining + hour - 1) / hour);
    else
      message = "Less than 1 hour left in your free trial.";
    break;
  }
  case TrialState::Expired:
    message = "Your 7-day trial has ended. Install the full version to continue with your saved settings.";
    break;
  case TrialState::Unavailable:
    message = "ColorStudio could not verify the trial. Check your Windows date and time and restart OBS.";
    break;
  }
  return QString("<p style='margin:0'>%1<br>%2</p>").arg(message, trial_shop);
}
#endif

bool open_editor(obs_properties_t *, obs_property_t *, void *data)
{
  auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
  if (!data || !app || QThread::currentThread() != app->thread()) return false;

  auto *filter = static_cast<Filter *>(data);
  const std::unique_ptr<obs_source_t, decltype(&obs_source_release)> source(
    obs_source_get_ref(filter->source), obs_source_release);
  if (!source) return false;
#ifdef COLOR_STUDIO_TRIAL
  if (trial_state.load() == TrialState::Ready) {
    read_trial(true);
    obs_source_update_properties(source.get());
  }
  if (trial_state.load() != TrialState::Active) {
    QMessageBox::information(app->activeWindow(), "ColorStudio Trial", trial_status());
    return false;
  }
#endif
  std::shared_ptr<const CubeLut> cached;
  {
    const std::lock_guard lock(filter->settings_mutex);
    cached = filter->settings.basic.input_lut;
  }
  auto *saved = obs_source_get_settings(source.get());
  const auto initial = read_basic(saved, cached);
  obs_data_release(saved);

  {
    const std::lock_guard lock(filter->settings_mutex);
    if (filter->draft) return false;
    filter->draft = initial;
  }

  auto &preview = filter->preview;
  const auto generation = ++filter->preview_generation;
  char *preset_path = obs_module_config_path("presets");
  const auto preset_directory = QString::fromUtf8(preset_path);
  bfree(preset_path);
  Editor dialog(initial, preset_directory, [filter](const StudioSettings &draft) {
    const std::lock_guard lock(filter->settings_mutex);
    filter->draft = draft;
  }, [&preview, generation](bool comparison, PreviewInput input) {
    preview.request.store((generation << 4) | uint64_t(comparison) | (uint64_t(input) << 1));
    const std::lock_guard lock(preview.frame_mutex);
    return preview.frame_generation == generation ? preview.frame : PreviewFrame();
  }, app->activeWindow());

  const bool save = dialog.exec() == QDialog::Accepted && !(dialog.settings() == initial) &&
                    !obs_source_removed(source.get());
  preview.request.store(0);

  if (save) {
    auto *settings = obs_data_create();
    obs_data_set_bool(settings, "basic_enabled", dialog.settings().enabled);
    for (size_t i = 0; i < controls.size(); ++i) {
      if (dialog.settings().values[i] != initial.values[i]) {
        obs_data_set_double(settings, controls[i].key, dialog.settings().values[i]);
      }
    }
    if (dialog.settings().input_lut != initial.input_lut) {
      const auto &lut = dialog.settings().input_lut;
      obs_data_set_string(settings, "input_lut_cube", lut ? lut->source.c_str() : "");
      obs_data_set_string(settings, "input_lut_name", lut ? lut->name.c_str() : "");
    }
    if (dialog.settings().curves_enabled != initial.curves_enabled) {
      obs_data_set_bool(settings, "curves_enabled", dialog.settings().curves_enabled);
    }
    if (curve_points(dialog.settings().curves) != curve_points(initial.curves)) {
      const auto json = rgb_curves::curves_to_json(curve_points(dialog.settings().curves)).toUtf8();
      obs_data_set_string(settings, "rgb_curves", json.constData());
    }
    if (dialog.settings().hue_enabled != initial.hue_enabled)
      obs_data_set_bool(settings, "hue_enabled", dialog.settings().hue_enabled);
    if (hue_points(dialog.settings().hue) != hue_points(initial.hue)) {
      const auto json = hue_curves::curves_to_json(hue_points(dialog.settings().hue)).toUtf8();
      obs_data_set_string(settings, "hue_curves", json.constData());
    }
    if (!(dialog.settings().mask == initial.mask)) {
      const auto json = QJsonDocument(mask_to_json(dialog.settings().mask)).toJson(QJsonDocument::Compact);
      obs_data_set_string(settings, "geometric_mask", json.constData());
    }
    if (!(dialog.settings().secondary == initial.secondary)) {
      const auto json = QJsonDocument(secondary_to_json(dialog.settings().secondary)).toJson(QJsonDocument::Compact);
      obs_data_set_string(settings, "hsl_secondary", json.constData());
    }
    if (!(dialog.settings().vignette == initial.vignette)) {
      const auto json = QJsonDocument(vignette_to_json(dialog.settings().vignette)).toJson(QJsonDocument::Compact);
      obs_data_set_string(settings, "vignette", json.constData());
    }
    obs_source_update(source.get(), settings);
    obs_data_release(settings);
  }
  {
    const std::lock_guard lock(filter->settings_mutex);
    if (save) filter->settings.basic = dialog.settings();
    filter->draft.reset();
  }
#ifdef COLOR_STUDIO_TRIAL
  obs_source_update_properties(source.get());
#endif
  return save;
}

class BrandingLinkHandler final : public QObject {
  Q_OBJECT

public slots:
  void open(const QUrl &url)
  {
    if (url.host() != QStringLiteral("open")) return;
    const auto uuid = url.path().mid(1).toUtf8();
    if (uuid.isEmpty()) return;
    QTimer::singleShot(0, this, [uuid] {
      const std::unique_ptr<obs_source_t, decltype(&obs_source_release)> source(obs_get_source_by_uuid(uuid.constData()),
                                                                              obs_source_release);
      if (source && !obs_source_removed(source.get()) &&
          std::strcmp(obs_source_get_id(source.get()), "color_studio_filter_v1") == 0)
        open_editor(nullptr, nullptr, obs_obj_get_data(source.get()));
    });
  }
};

constexpr auto branding_scheme = "obs-color-studio-editor";
std::unique_ptr<BrandingLinkHandler> branding_links;

void destroy(void *data)
{
  auto *filter = static_cast<Filter *>(data);
  if (!filter) return;
  obs_enter_graphics();
  gs_effect_destroy(filter->effect);
  gs_texture_destroy(filter->lut_texture);
  gs_texture_destroy(filter->curve_texture);
  gs_texture_destroy(filter->hue_texture);
  gs_texrender_destroy(filter->preview.target);
  gs_stagesurface_destroy(filter->preview.stage);
  obs_leave_graphics();
  delete filter;
}

void *create(obs_data_t *settings, obs_source_t *source)
{
  auto *filter = new (std::nothrow) Filter;
  if (!filter) return nullptr;
  filter->source = source;
  char *path = obs_module_file("identity.effect");
  char *error = nullptr;
  obs_enter_graphics();
  if (path) filter->effect = gs_effect_create_from_file(path, &error);
  if (filter->effect) {
    filter->mask_uniforms = {
      gs_effect_get_param_by_name(filter->effect, "mask_shape"),
      gs_effect_get_param_by_name(filter->effect, "mask_count"),
      gs_effect_get_param_by_name(filter->effect, "mask_bounds"),
      gs_effect_get_param_by_name(filter->effect, "mask_options"),
      gs_effect_get_param_by_name(filter->effect, "mask_vertices")};
    filter->secondary_uniforms = {
      gs_effect_get_param_by_name(filter->effect, "secondary_mode"),
      gs_effect_get_param_by_name(filter->effect, "secondary_center"),
      gs_effect_get_param_by_name(filter->effect, "secondary_width"),
      gs_effect_get_param_by_name(filter->effect, "secondary_options"),
      {gs_effect_get_param_by_name(filter->effect, "secondary_shadows"),
       gs_effect_get_param_by_name(filter->effect, "secondary_midtones"),
       gs_effect_get_param_by_name(filter->effect, "secondary_highlights")},
      gs_effect_get_param_by_name(filter->effect, "secondary_correction"),
      gs_effect_get_param_by_name(filter->effect, "secondary_texel")};
    filter->vignette_options = gs_effect_get_param_by_name(filter->effect, "vignette_options");
    filter->vignette_axes = gs_effect_get_param_by_name(filter->effect, "vignette_axes");
    filter->gain = gs_effect_get_param_by_name(filter->effect, "color_gain");
    filter->curve_image = gs_effect_get_param_by_name(filter->effect, "curve_lut");
    filter->hue_image = gs_effect_get_param_by_name(filter->effect, "hue_lut");
    filter->lut_image = gs_effect_get_param_by_name(filter->effect, "input_lut");
    filter->lut_size = gs_effect_get_param_by_name(filter->effect, "input_lut_size");
    filter->lut_minimum = gs_effect_get_param_by_name(filter->effect, "input_lut_minimum");
    filter->lut_range = gs_effect_get_param_by_name(filter->effect, "input_lut_range");
    for (size_t i = Contrast; i < controls.size(); ++i) {
      filter->parameters[i] = gs_effect_get_param_by_name(filter->effect, controls[i].key);
    }
    const auto &mask = filter->mask_uniforms;
    const auto &secondary = filter->secondary_uniforms;
    if (!secondary.mode || !secondary.center || !secondary.width || !secondary.options ||
        !secondary.correction || !secondary.texel || !filter->vignette_options || !filter->vignette_axes ||
        std::any_of(secondary.tones.begin(), secondary.tones.end(), [](const auto *param) { return !param; }) ||
        !mask.shape || !mask.count || !mask.bounds || !mask.options || !mask.vertices ||
        !filter->gain || !filter->curve_image || !filter->hue_image || !filter->lut_image || !filter->lut_size || !filter->lut_minimum || !filter->lut_range ||
        std::any_of(filter->parameters.begin() + Contrast, filter->parameters.end(),
                                    [](const auto *param) { return param == nullptr; })) {
      gs_effect_destroy(filter->effect);
      filter->effect = nullptr;
    }
  }
  obs_leave_graphics();
  bfree(path);
  if (!filter->effect) blog(LOG_ERROR, "[color-studio] Shader creation failed: %s", error ? error : "missing effect or shader parameter");
  bfree(error);
  if (!filter->effect) {
    destroy(filter);
    return nullptr;
  }
  update(filter, settings);
  return filter;
}

struct RenderGrade {
  decltype(StudioSettings::values) values{};
  vec3 gain{};
  const CubeLut *lut = nullptr;
  bool basic = false;
  bool curves = false;
  bool hue = false;
  const MaskSettings *mask = nullptr;
  const SecondarySettings *secondary = nullptr;
  const VignetteSettings *vignette = nullptr;
  vec2 source_texel{};
  float frame_x = 1.0f;
  float frame_y = 1.0f;
};

void set_mask(const MaskUniforms &uniforms, const RenderGrade &grade, bool masked)
{
  const auto *mask = masked ? grade.mask : nullptr;
  gs_effect_set_int(uniforms.shape, mask ? static_cast<int>(mask->shape) : 0);

  vec4 options{};
  vec4 bounds{};
  std::array<std::array<float, 4>, max_mask_vertices> points{};
  int count = 0;
  if (mask) {
    vec4_set(&options, static_cast<float>(mask->feather), mask->inverted ? 1.0f : 0.0f, grade.frame_x, grade.frame_y);
    if (mask->shape == MaskShape::Polygon) {
      count = static_cast<int>(mask->points.size());
      for (size_t i = 0; i < mask->points.size(); ++i) {
        points[i][0] = static_cast<float>(mask->points[i].x);
        points[i][1] = static_cast<float>(mask->points[i].y);
      }
    } else {
      const auto &a = mask->points[0];
      const auto &b = mask->points[1];
      vec4_set(&bounds, static_cast<float>(std::min(a.x, b.x)), static_cast<float>(std::min(a.y, b.y)),
               static_cast<float>(std::max(a.x, b.x)), static_cast<float>(std::max(a.y, b.y)));
    }
  }
  gs_effect_set_int(uniforms.count, count);
  gs_effect_set_val(uniforms.vertices, points.data(), sizeof(points));
  gs_effect_set_vec4(uniforms.bounds, &bounds);
  gs_effect_set_vec4(uniforms.options, &options);
}

enum class DrawMode { Output, CurveInput, SecondaryMask, SecondaryColorGray };

void set_secondary(const SecondaryUniforms &uniforms, const RenderGrade &grade, DrawMode mode)
{
  const auto *s = mode != DrawMode::CurveInput ? grade.secondary : nullptr;
  const bool preview = mode == DrawMode::SecondaryMask || mode == DrawMode::SecondaryColorGray;
  const int operation = preview ? (mode == DrawMode::SecondaryMask ? 2 : 3) : s && s->enabled &&
                                  s->has_correction() ? 1 : 0;
  gs_effect_set_int(uniforms.mode, operation);
  vec3 center{};
  vec3 width{};
  vec4 options{};
  if (s) {
    vec3_set(&center, float(s->center[0]), float(s->center[1]), float(s->center[2]));
    vec3_set(&width, s->channels[0] ? float(s->width[0]) : 1.0f,
             s->channels[1] ? float(s->width[1]) : 1.0f, s->channels[2] ? float(s->width[2]) : 1.0f);
    // A disabled section displays an empty selection when inspected.
    if (preview && !s->enabled) {
      vec3_set(&width, 1.0f, 1.0f, 1.0f);
    }
    const bool invert = preview && !s->enabled ? true : s->inverted;
    vec4_set(&options, float(s->feather), invert ? 1.0f : 0.0f, float(1.0 + s->saturation),
             float(std::exp2(s->lightness)));
  }
  gs_effect_set_vec3(uniforms.center, &center);
  gs_effect_set_vec3(uniforms.width, &width);
  gs_effect_set_vec4(uniforms.options, &options);
  vec4 correction{};
  if (s && operation == 1) {
    vec4_set(&correction, float(s->temperature * 0.6), float(s->tint * 0.4), float(s->contrast), float(s->sharpen));
  }
  gs_effect_set_vec4(uniforms.correction, &correction);
  gs_effect_set_vec2(uniforms.texel, &grade.source_texel);
  for (size_t i = 0; i < uniforms.tones.size(); ++i) {
    vec3 value{};
    if (s && operation == 1) {
      const auto &tone = s->tones[i];
      vec3_set(&value, float(tone.x), float(tone.y), float(tone.lightness));
    }
    gs_effect_set_vec3(uniforms.tones[i], &value);
  }
}

void draw_grade(Filter *filter, const RenderGrade &grade, const char *technique, uint32_t width, uint32_t height,
                DrawMode mode = DrawMode::Output)
{
  set_mask(filter->mask_uniforms, grade, mode != DrawMode::CurveInput);
  set_secondary(filter->secondary_uniforms, grade, mode);
  vec4 vignette{};
  vec2 axes{};
  vec2_set(&axes, grade.frame_x, grade.frame_y);
  if (mode == DrawMode::Output && grade.vignette) {
    const auto &settings = *grade.vignette;
    vec4_set(&vignette, settings.amount * 0.015f, settings.midpoint * 0.01f,
             settings.roundness * 0.01f, settings.feather * 0.01f);
  }
  gs_effect_set_vec4(filter->vignette_options, &vignette);
  gs_effect_set_vec2(filter->vignette_axes, &axes);
  // Ending an OBS effect technique clears its uniforms, even between tiles of the same preview.
  if (grade.basic) {
    gs_effect_set_vec3(filter->gain, &grade.gain);
    for (size_t i = Contrast; i < grade.values.size(); ++i) {
      gs_effect_set_float(filter->parameters[i], static_cast<float>(grade.values[i] / 100.0));
    }
  }
  if (const auto *lut = grade.lut) {
    struct vec3 minimum;
    struct vec3 range;
    vec3_set(&minimum, lut->minimum[0], lut->minimum[1], lut->minimum[2]);
    vec3_set(&range, lut->maximum[0] - lut->minimum[0], lut->maximum[1] - lut->minimum[1],
             lut->maximum[2] - lut->minimum[2]);
    gs_effect_set_int(filter->lut_size, lut->size);
    gs_effect_set_vec3(filter->lut_minimum, &minimum);
    gs_effect_set_vec3(filter->lut_range, &range);
    gs_effect_set_texture(filter->lut_image, filter->lut_texture);
  }
  if (grade.curves) gs_effect_set_texture(filter->curve_image, filter->curve_texture);
  if (grade.hue) gs_effect_set_texture(filter->hue_image, filter->hue_texture);
  obs_source_process_filter_tech_end(filter->source, filter->effect, width, height, technique);
}

void capture_preview(Filter *filter, uint64_t request, const RenderGrade &grade,
                     const char *technique, const char *before_curves, const char *before_hue,
                     const char *before_secondary)
{
  auto &preview = filter->preview;
  auto *source = obs_filter_get_target(filter->source);
  if (!source) return;
  const auto width = obs_source_get_base_width(source);
  const auto height = obs_source_get_base_height(source);
  if (!width || !height) return;
  const QSize size = QSize(static_cast<int>(width), static_cast<int>(height)).scaled(384, 216, Qt::KeepAspectRatio);
  if (size.isEmpty()) return;
  const bool comparison = (request & 1) != 0;
  const auto input = static_cast<PreviewInput>((request >> 1) & 7);
  const bool curve_input = input != PreviewInput::None;
  const int count = 1 + int(comparison) + int(curve_input);
  const int atlas_width = size.width() * count;
  const QSize atlas_size(atlas_width, size.height());

  if (!preview.target) preview.target = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
  if (!preview.stage || preview.size != atlas_size) {
    gs_stagesurface_destroy(preview.stage);
    preview.stage = gs_stagesurface_create(atlas_width, size.height(), GS_RGBA);
    preview.size = atlas_size;
    preview.staged_request = 0;
  }
  if (!preview.target || !preview.stage) return;

  // Map the previous capture so the live pass does not wait for the texture it just rendered.
  if (preview.staged_request == request) {
    QImage frame(atlas_size, QImage::Format_RGBA8888);
    uint8_t *pixels = nullptr;
    uint32_t stride = 0;
    if (!frame.isNull() && gs_stagesurface_map(preview.stage, &pixels, &stride)) {
      for (int y = 0; y < size.height(); ++y) {
        auto *row = frame.scanLine(y);
        std::memcpy(row, pixels + static_cast<size_t>(y) * stride, static_cast<size_t>(atlas_width) * 4);
        const int display_width = atlas_width - (curve_input ? size.width() : 0);
        for (int x = 0; x < display_width; ++x) row[x * 4 + 3] = 255;
      }
      gs_stagesurface_unmap(preview.stage);
      const std::lock_guard lock(preview.frame_mutex);
      preview.frame = {std::move(frame), comparison, input};
      preview.frame_generation = request >> 4;
    }
  }

  gs_texrender_reset(preview.target);
  if (!gs_texrender_begin_with_color_space(preview.target, atlas_width, size.height(), GS_CS_SRGB)) return;
  vec4 clear{};
  gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
  gs_matrix_push();
  gs_matrix_identity();
  gs_ortho(0, static_cast<float>(atlas_width), 0, static_cast<float>(size.height()), -100, 100);
  gs_blend_state_push();
  gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
  if (comparison) {
    obs_source_process_filter_tech_end(filter->source, filter->effect, size.width(), size.height(), "Draw");
    gs_matrix_translate3f(static_cast<float>(size.width()), 0, 0);
  }
  draw_grade(filter, grade, technique, size.width(), size.height());
  if (curve_input) {
    gs_matrix_translate3f(static_cast<float>(size.width()), 0, 0);
    if (input == PreviewInput::SecondaryMask || input == PreviewInput::SecondaryColorGray) {
      const char *matte = std::strcmp(before_secondary, "Draw") == 0 ? "DrawComposite" : before_secondary;
      draw_grade(filter, grade, matte, size.width(), size.height(),
                 input == PreviewInput::SecondaryMask ? DrawMode::SecondaryMask : DrawMode::SecondaryColorGray);
    } else {
      const char *before = input == PreviewInput::Secondary ? before_secondary :
                           input == PreviewInput::Hue ? before_hue : before_curves;
      draw_grade(filter, grade, before, size.width(), size.height(), DrawMode::CurveInput);
    }
  }
  gs_blend_state_pop();
  gs_matrix_pop();
  gs_texrender_end(preview.target);
  gs_stage_texture(preview.stage, gs_texrender_get_texture(preview.target));
  preview.staged_request = request;
}

bool upload_input_lut(Filter *filter, const std::shared_ptr<const CubeLut> &lut)
{
  if (lut != filter->uploaded_lut) {
    gs_texture_destroy(filter->lut_texture);
    filter->lut_texture = nullptr;
    filter->uploaded_lut = lut;
    if (lut) {
      const uint8_t *pixels = reinterpret_cast<const uint8_t *>(lut->samples.data());
      filter->lut_texture = gs_texture_create(lut->size, lut->size * lut->size, GS_RGBA32F, 1, &pixels, 0);
      if (!filter->lut_texture) blog(LOG_WARNING, "[color-studio] Could not upload the Input LUT.");
    }
  }

  return filter->lut_texture != nullptr;
}

bool upload_curves(Filter *filter, const std::shared_ptr<const CurveSet> &curves)
{
  if (curves != filter->uploaded_curves) {
    const auto &points = *curves;
    const std::array prepared{rgb_curves::prepare_curve(points[1]), rgb_curves::prepare_curve(points[2]),
                              rgb_curves::prepare_curve(points[3]), rgb_curves::prepare_curve(points[0])};
    std::array<std::array<float, 4>, 256> samples{};
    for (size_t i = 0; i < samples.size(); ++i) {
      for (size_t channel = 0; channel < prepared.size(); ++channel) {
        samples[i][channel] = static_cast<float>(rgb_curves::sample_prepared_curve(prepared[channel], double(i) / 255.0));
      }
    }
    const auto *pixels = reinterpret_cast<const uint8_t *>(samples.data());
    if (filter->curve_texture) {
      gs_texture_set_image(filter->curve_texture, pixels, sizeof(samples), false);
    } else {
      filter->curve_texture = gs_texture_create(256, 1, GS_RGBA32F, 1, &pixels, GS_DYNAMIC);
    }
    filter->uploaded_curves = curves;
    if (!filter->curve_texture) blog(LOG_WARNING, "[color-studio] Could not upload the Curves texture.");
  }
  return filter->curve_texture != nullptr;
}

bool upload_hue(Filter *filter, const std::shared_ptr<const HueCurveSet> &curves)
{
  if (filter->uploaded_hue != curves) {
    const auto &points = *curves;
    const std::array prepared{hue_curves::prepare_curve(points[0]), hue_curves::prepare_curve(points[1]),
                              hue_curves::prepare_curve(points[2])};
    std::array<std::array<float, 4>, 257> samples{};
    for (size_t i = 0; i < samples.size(); ++i) {
      for (size_t channel = 0; channel < prepared.size(); ++channel) {
        samples[i][channel] = static_cast<float>(hue_curves::sample_prepared_curve(prepared[channel], double(i) / 256.0));
      }
    }
    const auto *pixels = reinterpret_cast<const uint8_t *>(samples.data());
    if (filter->hue_texture) {
      gs_texture_set_image(filter->hue_texture, pixels, sizeof(samples), false);
    } else {
      filter->hue_texture = gs_texture_create(257, 1, GS_RGBA32F, 1, &pixels, GS_DYNAMIC);
    }
    filter->uploaded_hue = curves;
    if (!filter->hue_texture) blog(LOG_WARNING, "[color-studio] Could not upload the Hue Curves texture.");
  }
  return filter->hue_texture != nullptr;
}

void render(void *data, gs_effect_t *)
{
  auto *filter = static_cast<Filter *>(data);
#ifdef COLOR_STUDIO_TRIAL
  if (trial_state.load() != TrialState::Active) {
    obs_source_skip_video_filter(filter->source);
    return;
  }
#endif
  Settings snapshot;
  {
    const std::lock_guard lock(filter->settings_mutex);
    snapshot = filter->settings;
    if (filter->draft) snapshot.basic = *filter->draft;
  }
  Pass pass = snapshot.diagnostic;
  const auto &settings = snapshot.basic;
  const auto values = settings.enabled ? settings.values : decltype(StudioSettings::values){};
  const auto lut = settings.enabled ? settings.input_lut : nullptr;
  const auto curves = settings.curves_enabled ? settings.curves : nullptr;
  const bool basic_active = lut || std::any_of(values.begin(), values.end(), [](double value) { return value != 0.0; });
  const auto hue = settings.hue_enabled ? settings.hue : nullptr;
  const bool hue_active = hue && std::any_of(hue->begin(), hue->end(), [](const auto &curve) {
    return std::any_of(curve.begin(), curve.end(), [](const auto &point) { return point.y != 0.5; });
  });
  if (pass != Pass::SwapRedBlue && (basic_active || curves || hue_active)) pass = Pass::Basic;
  const bool secondary_active = settings.secondary.enabled &&
                                settings.secondary.has_correction();
  const bool vignette_active = settings.vignette.amount != 0;
  if (pass != Pass::SwapRedBlue && (secondary_active || vignette_active)) pass = Pass::Basic;
  const auto request = filter->preview.request.exchange(0);
  if (pass == Pass::Bypass && !request) {
    obs_source_skip_video_filter(filter->source);
    return;
  }
  const auto space = source_space(filter);
  if (space != GS_CS_SRGB && space != GS_CS_SRGB_16F) {
    if (request) {
      const std::lock_guard lock(filter->preview.frame_mutex);
      filter->preview.frame = {};
      filter->preview.frame_generation = request >> 4;
    }
    obs_source_skip_video_filter(filter->source);
    return;
  }
  if (!obs_source_process_filter_begin_with_color_space(filter->source, gs_get_format_from_space(space),
                                                       space, OBS_NO_DIRECT_RENDERING)) return;
  const char *technique = "Draw";
  const char *before_curves = "Draw";
  const char *before_hue = "Draw";
  const char *before_secondary = "Draw";
  RenderGrade grade;
  grade.secondary = &settings.secondary;
  grade.vignette = vignette_active ? &settings.vignette : nullptr;
  if (pass == Pass::Basic) {
    if (upload_input_lut(filter, lut)) grade.lut = lut.get();
    grade.curves = curves && upload_curves(filter, curves);
    grade.hue = hue_active && upload_hue(filter, hue);
    grade.basic = basic_active || grade.curves;
    grade.values = values;
    before_curves = grade.lut ? "DrawBasicLut" : basic_active ? "DrawBasic" : "Draw";
    technique = grade.curves ? (grade.lut ? "DrawBasicLutCurves" : "DrawBasicCurves") : before_curves;
    before_hue = technique;
    if (grade.hue) {
      constexpr std::array techniques{"DrawHue", "DrawBasicHue", "DrawBasicLutHue",
                                      "DrawBasicCurvesHue", "DrawBasicLutCurvesHue"};
      const size_t index = grade.curves ? (grade.lut ? 4 : 3) : grade.lut ? 2 : basic_active ? 1 : 0;
      technique = techniques[index];
    }
    before_secondary = technique;
    if ((secondary_active || vignette_active) && std::strcmp(technique, "Draw") == 0) technique = "DrawComposite";
    const auto warm = static_cast<float>(values[Temperature] * 0.006);
    const auto magenta = static_cast<float>(values[Tint] * 0.004);
    const auto exposure = static_cast<float>(values[Exposure]);
    vec3_set(&grade.gain, std::exp2(exposure + warm + magenta), std::exp2(exposure - magenta),
             std::exp2(exposure - warm + magenta));
  } else if (pass == Pass::SwapRedBlue) {
    technique = "DrawSwapRedBlue";
  }
  const auto input = static_cast<PreviewInput>((request >> 1) & 7);
  const bool use_mask = settings.mask.enabled && settings.mask.has_geometry() &&
                        (pass == Pass::Basic || input == PreviewInput::SecondaryMask || input == PreviewInput::SecondaryColorGray);
  const bool use_sharpen = secondary_active && settings.secondary.sharpen > 0.0;
  if (use_mask || use_sharpen || vignette_active) {
    if (auto *target = obs_filter_get_target(filter->source)) {
      const auto width = static_cast<float>(obs_source_get_base_width(target));
      const auto height = static_cast<float>(obs_source_get_base_height(target));
      if (width > 0.0f && height > 0.0f) {
        vec2_set(&grade.source_texel, 1.0f / width, 1.0f / height);
        const auto shortest = std::min(width, height);
        grade.frame_x = width / shortest;
        grade.frame_y = height / shortest;
        if (use_mask) grade.mask = &settings.mask;
      }
    }
  }
  // Reuse the filter input OBS has already rendered for this frame.
  if (request) capture_preview(filter, request, grade, technique, before_curves, before_hue, before_secondary);
  if (pass == Pass::Bypass) {
    obs_source_skip_video_filter(filter->source);
    return;
  }
  gs_blend_state_push();
  gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
  draw_grade(filter, grade, technique, 0, 0);
  gs_blend_state_pop();
}
}

MODULE_EXPORT const char *obs_module_description(void)
{
  return "Color Studio: SDR webcam grading for OBS Studio";
}

bool obs_module_load(void)
{
#ifdef COLOR_STUDIO_TRIAL
  read_trial(false);
#endif
  if (auto *app = qobject_cast<QApplication *>(QCoreApplication::instance())) {
    branding_links = std::make_unique<BrandingLinkHandler>();
    branding_links->moveToThread(app->thread());
    QDesktopServices::setUrlHandler(branding_scheme, branding_links.get(), "open");
  }
  obs_source_info info{};
  info.id = "color_studio_filter_v1";
  info.type = OBS_SOURCE_TYPE_FILTER;
  info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB;
  info.get_name = [](void *) { return "ColorStudio " COLOR_STUDIO_VERSION; };
  info.create = create;
  info.destroy = destroy;
  info.update = update;
  info.video_render = render;
  info.video_get_color_space = [](void *data, size_t, const gs_color_space *) { return source_space(static_cast<Filter *>(data)); };
  info.get_defaults = [](obs_data_t *s) {
    obs_data_set_default_bool(s, "force_pass", false);
    obs_data_set_default_bool(s, "basic_enabled", true);
    obs_data_set_default_bool(s, "curves_enabled", true);
    obs_data_set_default_bool(s, "hue_enabled", true);
    for (const auto &control : controls) obs_data_set_default_double(s, control.key, 0.0);
  };
  info.get_properties = [](void *data) {
    auto *props = obs_properties_create();
    QString logo = "<img src=':/color-studio/logo.svg' width='128' height='114' alt='Color Studio by Onkel J'>";
    if (const auto *filter = static_cast<const Filter *>(data); filter && branding_links) {
      QUrl link;
      link.setScheme(branding_scheme);
      link.setHost("open");
      link.setPath(QStringLiteral("/") + QString::fromUtf8(obs_source_get_uuid(filter->source)));
      logo = QString("<a href='%1'>%2</a>").arg(link.toString(QUrl::FullyEncoded), logo);
    }
    const auto header = QString("<p align='center' style='margin:0'>%1</p>").arg(logo).toUtf8();
    obs_properties_add_text(props, "color_studio_branding", header.constData(), OBS_TEXT_INFO);
#ifdef COLOR_STUDIO_TRIAL
    const auto status = trial_status().toUtf8();
    obs_properties_add_text(props, "color_studio_support", status.constData(), OBS_TEXT_INFO);
#else
    obs_properties_add_text(props, "color_studio_support",
      "<p style='margin:0'>Thank you for supporting Color Studio. If you find bugs or have ideas for how to improve "
      "this plugin, leave a comment at <a href='https://jogu74.itch.io/'>https://jogu74.itch.io/</a></p>",
      OBS_TEXT_INFO);
#endif
    obs_properties_add_button(props, "open_editor", "Open Color Studio", open_editor);
    obs_properties_add_bool(props, "force_pass", "Force GPU pass (diagnostic)");
    return props;
  };
  obs_register_source(&info);
  blog(LOG_INFO, "[color-studio] ColorStudio " COLOR_STUDIO_VERSION " loaded");
  return true;
}

void obs_module_unload(void)
{
  if (branding_links) {
    QDesktopServices::unsetUrlHandler(branding_scheme);
    branding_links.reset();
  }
}

#include "plugin.moc"
