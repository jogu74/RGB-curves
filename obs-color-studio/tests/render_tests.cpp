#include "../src/settings_files.hpp"

#include <obs.h>
#include <util/base.h>
#include <graphics/vec4.h>
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QTabWidget>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDialog>
#include <QDateTime>
#include <QSettings>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSlider>
#include <QSplitter>
#include <QSpinBox>
#include <QTimer>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QTextDocument>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::atomic<int> errors{0};
void log_message(int level, const char *format, va_list args, void *)
{
  if (level <= LOG_ERROR) ++errors;
  if (level <= LOG_INFO) {
    std::vfprintf(stdout, format, args);
    std::fputc('\n', stdout);
  }
}

struct Pattern {
  gs_texture_t *texture = nullptr;
  uint32_t width = 256;
  uint32_t height = 16;
  gs_color_space space = GS_CS_SRGB;
};

void *create_pattern(obs_data_t *settings, obs_source_t *)
{
  auto *p = new (std::nothrow) Pattern;
  if (!p) return nullptr;
  p->width = static_cast<uint32_t>(obs_data_get_int(settings, "width"));
  p->height = static_cast<uint32_t>(obs_data_get_int(settings, "height"));
  p->space = static_cast<gs_color_space>(obs_data_get_int(settings, "space"));
  const bool hue_patches = obs_data_get_bool(settings, "hue_patches");
  std::vector<uint8_t> bytes(static_cast<size_t>(p->width) * p->height * 4);
  for (uint32_t y = 0; y < p->height; ++y) {
    for (uint32_t x = 0; x < p->width; ++x) {
      const auto i = (static_cast<size_t>(y) * p->width + x) * 4;
      if (hue_patches) {
        const bool gray = x < p->width / 2;
        bytes[i] = gray ? 128 : 180;
        bytes[i + 1] = gray ? 128 : 0;
        bytes[i + 2] = gray ? 128 : 0;
        bytes[i + 3] = 255;
        continue;
      }
      const auto ramp = static_cast<uint8_t>((x * 255) / (p->width - 1));
      bytes[i] = ramp;
      bytes[i + 1] = y % 4 == 0 ? ramp : static_cast<uint8_t>(255 - ramp);
      bytes[i + 2] = y % 4 == 0 ? ramp : static_cast<uint8_t>((x * 37) % 256);
      bytes[i + 3] = y < p->height / 2 ? 255 : static_cast<uint8_t>((y % 4) * 85);
    }
  }
  const uint8_t *pixels = bytes.data();
  obs_enter_graphics();
  p->texture = gs_texture_create(p->width, p->height, GS_RGBA, 1, &pixels, 0);
  obs_leave_graphics();
  if (!p->texture) { delete p; return nullptr; }
  return p;
}

void register_pattern()
{
  obs_source_info info{};
  info.id = "color_studio_test_pattern";
  info.type = OBS_SOURCE_TYPE_INPUT;
  info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
  info.get_name = [](void *) { return "Test pattern"; };
  info.create = create_pattern;
  info.destroy = [](void *data) {
    auto *p = static_cast<Pattern *>(data);
    obs_enter_graphics();
    gs_texture_destroy(p->texture);
    obs_leave_graphics();
    delete p;
  };
  info.get_width = [](void *data) { return static_cast<Pattern *>(data)->width; };
  info.get_height = [](void *data) { return static_cast<Pattern *>(data)->height; };
  info.video_get_color_space = [](void *data, size_t, const gs_color_space *) { return static_cast<Pattern *>(data)->space; };
  info.video_render = [](void *data, gs_effect_t *) {
    auto *p = static_cast<Pattern *>(data);
    auto *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    const bool old_srgb = gs_framebuffer_srgb_enabled();
    gs_enable_framebuffer_srgb(true);
    gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), p->texture);
    gs_blend_state_push();
    gs_enable_blending(true);
    gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
    while (gs_effect_loop(effect, "Draw")) gs_draw_sprite(p->texture, 0, p->width, p->height);
    gs_blend_state_pop();
    gs_enable_framebuffer_srgb(old_srgb);
  };
  obs_register_source(&info);
}

struct GraphicsScope {
  GraphicsScope() { obs_enter_graphics(); }
  ~GraphicsScope() { obs_leave_graphics(); }
};
struct Source {
  obs_source_t *ptr;
  ~Source() { obs_source_release(ptr); }
};
struct RenderTarget {
  gs_texrender_t *target = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
  gs_stagesurf_t *stage;
  explicit RenderTarget(uint32_t w, uint32_t h) : stage(gs_stagesurface_create(w, h, GS_RGBA)) {}
  ~RenderTarget() { gs_stagesurface_destroy(stage); gs_texrender_destroy(target); }
};

std::vector<uint8_t> render_source(obs_source_t *source, uint32_t width, uint32_t height)
{
  GraphicsScope graphics;
  RenderTarget output(width, height);
  if (!output.target || !output.stage) throw std::runtime_error("GPU allocation failed");
  if (!gs_texrender_begin_with_color_space(output.target, width, height, GS_CS_SRGB))
    throw std::runtime_error("Render target failed");
  vec4 clear{};
  gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
  gs_projection_push();
  gs_matrix_push();
  gs_matrix_identity();
  gs_ortho(0, static_cast<float>(width), 0, static_cast<float>(height), -100, 100);
  const bool old_linear = gs_set_linear_srgb(true);
  obs_source_video_render(source);
  gs_set_linear_srgb(old_linear);
  gs_matrix_pop();
  gs_projection_pop();
  gs_texrender_end(output.target);
  gs_stage_texture(output.stage, gs_texrender_get_texture(output.target));
  uint8_t *mapped = nullptr;
  uint32_t stride = 0;
  if (!gs_stagesurface_map(output.stage, &mapped, &stride)) throw std::runtime_error("Readback failed");
  std::vector<uint8_t> result(static_cast<size_t>(width) * height * 4);
  for (uint32_t row = 0; row < height; ++row)
    std::memcpy(result.data() + static_cast<size_t>(row) * width * 4, mapped + static_cast<size_t>(row) * stride, width * 4);
  gs_stagesurface_unmap(output.stage);
  return result;
}

std::vector<uint8_t> capture(uint32_t width, uint32_t height, gs_color_space space, int filters, bool force,
                             bool swap_red_blue = false, const char *control = nullptr, double value = 0.0,
                             bool basic_enabled = true, const char *lut = nullptr,
                             const char *curves = nullptr, bool curves_enabled = true,
                             const char *hue = nullptr, bool hue_enabled = true,
                             const char *mask = nullptr, const char *secondary = nullptr,
                             const char *vignette = nullptr)
{
  auto *settings = obs_data_create();
  obs_data_set_int(settings, "width", width);
  obs_data_set_int(settings, "height", height);
  obs_data_set_int(settings, "space", space);
  Source source{obs_source_create_private("color_studio_test_pattern", "fixture", settings)};
  obs_data_release(settings);
  if (!source.ptr) throw std::runtime_error("Source creation failed");
  for (int i = 0; i < filters; ++i) {
    auto *params = obs_data_create();
    obs_data_set_bool(params, "force_pass", force);
    obs_data_set_bool(params, "swap_red_blue", swap_red_blue);
    if (!basic_enabled) obs_data_set_bool(params, "basic_enabled", false);
    if (control) obs_data_set_double(params, control, value);
    if (lut) obs_data_set_string(params, "input_lut_cube", lut);
    if (curves) obs_data_set_string(params, "rgb_curves", curves);
    if (!curves_enabled) obs_data_set_bool(params, "curves_enabled", false);
    if (hue) obs_data_set_string(params, "hue_curves", hue);
    if (!hue_enabled) obs_data_set_bool(params, "hue_enabled", false);
    if (mask) obs_data_set_string(params, "geometric_mask", mask);
    if (secondary) obs_data_set_string(params, "hsl_secondary", secondary);
    if (vignette) obs_data_set_string(params, "vignette", vignette);
    Source filter{obs_source_create_private("color_studio_filter_v1", "identity", params)};
    obs_data_release(params);
    if (!filter.ptr) throw std::runtime_error("Filter creation failed");
    obs_source_filter_add(source.ptr, filter.ptr);
  }

  return render_source(source.ptr, width, height);
}

void compare(const std::vector<uint8_t> &reference, const std::vector<uint8_t> &result, int tolerance, const std::string &name)
{
  int rgb_error = 0, alpha_error = 0;
  size_t worst = 0;
  for (size_t i = 0; i < reference.size(); ++i) {
    const int delta = std::abs(int(reference[i]) - int(result[i]));
    if (i % 4 != 3 && delta > rgb_error) worst = i;
    auto &maximum = i % 4 == 3 ? alpha_error : rgb_error;
    maximum = std::max(maximum, delta);
  }
  std::cout << "CHECK " << name << " rgb_max=" << rgb_error << " alpha_max=" << alpha_error << '\n';
  if (rgb_error > tolerance) std::cout << "Worst byte " << worst << " expected=" << int(reference[worst]) << " actual=" << int(result[worst]) << '\n';
  if (rgb_error > tolerance || alpha_error != 0) throw std::runtime_error("Pixel mismatch: " + name);
}
constexpr const char *swap_cube = R"(TITLE "Swap red and blue"
LUT_3D_SIZE 2
DOMAIN_MIN 0 0 0
DOMAIN_MAX 1 1 1
0 0 0
0 0 1
0 1 0
0 1 1
1 0 0
1 0 1
1 1 0
1 1 1
)";

void verify_files()
{
  using namespace color_studio;
  QString error;
  StudioSettings original;
  original.values[Exposure] = 0.75;
  original.enabled = false;
  original.curves_enabled = false;
  auto points = rgb_curves::default_curves();
  points[2].insert(points[2].begin() + 1, {0.4, 0.6, rgb_curves::NeutralSample::Midtone});
  original.curves = store_curves(points);
  HueCurveSet hue;
  hue[0] = {{0.04, 0.75}, {0.96, 0.55}};
  original.hue = store_hue(hue);
  original.hue_enabled = false;
  original.mask = {true, MaskShape::Ellipse, true, 0.15, {{0.2, 0.3}, {0.8, 0.6}}};
  original.vignette = {-42, 60, 12, 20};
  original.secondary.center = {0.95, 0.6, 0.4};
  original.secondary.width = {0.16, 0.5, 0.7};
  original.secondary.temperature = 0.31;
  original.secondary.tint = -0.28;
  original.secondary.contrast = 0.45;
  original.secondary.sharpen = 0.19;
  original.secondary.saturation = -0.3;
  original.secondary.lightness = 0.25;
  original.secondary.tones[1] = {0.4, -0.3, 0.12};
  original.secondary.inverted = true;
  original.secondary.channels[1] = false;
  original.input_lut = parse_cube("swap.cube", swap_cube, error);
  if (!original.input_lut || original.input_lut->size != 2 || original.input_lut->samples.size() != 8)
    throw std::runtime_error("Cube parsing failed");
  if (parse_cube("invalid", "LUT_3D_SIZE 2\n0 0 0", error) ||
      parse_cube("invalid", "LUT_1D_SIZE 2", error) ||
      parse_cube("invalid", "LUT_3D_SIZE 66", error))
    throw std::runtime_error("Malformed or unsupported Cube was accepted");

  QTemporaryDir directory;
  if (!directory.isValid()) throw std::runtime_error("Temporary preset directory failed");
  const auto path = directory.filePath("camera.json");
  if (!save_preset(path, original, error)) throw std::runtime_error("Preset save failed");
  const auto restored = load_preset(path, error);
  if (!restored || restored->enabled != original.enabled || restored->values != original.values ||
      restored->curves_enabled || curve_points(restored->curves) != points ||
      restored->hue_enabled || hue_points(restored->hue) != hue || !(restored->mask == original.mask) || !(restored->secondary == original.secondary) ||
      !(restored->vignette == original.vignette) || !restored->input_lut ||
      restored->input_lut->name != original.input_lut->name ||
      restored->input_lut->source != original.input_lut->source)
    throw std::runtime_error("Preset did not round-trip controls and the embedded LUT");

  const auto old_path = directory.filePath("version-one.json");
  QFile version_two(path);
  if (!version_two.open(QIODevice::ReadOnly)) throw std::runtime_error("Could not read new preset");
  auto old = QJsonDocument::fromJson(version_two.readAll()).object();
  version_two.close();
  old.remove("vignette");
  old.insert("version", 8);
  const auto v8_path = directory.filePath("version-eight.json");
  QFile v8_file(v8_path);
  if (!v8_file.open(QIODevice::WriteOnly) || v8_file.write(QJsonDocument(old).toJson()) <= 0)
    throw std::runtime_error("Could not create version 8 preset");
  v8_file.close();
  const auto v8 = load_preset(v8_path, error);
  if (!v8 || !(v8->vignette == VignetteSettings{}) || !(v8->secondary == original.secondary))
    throw std::runtime_error("Version 8 preset did not open with a neutral vignette");
  auto old_secondary = old.value("secondary").toObject();
  old_secondary.remove("tones");
  old_secondary.remove("temperature");
  old_secondary.remove("tint");
  old_secondary.remove("contrast");
  old_secondary.remove("sharpen");
  old_secondary.remove("channels");
  old.insert("secondary", old_secondary);
  old.insert("version", 5);
  const auto v5_path = directory.filePath("version-five.json");
  QFile v5_file(v5_path);
  if (!v5_file.open(QIODevice::WriteOnly) || v5_file.write(QJsonDocument(old).toJson()) <= 0)
    throw std::runtime_error("Could not create version 5 preset");
  v5_file.close();
  const auto v5 = load_preset(v5_path, error);
  auto expected_v5 = original.secondary;
  expected_v5.channels = {true, true, true};
  expected_v5.tones = {};
  expected_v5.temperature = expected_v5.tint = expected_v5.contrast = expected_v5.sharpen = 0.0;
  if (!v5 || !(v5->secondary == expected_v5))
    throw std::runtime_error("Version 5 preset did not preserve its color key");

  old.remove("secondary");
  old.insert("version", 4);
  const auto v4_path = directory.filePath("version-four.json");
  QFile v4_file(v4_path);
  if (!v4_file.open(QIODevice::WriteOnly) || v4_file.write(QJsonDocument(old).toJson()) <= 0)
    throw std::runtime_error("Could not create version 4 preset");
  v4_file.close();
  const auto v4 = load_preset(v4_path, error);
  if (!v4 || !(v4->mask == original.mask) || !(v4->secondary == SecondarySettings{}))
    throw std::runtime_error("Version 4 preset did not preserve the geometric mask");

  old.remove("mask");
  old.insert("version", 3);
  const auto hue_only_path = directory.filePath("version-three.json");
  QFile hue_only(hue_only_path);
  if (!hue_only.open(QIODevice::WriteOnly) || hue_only.write(QJsonDocument(old).toJson()) <= 0)
    throw std::runtime_error("Could not create version 3 preset");
  hue_only.close();
  const auto v3 = load_preset(hue_only_path, error);
  if (!v3 || v3->mask.enabled || hue_points(v3->hue) != hue)
    throw std::runtime_error("Version 3 preset did not preserve Hue Curves");
  old.remove("hue_curves");
  old.remove("hue_enabled");
  old.insert("version", 2);
  const auto previous_path = directory.filePath("version-two.json");
  QFile previous_file(previous_path);
  if (!previous_file.open(QIODevice::WriteOnly) || previous_file.write(QJsonDocument(old).toJson()) <= 0)
    throw std::runtime_error("Could not create version 2 preset");
  previous_file.close();
  const auto previous = load_preset(previous_path, error);
  if (!previous || previous->hue || !previous->hue_enabled || curve_points(previous->curves) != points)
    throw std::runtime_error("Version 2 preset did not preserve its RGB curves");
  old.insert("version", 1);
  old.remove("curves");
  old.remove("curves_enabled");
  QFile old_file(old_path);
  if (!old_file.open(QIODevice::WriteOnly) || old_file.write(QJsonDocument(old).toJson()) <= 0)
    throw std::runtime_error("Could not create legacy preset");
  old_file.close();
  const auto legacy = load_preset(old_path, error);
  if (!legacy || legacy->curves || !legacy->curves_enabled || legacy->values != original.values || !legacy->input_lut)
    throw std::runtime_error("Version 1 preset did not migrate to neutral Curves");

  QFile file(path);
  if (!file.open(QIODevice::ReadWrite)) throw std::runtime_error("Could not prepare future preset");
  auto bytes = file.readAll();
  bytes.replace("\"version\": 9", "\"version\": 10");
  if (!file.resize(0) || !file.seek(0) || file.write(bytes) != bytes.size())
    throw std::runtime_error("Could not write future preset");
  file.close();
  if (load_preset(path, error) || save_preset(path, original, error))
    throw std::runtime_error("Unsupported preset version was accepted or overwritten");
  std::cout << "CHECK presets/version, embedded LUT and validation\n";
}

void verify_input_lut(gs_color_space space)
{
  constexpr uint32_t width = 256;
  constexpr uint32_t height = 16;
  const auto original = capture(width, height, space, 0, false);
  auto expected = original;
  if (space != GS_CS_709_EXTENDED) {
    for (size_t i = 0; i < expected.size(); i += 4) {
      std::swap(expected[i], expected[i + 2]);
    }
  }
  const auto label = std::to_string(int(space)) + "/input-lut";
  compare(expected, capture(width, height, space, 1, false, false, nullptr, 0, true, swap_cube), 2, label);
  compare(original, capture(width, height, space, 1, false, false, nullptr, 0, false, swap_cube), 0,
          label + "/disabled");
  if (space == GS_CS_709_EXTENDED) return;

  constexpr const char *flat_cube = R"(LUT_3D_SIZE 2
0.25 0.25 0.25
0.25 0.25 0.25
0.25 0.25 0.25
0.25 0.25 0.25
0.25 0.25 0.25
0.25 0.25 0.25
0.25 0.25 0.25
0.25 0.25 0.25
)";
  const auto flat = capture(width, height, space, 1, false, false, nullptr, 0, true, flat_cube);
  const auto exposed = capture(width, height, space, 1, false, false, "exposure", 1.0, true, flat_cube);
  if (std::abs(int(flat[96 * 4]) - 64) > 2 || exposed[96 * 4] <= flat[96 * 4] + 10)
    throw std::runtime_error("Input LUT must run before Basic Correction");
  std::cout << "CHECK " << label << "/before-exposure\n";
}

void verify_secondary(gs_color_space space)
{
  using namespace color_studio;
  const auto raw = capture(256, 16, space, 0, false);
  const auto grade = [&](const SecondarySettings &settings, const MaskSettings &mask = {}) {
    const auto secondary = QJsonDocument(secondary_to_json(settings)).toJson(QJsonDocument::Compact);
    const auto geometry = QJsonDocument(mask_to_json(mask)).toJson(QJsonDocument::Compact);
    return capture(256, 16, space, 1, false, false, nullptr, 0, true, nullptr, nullptr, true, nullptr, true,
                   geometry.constData(), secondary.constData());
  };
  SecondarySettings selected;
  selected.center = {1.0 / 3.0, 1.0, 0.5};
  selected.width = {0.15, 0.4, 0.2};
  selected.feather = 0;
  const auto label = std::to_string(int(space)) + "/secondary";
  compare(raw, grade(selected), 0, label + "/selection-only");
  selected.saturation = -1.0;
  const auto result = grade(selected);
  if (space == GS_CS_709_EXTENDED) {
    compare(raw, result, 0, label + "/extended-bypass");
    return;
  }
  constexpr size_t green = 256 * 4;
  const auto gray = [](const auto &image, size_t i) {
    return std::abs(int(image[i]) - int(image[i + 1])) <= 1 &&
           std::abs(int(image[i]) - int(image[i + 2])) <= 1;
  };
  if (!gray(result, green) || result[green] < 150)
    throw std::runtime_error("Secondary saturation correction did not affect the green selection");
  constexpr size_t other = (256 + 255) * 4;
  for (size_t i = other; i < other + 4; ++i) {
    if (result[i] != raw[i]) throw std::runtime_error("Secondary correction leaked outside the key");
  }
  auto narrowed = selected;
  narrowed.center[1] = 0.2;
  narrowed.width[1] = 0.2;
  if (grade(narrowed)[green] != raw[green]) throw std::runtime_error("Saturation range did not exclude green");
  narrowed.channels[1] = false;
  if (grade(narrowed)[green] != result[green]) throw std::runtime_error("Disabled saturation range still affected key");
  narrowed = selected;
  narrowed.center[2] = 0.1;
  narrowed.width[2] = 0.3;
  if (grade(narrowed)[green] != raw[green]) throw std::runtime_error("Lightness range did not exclude green");
  narrowed.center[2] = 0.34;
  narrowed.width[2] = 0.3;
  narrowed.feather = 0.05;
  const auto feather = grade(narrowed);
  if (feather[green] <= raw[green] || feather[green] >= result[green])
    throw std::runtime_error("Secondary feather did not soften the lightness cutoff");
  narrowed = selected;
  narrowed.inverted = true;
  const auto inverse = grade(narrowed);
  if (inverse[green] != raw[green] || !gray(inverse, other)) throw std::runtime_error("Secondary invert failed");
  const MaskSettings mask{true, MaskShape::Rectangle, false, 0, {{0.4, 0}, {1, 1}}};
  if (grade(selected, mask)[green] != raw[green]) throw std::runtime_error("Geometric mask did not constrain the key");
  for (size_t i = 3; i < raw.size(); i += 4) {
    if (result[i] != raw[i]) throw std::runtime_error("Secondary correction changed alpha");
  }
  SecondarySettings tonal;
  tonal.tones[0] = {0.4, 0.0, 0.0};
  tonal.tones[1].lightness = 0.5;
  tonal.tones[2].lightness = -0.5;
  const auto wheels = grade(tonal);
  constexpr size_t shadow = 22 * 4;
  constexpr size_t middle = 128 * 4;
  constexpr size_t highlight = 242 * 4;
  if (wheels[shadow] <= wheels[shadow + 1] + 10 || wheels[middle] <= raw[middle] + 10 ||
      wheels[highlight] >= raw[highlight] - 10)
    throw std::runtime_error("Secondary tone controls did not tint shadows, lift midtones and darken highlights");
  for (size_t i = 3; i < raw.size(); i += 4) {
    if (wheels[i] != raw[i]) throw std::runtime_error("Secondary tone controls changed alpha");
  }
  tonal.enabled = false;
  compare(raw, grade(tonal), 0, label + "/disabled-wheels");

  SecondarySettings local;
  local.temperature = 1.0;
  const auto warm = grade(local);
  if (warm[middle] <= raw[middle] + 10 || warm[middle + 2] >= raw[middle + 2] - 10)
    throw std::runtime_error("Secondary Temperature did not warm neutral tones");
  local = {};
  local.tint = 1.0;
  const auto magenta = grade(local);
  if (magenta[middle] <= raw[middle] + 7 || magenta[middle + 1] >= raw[middle + 1] - 7)
    throw std::runtime_error("Secondary Tint did not shift neutral tones toward magenta");
  local = {};
  local.contrast = 0.7;
  const auto contrast = grade(local);
  if (contrast[shadow] >= raw[shadow] - 5 || contrast[highlight] <= raw[highlight] + 5)
    throw std::runtime_error("Secondary Contrast did not separate dark and bright tones");
  local = {};
  local.sharpen = 1.0;
  const auto sharpened = grade(local);
  constexpr size_t edge = (4 * 256 + 64) * 4;
  if (sharpened[edge] >= raw[edge] - 8)
    throw std::runtime_error("Secondary Sharpen did not increase local edge contrast");
  for (size_t i = 3; i < raw.size(); i += 4) {
    if (sharpened[i] != raw[i]) throw std::runtime_error("Secondary Sharpen changed alpha");
  }
  std::cout << "CHECK " << label << "/temperature, tint, contrast and sharpening\n";
  std::cout << "CHECK " << label << "/selection, feather, inversion, correction and alpha\n";
}

void verify_vignette(gs_color_space space)
{
  using namespace color_studio;
  constexpr int width = 96;
  constexpr int height = 64;
  const auto raw = capture(width, height, space, 0, false);
  const auto grade = [&](const VignetteSettings &settings, const MaskSettings &mask = {}) {
    const auto vignette = QJsonDocument(vignette_to_json(settings)).toJson(QJsonDocument::Compact);
    const auto geometry = QJsonDocument(mask_to_json(mask)).toJson(QJsonDocument::Compact);
    return capture(width, height, space, 1, false, false, nullptr, 0, true, nullptr, nullptr, true, nullptr, true,
                   geometry.constData(), nullptr, vignette.constData());
  };
  const auto label = std::to_string(int(space)) + "/vignette";
  const auto dark = grade({-100, 50, 0, 50});
  if (space == GS_CS_709_EXTENDED) {
    compare(raw, dark, 0, label + "/extended-bypass");
    return;
  }
  compare(raw, grade({0, 10, 100, 10}), 0, label + "/neutral-amount");
  const auto at = [](int x, int y) { return size_t(y * width + x) * 4; };
  const size_t center = at(48, 28);
  const size_t edge = at(90, 4);
  const size_t transition = at(80, 28);
  const auto light = grade({100, 50, 0, 50});
  if (dark[edge] >= raw[edge] - 20 || light[edge] <= raw[edge] + 5 ||
      dark[center] != raw[center] || light[center] != raw[center])
    throw std::runtime_error("Vignette should change the edges and keep the center");
  if (grade({-100, 15, 0, 50})[transition] >= dark[transition] - 10 ||
      grade({-100, 50, 100, 50})[transition] >= dark[transition] - 10 ||
      grade({-100, 50, 0, 0})[transition] >= dark[transition] - 10)
    throw std::runtime_error("Vignette midpoint, roundness or feather did not shape the transition");
  const MaskSettings mask{true, MaskShape::Rectangle, false, 0, {{0.25, 0.25}, {0.75, 0.75}}};
  if (grade({-100, 50, 0, 50}, mask)[edge] != raw[edge])
    throw std::runtime_error("Vignette was applied outside the geometric mask");
  for (size_t i = 3; i < raw.size(); i += 4) {
    if (raw[i] != dark[i] || raw[i] != light[i])
      throw std::runtime_error("Vignette changed alpha");
  }
  std::cout << "CHECK " << label << "/amount, shape, mask and alpha\n";
}

void verify_mask(gs_color_space space)
{
  using namespace color_studio;
  const auto original = capture(256, 16, space, 0, false);
  const auto graded = capture(256, 16, space, 1, false, false, "exposure", 1.0);
  const auto render_mask = [&](const MaskSettings &mask) {
    const auto json = QJsonDocument(mask_to_json(mask)).toJson(QJsonDocument::Compact);
    return capture(256, 16, space, 1, false, false, "exposure", 1.0, true, nullptr, nullptr, true, nullptr, true,
                   json.constData());
  };
  const auto index = [](int x, int y) { return size_t(y * 256 + x) * 4; };
  const auto matches = [](const auto &a, const auto &b, size_t at) {
    for (size_t c = 0; c < 4; ++c) if (std::abs(int(a[at + c]) - int(b[at + c])) > 1) return false;
    return true;
  };
  MaskSettings mask{true, MaskShape::Rectangle, false, 0.0, {{0.25, 0.25}, {0.75, 0.75}}};
  const auto label = std::to_string(int(space)) + "/mask";
  const auto rectangle = render_mask(mask);
  if (space == GS_CS_709_EXTENDED) {
    compare(original, rectangle, 0, label + "/extended-bypass");
    return;
  }
  if (!matches(rectangle, graded, index(96, 4)) || !matches(rectangle, original, index(48, 4)))
    throw std::runtime_error("Rectangle mask did not constrain grading");
  mask.inverted = true;
  const auto inverted = render_mask(mask);
  if (!matches(inverted, original, index(96, 4)) || !matches(inverted, graded, index(48, 4)))
    throw std::runtime_error("Mask inversion did not flip the graded region");
  mask.inverted = false;
  mask.feather = 0.5;
  const auto feathered = render_mask(mask);
  const auto boundary = index(96, 4);
  if (feathered[boundary] <= original[boundary] + 3 || feathered[boundary] >= graded[boundary] - 3)
    throw std::runtime_error("Feather did not produce a transition");
  mask.feather = 0.0;
  mask.shape = MaskShape::Ellipse;
  const auto ellipse = render_mask(mask);
  if (!matches(ellipse, graded, index(128, 5)) || !matches(ellipse, original, index(67, 4)))
    throw std::runtime_error("Ellipse did not follow its bounds");
  mask.shape = MaskShape::Polygon;
  mask.points = {{0.25, 0.25}, {0.75, 0.25}, {0.25, 0.75}};
  const auto polygon = render_mask(mask);
  if (!matches(polygon, graded, index(96, 5)) || !matches(polygon, original, index(176, 10)))
    throw std::runtime_error("Polygon did not constrain grading to its interior");
  mask.enabled = false;
  compare(graded, render_mask(mask), 0, label + "/disable");
  for (size_t i = 3; i < original.size(); i += 4) {
    if (polygon[i] != original[i] || feathered[i] != original[i])
      throw std::runtime_error("Mask changed alpha");
  }
  std::cout << "CHECK " << label << "/shapes, feather, invert and alpha\n";
}

void verify_hue(gs_color_space space)
{
  using namespace color_studio;
  const auto base = capture(256, 16, space, 0, false);
  const auto grade = [&](const HueCurveSet &curves, bool enabled = true) {
    const auto json = hue_curves::curves_to_json(curves).toUtf8();
    return capture(256, 16, space, 1, false, false, nullptr, 0, true, nullptr, nullptr, true,
                   json.constData(), enabled);
  };
  HueCurveSet points;
  points[0] = {{0.33, 0.5}};
  const auto label = std::to_string(int(space)) + "/hue";
  compare(base, grade(points), 0, label + "/neutral-anchor");
  points[0] = {{0.33, 0.0}};
  compare(base, grade(points, false), 0, label + "/disabled");
  if (space == GS_CS_709_EXTENDED) {
    compare(base, grade(points), 0, label + "/extended-bypass");
    return;
  }

  constexpr size_t green = 256 * 4;
  const auto sat = grade(points);
  if (sat[green] < 250 || sat[green + 1] < 250 || sat[green + 2] < 250)
    throw std::runtime_error("Hue vs Sat did not desaturate green");
  points = {};
  points[1] = {{0.33, 5.0 / 6.0}};
  const auto hue = grade(points);
  if (hue[green] > 2 || hue[green + 1] < 250 || hue[green + 2] < 250)
    throw std::runtime_error("Hue vs Hue did not shift green towards cyan");
  points = {};
  points[2] = {{0.33, 0.25}};
  const auto luma = grade(points);
  if (luma[green] > 2 || std::abs(int(luma[green + 1]) - 128) > 2 || luma[green + 2] > 2)
    throw std::runtime_error("Hue vs Luma did not darken green");
  for (size_t i = 3; i < base.size(); i += 4) {
    if (sat[i] != base[i] || hue[i] != base[i] || luma[i] != base[i])
      throw std::runtime_error("Hue Curves changed alpha");
  }
  for (size_t x = 0; x < 256; ++x) {
    const size_t i = x * 4;
    if (luma[i] != base[i] || hue[i] != base[i] || sat[i] != base[i])
      throw std::runtime_error("Hue Curves changed neutral gray");
  }

  auto rgb = rgb_curves::default_curves();
  rgb[0] = {{0, 0}, {1, 0}};
  const auto rgb_json = rgb_curves::curves_to_json(rgb).toUtf8();
  const auto hue_json = hue_curves::curves_to_json(points).toUtf8();
  const auto black = capture(256, 16, space, 1, false, false, "exposure", 0.5, true, swap_cube,
                             rgb_json.constData(), true, hue_json.constData());
  if (black[green] != 0 || black[green + 1] != 0 || black[green + 2] != 0 || black[green + 3] != 255)
    throw std::runtime_error("Hue Curves did not compose with Basic Correction, Input LUT and RGB Curves");

  const auto periodic = hue_curves::prepare_curve({{0.85, 0.2}, {0.15, 0.8}});
  if (std::abs(hue_curves::sample_prepared_curve(periodic, 1.0) -
               hue_curves::sample_prepared_curve(periodic, 0.0)) > 1e-9 ||
      std::abs(hue_curves::sample_prepared_curve(periodic, 1.0 - 1e-8) -
               hue_curves::sample_prepared_curve(periodic, 1e-8)) > 1e-6)
    throw std::runtime_error("Hue curve discontinuity at the red boundary");
  std::cout << "CHECK " << label << "/all three curves, pipeline, alpha and red boundary\n";
}

void verify_curves(gs_color_space space)
{
  auto curves = rgb_curves::default_curves();
  curves[1] = {{0, 0.25}, {1, 0.25}};
  const auto json = rgb_curves::curves_to_json(curves).toUtf8();
  const std::string label = std::to_string(int(space)) + "/curves";
  const auto baseline = capture(256, 16, space, 1, false, false, "exposure", 1.0, true, swap_cube);
  const auto result = capture(256, 16, space, 1, false, false, "exposure", 1.0, true, swap_cube, json.constData());
  compare(baseline, capture(256, 16, space, 1, false, false, "exposure", 1.0, true, swap_cube, json.constData(), false),
          0, label + "/section-disabled");
  if (space == GS_CS_709_EXTENDED) {
    compare(baseline, result, 0, label + "/extended-bypass");
    return;
  }
  const size_t sample = (256 + 79) * 4;
  if (std::abs(int(result[sample]) - 64) > 2 || std::abs(int(result[sample + 1]) - int(baseline[sample + 1])) > 2 ||
      std::abs(int(result[sample + 2]) - int(baseline[sample + 2])) > 2)
    throw std::runtime_error("Curves must follow Input LUT and Basic Correction");
  const auto curves_only = capture(256, 16, space, 1, false, false, "exposure", 1.0, false, nullptr, json.constData());
  if (std::abs(int(curves_only[sample]) - 64) > 2 || std::abs(int(curves_only[sample + 1]) - 176) > 2)
    throw std::runtime_error("Curves must remain active when Basic Correction is disabled");
  for (size_t i = 3; i < result.size(); i += 4) {
    if (result[i] != baseline[i]) throw std::runtime_error("Curves changed alpha");
  }
  std::cout << "CHECK " << label << "/after-basic-and-lut, alpha\n";
}

void verify_secondary_editor()
{
  using namespace color_studio;
  constexpr uint32_t width = 256;
  constexpr uint32_t height = 16;
  auto *params = obs_data_create();
  obs_data_set_int(params, "width", width);
  obs_data_set_int(params, "height", height);
  obs_data_set_int(params, "space", GS_CS_SRGB);
  obs_data_set_bool(params, "hue_patches", true);
  Source source{obs_source_create_private("color_studio_test_pattern", "secondary fixture", params)};
  obs_data_release(params);
  Source filter{obs_source_create_private("color_studio_filter_v1", "secondary filter", nullptr)};
  if (!source.ptr || !filter.ptr) throw std::runtime_error("Secondary editor fixtures failed");
  obs_source_filter_add(source.ptr, filter.ptr);
  const auto original = render_source(source.ptr, width, height);
  auto *props = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(props, "open_editor");
  QTimer timer;
  timer.setInterval(120);
  int phase = 0;
  int attempts = 0;
  std::string failure;
  QObject::connect(&timer, &QTimer::timeout, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    try {
      auto *tabs = dialog->findChild<QTabWidget *>("grading_tabs");
      auto *preview = dialog->findChild<QWidget *>("video_preview");
      auto *splitter = dialog->findChild<QSplitter *>("preview_splitter");
      auto *comparison = dialog->findChild<QCheckBox *>("before_after");
      auto *pick = dialog->findChild<QPushButton *>("pick_secondary");
      auto *show_mask = dialog->findChild<QCheckBox *>("show_secondary_mask");
      auto *mask_view = dialog->findChild<QComboBox *>("secondary_mask_view");
      auto *band = dialog->findChild<QWidget *>("secondary_hue_band");
      auto *use_hue = dialog->findChild<QCheckBox *>("secondary_hue_enabled");
      auto *sat = dialog->findChild<QSlider *>("secondary_saturation_slider");
      auto *sat_value = dialog->findChild<QDoubleSpinBox *>("secondary_saturation");
      auto *sharpen = dialog->findChild<QSlider *>("secondary_sharpen_slider");
      auto *wheel_view = dialog->findChild<QComboBox *>("secondary_wheel_view");
      auto *wheel = dialog->findChild<QWidget *>("secondary_wheel_midtones");
      auto *shadow_wheel = dialog->findChild<QWidget *>("secondary_wheel_shadows");
      auto *highlight_wheel = dialog->findChild<QWidget *>("secondary_wheel_highlights");
      auto *level = dialog->findChild<QSlider *>("secondary_level_midtones");
      auto *width_control = dialog->findChild<QDoubleSpinBox *>("secondary_hue_width");
      if (!tabs || !preview || !splitter || !comparison || !pick || !show_mask || !mask_view || !band || !use_hue || !sat || !sat_value || !sharpen || !width_control ||
          !wheel_view || !wheel || !shadow_wheel || !highlight_wheel || !level)
        throw std::runtime_error("Secondary editor controls missing");
      if (phase == 0) {
        dialog->resize(1100, dialog->height());
        const int initial_width = preview->width();
        const int controls_width = tabs->width();
        auto *handle = splitter->handle(1);
        const QPoint origin = handle->mapToGlobal(handle->rect().center());
        const auto send_drag = [&](QEvent::Type type, QPoint global, Qt::MouseButton button, Qt::MouseButtons buttons) {
          QMouseEvent event(type, handle->mapFromGlobal(global), global, button, buttons, Qt::NoModifier);
          QApplication::sendEvent(handle, &event);
        };
        send_drag(QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
        send_drag(QEvent::MouseMove, origin + QPoint(65, 0), Qt::NoButton, Qt::LeftButton);
        send_drag(QEvent::MouseButtonRelease, origin + QPoint(65, 0), Qt::LeftButton, Qt::NoButton);
        if (preview->width() <= initial_width + 30 || tabs->width() >= controls_width - 30)
          throw std::runtime_error("Dragging the panel divider did not resize both panes");
        if (!comparison->isChecked()) throw std::runtime_error("Expected comparison on the Basic Correction tab");
        tabs->setCurrentWidget(tabs->findChild<QWidget *>("hsl_secondary_tab"));
        if (comparison->isChecked()) throw std::runtime_error("HSL Secondary should start with the full graded view");
        tabs->setCurrentIndex(0);
        if (!comparison->isChecked()) throw std::runtime_error("Leaving HSL Secondary lost the other tabs' comparison mode");
        tabs->setCurrentWidget(tabs->findChild<QWidget *>("hsl_secondary_tab"));
        pick->click();
        phase = 1;
      }
      const auto output = render_source(source.ptr, width, height);
      if (++attempts > 18) throw std::runtime_error("Secondary editor preview not ready");
      const QSize video = QSize(384, 24).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
      const QPointF offset((preview->width() - video.width()) / 2.0, (preview->height() - video.height()) / 2.0);
      const QPointF red = offset + QPointF(video.width() * 0.75, video.height() * 0.5);
      if (phase == 1) {
        if (preview->cursor().shape() != Qt::CrossCursor) return;
        QMouseEvent click(QEvent::MouseButtonPress, red, preview->mapToGlobal(red),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(preview, &click);
        if (pick->isChecked() || width_control->value() != 60.0)
          throw std::runtime_error("HSL pipette did not establish a hue interval");
        const auto send = [&](QEvent::Type type, double fraction, Qt::MouseButton button, Qt::MouseButtons buttons) {
          const QPointF position(9.0 + fraction * (band->width() - 18.0), 21.0);
          QMouseEvent event(type, position, band->mapToGlobal(position), button, buttons, Qt::NoModifier);
          QApplication::sendEvent(band, &event);
        };
        send(QEvent::MouseButtonPress, 1.0 / 12.0, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, 0.17, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, 0.21, Qt::LeftButton, Qt::NoButton);
        if (width_control->value() < 100.0) throw std::runtime_error("The Hue band handle could not resize the key");
        for (auto *button : dialog->findChildren<QPushButton *>()) {
          if (button->text() == "Undo") button->click();
        }
        if (width_control->value() != 60.0) throw std::runtime_error("A band drag did not undo as one edit");
        use_hue->setChecked(false);
        if (band->isEnabled()) throw std::runtime_error("Hue band did not disable");
        use_hue->setChecked(true);
        if (width_control->value() != 60.0) throw std::runtime_error("Hue bypass discarded its range");
        show_mask->setChecked(true);
        phase = 2;
        return;
      }

      const auto view = preview->grab().toImage();
      const auto gray = (offset + QPointF(video.width() * 0.25, video.height() * 0.5)).toPoint();
      if (phase == 4) {
        constexpr size_t red_index = 190 * 4;
        const auto pixel = view.pixel(red.toPoint());
        if (std::abs(qRed(pixel) - int(output[red_index])) > 4 ||
            std::abs(qGreen(pixel) - int(output[red_index + 1])) > 4 ||
            std::abs(qBlue(pixel) - int(output[red_index + 2])) > 4 ||
            std::abs(qRed(view.pixel(gray)) - int(original[120 * 4])) > 4) return;
        std::cout << "CHECK secondary/editor-live-correction-preview, drag-to-resize\n";
        dialog->accept();
        return;
      }
      if (phase == 2) {
        if (qRed(view.pixel(gray)) < 120 || qRed(view.pixel(red.toPoint())) < 165 ||
            qGreen(view.pixel(red.toPoint())) > 5) return;
        compare(original, output, 0, "secondary/editor-color-gray-only");
        mask_view->setCurrentIndex(1);
        phase = 3;
        return;
      }
      if (qRed(view.pixel(gray)) > 4 || qGreen(view.pixel(red.toPoint())) < 250) return;
      compare(original, output, 0, "secondary/editor-matte-only");
      const size_t red_index = 190 * 4;
      if (wheel_view->currentIndex() != 0 || shadow_wheel->isVisible() || highlight_wheel->isVisible())
        throw std::runtime_error("The editor should start with one color wheel");
      wheel_view->setCurrentIndex(1);
      if (!shadow_wheel->isVisible() || !highlight_wheel->isVisible() || !wheel->isVisible())
        throw std::runtime_error("Three-wheel mode did not expose all tonal ranges");
      const auto move_wheel = [&](QEvent::Type type, double fraction, Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF position(wheel->width() * 0.5 + std::min(wheel->width(), wheel->height()) * fraction,
                              wheel->height() * 0.5);
        QMouseEvent event(type, position, wheel->mapToGlobal(position), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(wheel, &event);
      };
      move_wheel(QEvent::MouseButtonPress, 0.0, Qt::LeftButton, Qt::LeftButton);
      move_wheel(QEvent::MouseMove, 0.2, Qt::NoButton, Qt::LeftButton);
      move_wheel(QEvent::MouseButtonRelease, 0.4, Qt::LeftButton, Qt::NoButton);
      if (show_mask->isChecked()) throw std::runtime_error("Editing a correction left the matte visible");
      const auto tinted = render_source(source.ptr, width, height);
      if (tinted[red_index] <= original[red_index] + 5 || tinted[120 * 4] != original[120 * 4])
        throw std::runtime_error("The editor wheel did not tint only the key");
      wheel_view->setCurrentIndex(0);
      compare(tinted, render_source(source.ptr, width, height), 0, "secondary/editor-wheel-layout-output");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      compare(original, render_source(source.ptr, width, height), 0, "secondary/editor-wheel-undo");
      level->setValue(50);
      if (render_source(source.ptr, width, height)[red_index] <= original[red_index] + 5)
        throw std::runtime_error("The midtone exposure slider did not brighten the key");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      sharpen->setValue(sharpen->maximum());
      const auto sharpened = render_source(source.ptr, width, height);
      constexpr size_t outside_edge = 127 * 4;
      constexpr size_t inside_edge = 128 * 4;
      if (sharpened[inside_edge] > original[inside_edge] - 3 ||
          sharpened[outside_edge] != original[outside_edge] || sharpened[red_index] != original[red_index])
        throw std::runtime_error("Secondary Sharpen edge/flat samples: " +
                                 std::to_string(original[inside_edge]) + " -> " + std::to_string(sharpened[inside_edge]) +
                                 ", " + std::to_string(original[outside_edge]) + " -> " + std::to_string(sharpened[outside_edge]) +
                                 ", " + std::to_string(original[red_index]) + " -> " + std::to_string(sharpened[red_index]));
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      if (sat_value->value() != 100.0) throw std::runtime_error("Saturation neutral should be 100");
      sat->setValue(sat->minimum());
      if (sat_value->value() != 0.0) throw std::runtime_error("Saturation slider did not update its number");
      const auto adjusted = render_source(source.ptr, width, height);
      if (std::abs(int(adjusted[red_index]) - int(adjusted[red_index + 1])) > 1 ||
          adjusted[red_index + 1] < 40 || adjusted[120 * 4] != original[120 * 4])
        throw std::runtime_error("Editor secondary adjustment did not remain local");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      compare(original, render_source(source.ptr, width, height), 0, "secondary/editor-undo");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Redo") button->click();
      }
      compare(adjusted, render_source(source.ptr, width, height), 0, "secondary/editor-redo");
      phase = 4;
    } catch (const std::exception &error) {
      failure = error.what();
      dialog->reject();
    }
  });
  timer.start();
  const bool accepted = open && obs_property_button_clicked(open, filter.ptr);
  timer.stop();
  obs_properties_destroy(props);
  auto *saved = obs_source_get_settings(filter.ptr);
  const auto json = QJsonDocument::fromJson(QByteArray(obs_data_get_string(saved, "hsl_secondary"))).object();
  obs_data_release(saved);
  const auto secondary = secondary_from_json(json);
  if (!failure.empty() || !accepted || !secondary || secondary->saturation != -1.0)
    throw std::runtime_error(failure.empty() ? "HSL Secondary did not persist" : failure);
}

void verify_vignette_editor()
{
  using namespace color_studio;
  constexpr int width = 96;
  constexpr int height = 64;
  auto *params = obs_data_create();
  obs_data_set_int(params, "width", width);
  obs_data_set_int(params, "height", height);
  obs_data_set_int(params, "space", GS_CS_SRGB);
  obs_data_set_bool(params, "hue_patches", true);
  Source source{obs_source_create_private("color_studio_test_pattern", "vignette fixture", params)};
  obs_data_release(params);
  Source filter{obs_source_create_private("color_studio_filter_v1", "vignette", nullptr)};
  if (!source.ptr || !filter.ptr) throw std::runtime_error("Vignette editor fixtures failed");
  obs_source_filter_add(source.ptr, filter.ptr);
  auto *properties = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(properties, "open_editor");
  const auto original = render_source(source.ptr, width, height);
  QTimer timer;
  timer.setInterval(100);
  int attempts = 0;
  std::string failure;
  QObject::connect(&timer, &QTimer::timeout, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    try {
      auto *tabs = dialog->findChild<QTabWidget *>("grading_tabs");
      auto *page = dialog->findChild<QWidget *>("vignette_tab");
      auto *preview = dialog->findChild<QWidget *>("video_preview");
      auto *comparison = dialog->findChild<QCheckBox *>("before_after");
      auto *slider = dialog->findChild<QSlider *>("vignette_amount_slider");
      auto *number = dialog->findChild<QSpinBox *>("vignette_amount");
      if (!tabs || !page || !preview || !comparison || !slider || !number)
        throw std::runtime_error("Vignette editor controls are missing");
      if (attempts++ == 0) {
        tabs->setCurrentWidget(page);
        comparison->setChecked(false);
        slider->setSliderDown(true);
        slider->setValue(-40);
        slider->setValue(-100);
        slider->setSliderDown(false);
        for (auto *button : dialog->findChildren<QPushButton *>()) {
          if (button->text() == "Undo") button->click();
        }
        if (number->value() != 0) throw std::runtime_error("Vignette drag did not undo as one edit");
        for (auto *button : dialog->findChildren<QPushButton *>()) {
          if (button->text() == "Redo") button->click();
        }
        if (number->value() != -100) throw std::runtime_error("Vignette redo did not restore the amount");
      }
      const auto output = render_source(source.ptr, width, height);
      constexpr int x = 87;
      constexpr int y = 6;
      const size_t index = (y * width + x) * 4;
      if (output[index] >= original[index] - 18) throw std::runtime_error("Vignette did not darken the live output");
      const QSize video = QSize(324, 216).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
      const QPointF offset((preview->width() - video.width()) / 2.0, (preview->height() - video.height()) / 2.0);
      const QPointF sample = offset + QPointF((x + 0.5) * video.width() / width, (y + 0.5) * video.height() / height);
      const auto image = preview->grab().toImage();
      if (std::abs(qRed(image.pixel(sample.toPoint())) - int(output[index])) > 4) {
        if (attempts >= 18) throw std::runtime_error("Vignette preview did not match the live output");
        return;
      }
      dialog->accept();
    } catch (const std::exception &error) {
      failure = error.what();
      dialog->reject();
    }
  });
  timer.start();
  const bool accepted = open && obs_property_button_clicked(open, filter.ptr);
  timer.stop();
  obs_properties_destroy(properties);
  auto *saved = obs_source_get_settings(filter.ptr);
  const auto json = QJsonDocument::fromJson(QByteArray(obs_data_get_string(saved, "vignette"))).object();
  obs_data_release(saved);
  const auto vignette = vignette_from_json(json);
  if (!failure.empty() || !accepted || !vignette || vignette->amount != -100)
    throw std::runtime_error(failure.empty() ? "Vignette settings were not saved" : failure);
  std::cout << "CHECK vignette/editor preview, undo and save\n";
}

void verify_mask_editor()
{
  using namespace color_studio;
  auto *params = obs_data_create();
  obs_data_set_int(params, "width", 256);
  obs_data_set_int(params, "height", 16);
  obs_data_set_int(params, "space", GS_CS_SRGB);
  Source source{obs_source_create_private("color_studio_test_pattern", "mask editor fixture", params)};
  obs_data_release(params);
  params = obs_data_create();
  obs_data_set_double(params, "exposure", 1.0);
  Source filter{obs_source_create_private("color_studio_filter_v1", "mask editor filter", params)};
  obs_data_release(params);
  if (!source.ptr || !filter.ptr) throw std::runtime_error("Mask editor fixtures failed to load");
  obs_source_filter_add(source.ptr, filter.ptr);
  const auto graded = render_source(source.ptr, 256, 16);
  const auto original = capture(256, 16, GS_CS_SRGB, 0, false);

  auto *properties = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(properties, "open_editor");
  QTimer timer;
  bool drawing = false;
  int attempts = 0;
  std::string failure;
  timer.setInterval(120);
  QObject::connect(&timer, &QTimer::timeout, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    try {
      auto *tabs = dialog->findChild<QTabWidget *>("grading_tabs");
      auto *draw = dialog->findChild<QPushButton *>("draw_mask");
      auto *preview = dialog->findChild<QWidget *>("video_preview");
      auto *comparison = dialog->findChild<QCheckBox *>("before_after");
      if (!tabs || !draw || !preview || !comparison)
        throw std::runtime_error("Mask editor controls missing");
      if (!drawing) {
        tabs->setCurrentIndex(3);
        comparison->setChecked(false);
        draw->click();
        drawing = true;
      }
      render_source(source.ptr, 256, 16);
      if (preview->cursor().shape() != Qt::CrossCursor) {
        if (++attempts >= 12) throw std::runtime_error("Mask input preview did not arrive");
        return;
      }
      const QSize video = QSize(384, 24).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
      const QPointF offset((preview->width() - video.width()) / 2.0, (preview->height() - video.height()) / 2.0);
      const auto image = preview->grab().toImage();
      const auto input = qRed(image.pixel(int(offset.x() + video.width() * 0.375), int(offset.y() + 1)));
      if (std::abs(input - int(original[96 * 4])) > 4)
        throw std::runtime_error("Mask drawing did not show the original video");

      const auto send = [&](QEvent::Type type, double x, double y, Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF position = offset + QPointF(x * video.width(), y * video.height());
        QMouseEvent event(type, position, preview->mapToGlobal(position), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(preview, &event);
      };
      send(QEvent::MouseButtonPress, 0.25, 0.25, Qt::LeftButton, Qt::LeftButton);
      send(QEvent::MouseMove, 0.75, 0.75, Qt::NoButton, Qt::LeftButton);
      send(QEvent::MouseButtonRelease, 0.75, 0.75, Qt::LeftButton, Qt::NoButton);
      const auto masked = render_source(source.ptr, 256, 16);
      const MaskSettings expected{true, MaskShape::Rectangle, false, 0.0, {{0.25, 0.25}, {0.75, 0.75}}};
      const auto json = QJsonDocument(mask_to_json(expected)).toJson(QJsonDocument::Compact);
      compare(capture(256, 16, GS_CS_SRGB, 1, false, false, "exposure", 1.0, true, nullptr, nullptr, true,
                      nullptr, true, json.constData()),
              masked, 0, "mask/editor-guide-free-output");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      compare(graded, render_source(source.ptr, 256, 16), 0, "mask/editor-undo");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Redo") button->click();
      }
      compare(masked, render_source(source.ptr, 256, 16), 0, "mask/editor-redo");
      dialog->accept();
    } catch (const std::exception &error) {
      failure = error.what();
      dialog->reject();
    }
  });
  timer.start();
  const bool accepted = open && obs_property_button_clicked(open, filter.ptr);
  timer.stop();
  obs_properties_destroy(properties);
  auto *saved = obs_source_get_settings(filter.ptr);
  const auto object = QJsonDocument::fromJson(QByteArray(obs_data_get_string(saved, "geometric_mask"))).object();
  obs_data_release(saved);
  const auto mask = mask_from_json(object);
  if (!failure.empty() || !accepted || !mask || !mask->enabled || !mask->has_geometry())
    throw std::runtime_error(failure.empty() ? "Mask drawing did not persist" : failure);
}

void verify_hue_editor()
{
  auto *params = obs_data_create();
  obs_data_set_int(params, "width", 256);
  obs_data_set_int(params, "height", 16);
  obs_data_set_int(params, "space", GS_CS_SRGB);
  Source source{obs_source_create_private("color_studio_test_pattern", "hue editor fixture", params)};
  obs_data_release(params);
  Source filter{obs_source_create_private("color_studio_filter_v1", "hue editor filter", nullptr)};
  if (!source.ptr || !filter.ptr) throw std::runtime_error("Hue editor fixtures failed to load");
  obs_source_filter_add(source.ptr, filter.ptr);
  const auto original = render_source(source.ptr, 256, 16);
  auto *properties = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(properties, "open_editor");
  std::string failure;
  QTimer::singleShot(0, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    try {
      auto *tabs = dialog->findChild<QTabWidget *>("grading_tabs");
      auto *curve = dialog->findChild<QWidget *>("hue_curve");
      auto *channel = dialog->findChild<QComboBox *>("hue_channel");
      if (!tabs || !curve || !channel || channel->count() != 3)
        throw std::runtime_error("Hue Curves editor controls missing");
      tabs->setCurrentIndex(2);
      QApplication::processEvents();
      const QPointF position(26.0 + (curve->width() - 52.0) / 3.0, curve->height() - 27.0);
      QMouseEvent press(QEvent::MouseButtonPress, position, curve->mapToGlobal(position),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
      QMouseEvent release(QEvent::MouseButtonRelease, position, curve->mapToGlobal(position),
                          Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
      QApplication::sendEvent(curve, &press);
      QApplication::sendEvent(curve, &release);

      const auto adjusted = render_source(source.ptr, 256, 16);
      constexpr size_t green = 256 * 4;
      if (adjusted[green] <= original[green] + 150)
        throw std::runtime_error("Editing Hue Curves did not grade the green sample");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      compare(original, render_source(source.ptr, 256, 16), 0, "hue/editor-undo");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Redo") button->click();
      }
      compare(adjusted, render_source(source.ptr, 256, 16), 0, "hue/editor-redo");
      dialog->accept();
    } catch (const std::exception &error) {
      failure = error.what();
      dialog->reject();
    }
  });
  const bool accepted = open && obs_property_button_clicked(open, filter.ptr);
  obs_properties_destroy(properties);
  auto *saved = obs_source_get_settings(filter.ptr);
  color_studio::HueCurveSet points;
  const bool parsed = hue_curves::try_curves_from_json(obs_data_get_string(saved, "hue_curves"), points);
  obs_data_release(saved);
  if (!failure.empty() || !accepted || !parsed || points[0].size() != 3)
    throw std::runtime_error(failure.empty() ? "Hue curve edit and anchors did not persist" : failure);
}

void verify_hue_pipette()
{
  using namespace color_studio;
  constexpr uint32_t width = 256, height = 16;
  auto *params = obs_data_create();
  obs_data_set_int(params, "width", width);
  obs_data_set_int(params, "height", height);
  obs_data_set_int(params, "space", GS_CS_SRGB);
  obs_data_set_bool(params, "hue_patches", true);
  Source source{obs_source_create_private("color_studio_test_pattern", "hue pipette source", params)};
  obs_data_release(params);

  params = obs_data_create();
  obs_data_set_string(params, "input_lut_cube", swap_cube);
  auto rgb = rgb_curves::default_curves();
  rgb[2] = {{0.0, 90.0 / 255.0}, {128.0 / 255.0, 128.0 / 255.0}, {1.0, 1.0}};
  const auto rgb_json = rgb_curves::curves_to_json(rgb).toUtf8();
  obs_data_set_string(params, "rgb_curves", rgb_json.constData());
  HueCurveSet hue;
  hue[1] = {{0.4, 5.0 / 6.0}};
  const auto hue_json = hue_curves::curves_to_json(hue).toUtf8();
  obs_data_set_string(params, "hue_curves", hue_json.constData());
  Source filter{obs_source_create_private("color_studio_filter_v1", "hue pipette filter", params)};
  obs_data_release(params);

  if (!source.ptr || !filter.ptr) throw std::runtime_error("Hue pipette fixture failed");
  obs_source_filter_add(source.ptr, filter.ptr);
  const auto original = render_source(source.ptr, width, height);
  auto *props = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(props, "open_editor");
  QTimer timer;
  timer.setInterval(120);
  std::string failure;
  int attempts = 0;
  bool armed = false;
  QObject::connect(&timer, &QTimer::timeout, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    try {
      auto *tabs = dialog->findChild<QTabWidget *>("grading_tabs");
      auto *preview = dialog->findChild<QWidget *>("video_preview");
      auto *channel = dialog->findChild<QComboBox *>("hue_channel");
      auto *pick = dialog->findChild<QPushButton *>("pick_hue");
      if (!tabs || !preview || !channel || !pick) throw std::runtime_error("Hue pipette control missing");
      if (!armed) {
        tabs->setCurrentIndex(2);
        channel->setCurrentIndex(2);
        pick->click();
        armed = true;
      }
      render_source(source.ptr, width, height);
      if (preview->cursor().shape() != Qt::CrossCursor) {
        if (++attempts > 12) throw std::runtime_error("Hue pipette preview did not arrive");
        return;
      }

      const auto video = QSize(384, 24).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
      const auto click = [&](double fraction) {
        const QPointF position((preview->width() - video.width()) / 2.0 + video.width() * fraction,
                               preview->height() / 2.0);
        QMouseEvent event(QEvent::MouseButtonPress, position, preview->mapToGlobal(position),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(preview, &event);
      };
      click(0.25);
      if (!pick->isChecked()) throw std::runtime_error("Hue pipette accepted a gray sample");
      click(0.75);
      if (pick->isChecked()) throw std::runtime_error("Hue pipette did not accept a colored sample");

      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      compare(original, render_source(source.ptr, width, height), 0, "hue/pipette-undo");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Redo") button->click();
      }
      dialog->accept();
    } catch (const std::exception &error) {
      failure = error.what();
      dialog->reject();
    }
  });
  timer.start();
  const bool accepted = open && obs_property_button_clicked(open, filter.ptr);
  timer.stop();
  obs_properties_destroy(props);
  auto *saved = obs_source_get_settings(filter.ptr);
  HueCurveSet points;
  const bool parsed = hue_curves::try_curves_from_json(obs_data_get_string(saved, "hue_curves"), points);
  obs_data_release(saved);
  if (!failure.empty() || !accepted || !parsed || !points[0].empty() || points[1] != hue[1] || points[2].size() != 3 ||
      std::abs(points[2][1].x - 210.0 / 360.0) > 0.008 || points[2][1].y != 0.5)
    throw std::runtime_error(failure.empty() ? "Hue pipette did not sample after RGB Curves and before Hue Curves" : failure);
  compare(original, render_source(source.ptr, width, height), 0, "hue/pipette-neutral-anchor-output");
  std::cout << "CHECK hue/pipette-selected-curve, sampled hue and commit\n";
}

void verify_pipette_editor()
{
  constexpr uint32_t width = 256;
  constexpr uint32_t height = 16;
  auto *params = obs_data_create();
  obs_data_set_int(params, "width", width);
  obs_data_set_int(params, "height", height);
  obs_data_set_int(params, "space", GS_CS_SRGB);
  Source source{obs_source_create_private("color_studio_test_pattern", "pipette fixture", params)};
  obs_data_release(params);
  params = obs_data_create();
  obs_data_set_double(params, "exposure", 1.0);
  auto initial = rgb_curves::default_curves();
  initial[1] = {{0, 0.2}, {1, 0.2}};
  const auto initial_json = rgb_curves::curves_to_json(initial).toUtf8();
  obs_data_set_string(params, "rgb_curves", initial_json.constData());
  Source filter{obs_source_create_private("color_studio_filter_v1", "pipette filter", params)};
  obs_data_release(params);
  if (!source.ptr || !filter.ptr) throw std::runtime_error("Pipette fixtures failed to load");
  obs_source_filter_add(source.ptr, filter.ptr);
  const auto initial_graded = capture(width, height, GS_CS_SRGB, 1, false, false, "exposure", 1.0,
                                      true, nullptr, initial_json.constData());
  const auto before_curves = capture(width, height, GS_CS_SRGB, 1, false, false, "exposure", 1.0);
  const auto raw = capture(width, height, GS_CS_SRGB, 0, false);
  auto *properties = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(properties, "open_editor");

  std::string failure;
  int attempts = 0;
  bool guides_verified = false;
  int checked_drag_frames = 0;
  QPointF dragged_handle;
  std::vector<uint8_t> expected_drag;
  bool armed = false;
  QTimer timer;
  timer.setInterval(120);
  QObject::connect(&timer, &QTimer::timeout, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    try {
      auto *tabs = dialog->findChild<QTabWidget *>("grading_tabs");
      auto *preview = dialog->findChild<QWidget *>("video_preview");
      auto *pipette = dialog->findChild<QPushButton *>("pipette_0");
      if (!tabs || !preview || !pipette) throw std::runtime_error("Curves or pipette controls missing");
      const auto rendered = render_source(source.ptr, width, height);
      const auto send_mouse = [](QWidget *target, QEvent::Type type, const QPointF &pos, Qt::MouseButton button,
                                 Qt::MouseButtons buttons) {
        QMouseEvent event(type, pos, target->mapToGlobal(pos), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(target, &event);
      };
      if (!expected_drag.empty()) {
        if (rendered != expected_drag)
          throw std::runtime_error("Full-size output changed while the curve handle was held");
        const auto video = QSize(384, 24).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
        const QPointF point((preview->width() - video.width()) / 2.0 + video.width() * 0.625,
                            (preview->height() - video.height()) / 2.0 + video.height() * 0.15);
        const auto image = preview->grab().toImage();
        const int preview_red = qRed(image.pixel((point * image.devicePixelRatio()).toPoint()));
        if (++checked_drag_frames < 5) return;
        if (std::abs(preview_red - expected_drag[160 * 4]) > 4)
          throw std::runtime_error("Graded preview did not match the full-size output during the drag");
        auto *curve = dialog->findChild<QWidget *>("rgb_curve");
        send_mouse(curve, QEvent::MouseButtonRelease, dragged_handle, Qt::LeftButton, Qt::NoButton);
        for (auto *button : dialog->findChildren<QPushButton *>()) {
          if (button->text() == "Undo") button->click();
        }
        compare(initial_graded, render_source(source.ptr, width, height), 0, "curves/drag-undo");
        std::cout << "CHECK curves/preview-hover, optional range and stable full-size live drag\n";
        expected_drag.clear();
        guides_verified = true;
      }
      if (!guides_verified) {
        auto *channel = dialog->findChild<QComboBox *>("curve_channel");
        auto *curve = dialog->findChild<QWidget *>("rgb_curve");
        auto *comparison = dialog->findChild<QCheckBox *>("before_after");
        auto *show_range = dialog->findChild<QCheckBox *>("show_tone_range");
        if (!channel || !curve || !comparison || !show_range || show_range->isChecked())
          throw std::runtime_error("Curve guides controls missing or tone range enabled by default");
        tabs->setCurrentIndex(1);
        channel->setCurrentIndex(1);
        comparison->setChecked(false);

        const auto video = QSize(384, 24).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
        const double left = (preview->width() - video.width()) / 2.0;
        const double top = (preview->height() - video.height()) / 2.0;
        const QPointF image_point(left + video.width() * 0.375, top + video.height() * 0.15);
        const QPointF other_point(left + video.width() * 0.8, image_point.y());
        const auto graph_before = curve->grab().toImage();
        send_mouse(preview, QEvent::MouseMove, image_point, Qt::NoButton, Qt::NoButton);
        const bool marker_visible = curve->grab().toImage() != graph_before;
        QEvent leave_preview(QEvent::Leave);
        QApplication::sendEvent(preview, &leave_preview);
        if (!marker_visible) {
          if (++attempts >= 12) throw std::runtime_error("Hovering over the preview did not locate a tone on the curve");
          return;
        }

        const auto bright = preview->grab().toImage();
        const QRectF plot(26, 26, curve->width() - 52, curve->height() - 52);
        const QPointF tone(plot.left() + plot.width() * before_curves[96 * 4] / 255.0, plot.center().y());
        send_mouse(curve, QEvent::MouseMove, tone, Qt::NoButton, Qt::NoButton);
        if (preview->grab().toImage() != bright)
          throw std::runtime_error("Graph hover changed the preview with tone range disabled");
        show_range->setChecked(true);
        const auto masked = preview->grab().toImage();
        const auto red_at = [&](const QImage &image, const QPointF &point) {
          return qRed(image.pixel((point * image.devicePixelRatio()).toPoint()));
        };
        if (std::abs(red_at(masked, image_point) - red_at(bright, image_point)) > 3 ||
            red_at(masked, other_point) >= red_at(bright, other_point) - 12)
          throw std::runtime_error("Graph hover did not isolate the matching image area");
        show_range->setChecked(false);
        if (preview->grab().toImage() != bright)
          throw std::runtime_error("Disabling tone range did not restore the preview");
        comparison->setChecked(true);

        const QPointF handle(plot.right(), plot.bottom() - plot.height() * 0.2);
        send_mouse(curve, QEvent::MouseButtonPress, handle, Qt::LeftButton, Qt::LeftButton);
        const QPointF moved(handle.x(), plot.bottom() - plot.height() * 0.8);
        send_mouse(curve, QEvent::MouseMove, moved, Qt::NoButton, Qt::LeftButton);
        const auto graph_during = curve->grab().toImage();
        const auto trace_area = QRectF(plot.left() + plot.width() * 0.2 - 3, plot.top() + plot.height() * 0.25,
                                      6, plot.height() * 0.3);
        const auto dpr = graph_before.devicePixelRatio();
        const auto trace_pixels = QRectF(trace_area.topLeft() * dpr, trace_area.size() * dpr).toAlignedRect();
        if (graph_during.copy(trace_pixels) == graph_before.copy(trace_pixels))
          throw std::runtime_error("Output histogram remained unchanged during a drag");
        auto edited = initial;
        edited[1].back().y = 0.8;
        const auto edited_json = rgb_curves::curves_to_json(edited).toUtf8();
        expected_drag = capture(width, height, GS_CS_SRGB, 1, false, false, "exposure", 1.0,
                                true, nullptr, edited_json.constData());
        dragged_handle = moved;
        attempts = 0;
        return;
      }
      if (!armed) {
        pipette->click();
        armed = true;
      }
      if (preview->cursor().shape() != Qt::CrossCursor) {
        if (++attempts >= 12) throw std::runtime_error("Pipette preview did not arrive");
        return;
      }
      const auto video = QSize(384, 24).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
      const auto x = (preview->width() - video.width()) / 2.0 + video.width() * 0.375;
      const auto y = (preview->height() - video.height()) / 2.0 + video.height() * 0.15;
      const QPointF position(x, y);
      QMouseEvent click(QEvent::MouseButtonPress, position, preview->mapToGlobal(position),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
      QApplication::sendEvent(preview, &click);
      if (pipette->isChecked()) throw std::runtime_error("Click did not apply a pipette sample");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Undo") button->click();
      }
      compare(initial_graded, render_source(source.ptr, width, height), 0, "curves/pipette-undo");
      for (auto *button : dialog->findChildren<QPushButton *>()) {
        if (button->text() == "Redo") button->click();
      }
      dialog->accept();
    } catch (const std::exception &error) {
      failure = error.what();
      dialog->reject();
    }
  });
  timer.start();
  const bool accepted = open && obs_property_button_clicked(open, filter.ptr);
  timer.stop();
  obs_properties_destroy(properties);
  auto *saved = obs_source_get_settings(filter.ptr);
  color_studio::CurveSet points;
  const bool parsed = rgb_curves::try_curves_from_json(obs_data_get_string(saved, "rgb_curves"), points);
  obs_data_release(saved);
  if (!failure.empty() || !accepted || !parsed) throw std::runtime_error(failure.empty() ? "Pipette did not save" : failure);
  for (size_t channel = 1; channel < points.size(); ++channel) {
    if (points[channel].size() != 3 || points[channel][1].sample != rgb_curves::NeutralSample::Shadow ||
        points[channel][1].y != points[1][1].y) throw std::runtime_error("Pipette did not add three neutralizing points");
  }
  const double sampled_red = points[1][1].x * 255.0;
  if (std::abs(sampled_red - before_curves[96 * 4]) > 5 || std::abs(sampled_red - raw[96 * 4]) < 8 ||
      std::abs(sampled_red - initial_graded[96 * 4]) < 8)
    throw std::runtime_error("Pipette must sample after Basic Correction and before the existing curves");
  std::cout << "CHECK curves/pipette-sampled-before-curves, tags and commit\n";
}

void verify_editor(gs_color_space space)
{
  constexpr uint32_t width = 256;
  constexpr uint32_t height = 16;
  auto *params = obs_data_create();
  obs_data_set_int(params, "width", width);
  obs_data_set_int(params, "height", height);
  obs_data_set_int(params, "space", space);
  Source source{obs_source_create_private("color_studio_test_pattern", "editor fixture", params)};
  obs_data_release(params);
  Source filter{obs_source_create_private("color_studio_filter_v1", "editor filter", nullptr)};
  if (!source.ptr || !filter.ptr) throw std::runtime_error("Editor fixtures failed to load");
  obs_source_filter_add(source.ptr, filter.ptr);
  const auto original = render_source(source.ptr, width, height);
  const auto expected = capture(width, height, space, 1, false, false, "exposure", 1.0);
  const auto label = std::to_string(int(space)) + "/editor";
  const auto saved_exposure = [&] {
    auto *settings = obs_source_get_settings(filter.ptr);
    const double result = obs_data_get_double(settings, "exposure");
    obs_data_release(settings);
    return result;
  };

  auto *properties = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(properties, "open_editor");
  if (!open) {
    obs_properties_destroy(properties);
    throw std::runtime_error("Editor button is missing");
  }
  QTemporaryDir presets;
  if (!presets.isValid()) {
    obs_properties_destroy(properties);
    throw std::runtime_error("Could not create temporary presets folder");
  }
  const auto preset_path = presets.filePath("test-camera.json");
  QString preset_error;
  color_studio::StudioSettings preset;
  preset.values[color_studio::Exposure] = 0.4;
  preset.input_lut = color_studio::parse_cube("swap.cube", swap_cube, preset_error);
  if (!preset.input_lut || !color_studio::save_preset(preset_path, preset, preset_error)) {
    obs_properties_destroy(properties);
    throw std::runtime_error("Could not prepare editor preset fixture");
  }

  std::string failure;
  QTimer timer;
  int attempts = 0;
  bool changed = false;
  bool preview_shown = false;
  timer.setInterval(120);
  QObject::connect(&timer, &QTimer::timeout, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    try {
      if (!changed) {
        auto *number = dialog->findChild<QDoubleSpinBox *>("exposure");
        auto *slider = dialog->findChild<QSlider *>("exposure_slider");
        if (!number || !slider) throw std::runtime_error("Editor exposure controls are missing");
        slider->setSliderDown(true);
        slider->setValue(10);
        slider->setValue(20);
        slider->setSliderDown(false);
        for (auto *button : dialog->findChildren<QPushButton *>()) {
          if (button->text() == "Undo") button->click();
        }
        if (number->value() != 0.0) throw std::runtime_error("Drag did not undo as one step");
        for (auto *button : dialog->findChildren<QPushButton *>()) {
          if (button->text() == "Redo") button->click();
        }
        if (number->value() != 1.0 || saved_exposure() != 0.0)
          throw std::runtime_error("Redo failed or draft was written to scene settings");
        changed = true;
      }
      const auto graded = render_source(source.ptr, width, height);
      if (graded[96 * 4] <= original[96 * 4]) throw std::runtime_error("Editor draft did not grade the output");
      auto *preview = dialog->findChild<QWidget *>("video_preview");
      auto *comparison = dialog->findChild<QCheckBox *>("before_after");
      if (!preview || !comparison || !comparison->isChecked())
        throw std::runtime_error("Before/After is missing from the editor");
      const QSize video = QSize(384, 24).scaled(preview->size() - QSize(2, 2), Qt::KeepAspectRatio);
      const QPoint offset((preview->width() - video.width()) / 2, (preview->height() - video.height()) / 2);
      const auto sample = [&](const QImage &image, int source_x) {
        return qRed(image.pixel(offset.x() + video.width() * source_x / 256, offset.y() + 1));
      };
      const auto near = [](int a, int b) { return std::abs(a - b) <= 4; };
      auto image = preview->grab().toImage();
      preview_shown = near(sample(image, 96), original[96 * 4]) && near(sample(image, 160), expected[160 * 4]);
      if (preview_shown) {
        const auto send_mouse = [&](QEvent::Type type, double fraction, Qt::MouseButton button,
                                    Qt::MouseButtons buttons) {
          const QPointF position(offset.x() + video.width() * fraction, offset.y() + video.height() / 2.0);
          QMouseEvent event(type, position, preview->mapToGlobal(position), button, buttons, Qt::NoModifier);
          QApplication::sendEvent(preview, &event);
        };
        send_mouse(QEvent::MouseButtonPress, 0.5, Qt::LeftButton, Qt::LeftButton);
        send_mouse(QEvent::MouseMove, 0.25, Qt::NoButton, Qt::LeftButton);
        send_mouse(QEvent::MouseButtonRelease, 0.25, Qt::LeftButton, Qt::NoButton);
        image = preview->grab().toImage();
        if (!near(sample(image, 96), expected[96 * 4]) || !near(sample(image, 32), original[32 * 4]))
          throw std::runtime_error("Dragging did not move the Before/After boundary");
        comparison->setChecked(false);
        image = preview->grab().toImage();
        if (!near(sample(image, 32), expected[32 * 4]))
          throw std::runtime_error("Turning off Before/After did not show the graded image");
      }
      if (preview_shown) {
        compare(expected, graded, 0, label + "/program-output-with-before-after");
        timer.stop();
        auto *load = dialog->findChild<QPushButton *>("load_preset");
        auto *number = dialog->findChild<QDoubleSpinBox *>("exposure");
        auto *lut_label = dialog->findChild<QLabel *>("input_lut_name");
        if (!load || !number || !lut_label) throw std::runtime_error("Preset controls are missing");
        QTimer file_timer;
        int file_attempts = 0;
        file_timer.setInterval(80);
        QObject::connect(&file_timer, &QTimer::timeout, [&] {
          auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget());
          if (!modal || modal == dialog) return;
          if (++file_attempts > 12) {
            modal->reject();
            return;
          }
          auto *picker = qobject_cast<QFileDialog *>(modal);
          if (picker) {
            auto *file_name = picker->findChild<QLineEdit *>("fileNameEdit");
            if (file_name) file_name->setText(QDir::toNativeSeparators(preset_path));
            QMetaObject::invokeMethod(picker, "accept");
          }
        });
        file_timer.start();
        load->click();
        file_timer.stop();
        if (number->value() != 0.4 || !lut_label->text().startsWith("swap.cube"))
          throw std::runtime_error("Preset did not restore both exposure and input LUT");
        for (auto *button : dialog->findChildren<QPushButton *>()) {
          if (button->text() == "Undo") button->click();
        }
        if (number->value() != 1.0 || lut_label->text() != "None")
          throw std::runtime_error("Undo did not restore the entire preset in one edit");
        std::cout << "CHECK " << label << "/preset-undo\n";
        dialog->reject();
      } else if (++attempts >= 12) {
        throw std::runtime_error("Editor did not show a graded preview");
      }
    } catch (const std::exception &error) {
      failure = error.what();
      dialog->reject();
    }
  });
  timer.start();
  const bool cancelled = !obs_property_button_clicked(open, filter.ptr);
  timer.stop();
  if (!failure.empty() || !cancelled || !preview_shown || saved_exposure() != 0.0) {
    obs_properties_destroy(properties);
    throw std::runtime_error(failure.empty() ? "Editor cancel did not restore settings" : failure);
  }
  compare(original, render_source(source.ptr, width, height), 0, label + "/cancel-output");

  QTimer::singleShot(0, [&] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    auto *number = dialog->findChild<QDoubleSpinBox *>("exposure");
    if (number) number->setValue(0.75);
    dialog->accept();
  });
  const bool accepted = obs_property_button_clicked(open, filter.ptr);
  obs_properties_destroy(properties);
  if (!accepted || saved_exposure() != 0.75)
    throw std::runtime_error("Editor did not persist the accepted numeric value");
  compare(capture(width, height, space, 1, false, false, "exposure", 0.75),
          render_source(source.ptr, width, height), 0, label + "/commit-output");
}

void verify_reset(bool trial)
{
  auto *params = obs_data_create();
  obs_data_set_double(params, "exposure", 1.0);
  obs_data_set_double(params, "saturation", -50.0);
  obs_data_set_bool(params, "basic_enabled", false);
  obs_data_set_bool(params, "force_pass", true);
  Source filter{obs_source_create_private("color_studio_filter_v1", "reset check", params)};
  obs_data_release(params);
  if (!filter.ptr) throw std::runtime_error("Reset fixture creation failed");

  auto *properties = obs_source_properties(filter.ptr);
  auto *open = obs_properties_get(properties, "open_editor");
  auto *branding = obs_properties_get(properties, "color_studio_branding");
  auto *checkbox = obs_properties_get(properties, "force_pass");
  auto *support = obs_properties_get(properties, "color_studio_support");
  auto *row = obs_properties_first(properties);
  if (!branding || !support || !open || !checkbox || row != branding ||
      !obs_property_next(&row) || row != support || !obs_property_next(&row) || row != open ||
      !obs_property_next(&row) || row != checkbox || obs_property_next(&row) ||
      obs_property_text_type(branding) != OBS_TEXT_INFO || obs_property_text_type(support) != OBS_TEXT_INFO ||
      obs_property_get_type(open) != OBS_PROPERTY_BUTTON || obs_property_get_type(checkbox) != OBS_PROPERTY_BOOL)
    throw std::runtime_error("Unexpected order or types in the Color Studio filter panel");
  const auto message = QString::fromUtf8(obs_property_description(support));
  if (trial ? (!message.contains("https://jogu74.itch.io/colorstudio") ||
               !message.contains("starts when you first open ColorStudio"))
            : (!message.contains("href='https://jogu74.itch.io/'") ||
               !message.contains("Thank you for supporting Color Studio.") || message.contains("Kind regards")))
    throw std::runtime_error("The filter panel is missing the linked support message");

  QTextDocument header;
  header.setHtml(QString::fromUtf8(obs_property_description(branding)));
  header.setTextWidth(280);
  const QPoint logo_click(140, 38);
  const QUrl logo_link(header.documentLayout()->anchorAt(logo_click));
  if (logo_link.scheme() != "obs-color-studio-editor" || !logo_link.path().endsWith(obs_source_get_uuid(filter.ptr)))
    throw std::runtime_error("The Color Studio logo does not link to its filter");
  QImage rendered_header(header.size().toSize(), QImage::Format_RGB32);
  const QColor background("#202329");
  rendered_header.fill(background);
  {
    QPainter painter(&rendered_header);
    header.drawContents(&painter);
  }
  int saturated_pixels = 0;
  int white_pixels = 0;
  for (int y = 0; y < rendered_header.height(); ++y) {
    for (int x = 0; x < rendered_header.width(); ++x) {
      const auto color = rendered_header.pixelColor(x, y);
      if (color.saturation() > 160) ++saturated_pixels;
      if (color == Qt::white) ++white_pixels;
    }
  }
  if (saturated_pixels < 500 || white_pixels < 150 || rendered_header.height() > 130 ||
      rendered_header.pixelColor((rendered_header.width() - 128) / 2 + 3, 8) != background)
    throw std::runtime_error("The filter panel did not render its SVG logo on a transparent background (" +
                             std::to_string(saturated_pixels) + " color pixels, " + std::to_string(white_pixels) +
                             " white pixels)");
  QLabel logo(QString::fromUtf8(obs_property_description(branding)));
  logo.setOpenExternalLinks(true);
  logo.setWordWrap(true);
  logo.resize(rendered_header.size());
  logo.show();
  QMouseEvent press(QEvent::MouseButtonPress, logo_click, logo.mapToGlobal(logo_click),
                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QMouseEvent release(QEvent::MouseButtonRelease, logo_click, logo.mapToGlobal(logo_click),
                      Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(&logo, &press);
  QApplication::sendEvent(&logo, &release);
  bool opened_from_logo = false;
  QEventLoop logo_loop;
  QTimer::singleShot(100, &logo_loop, [&] {
    if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
      const auto *exposure = dialog->findChild<QDoubleSpinBox *>("exposure");
      opened_from_logo = exposure && exposure->value() == 1.0;
      dialog->reject();
    }
    logo_loop.quit();
  });
  logo_loop.exec();
  logo.close();
  if (!opened_from_logo) throw std::runtime_error("Clicking the logo did not open the correct Color Studio editor");
  if (trial) {
    auto *active = obs_source_properties(filter.ptr);
    auto *status = obs_properties_get(active, "color_studio_support");
    const bool shows_time = status && QString::fromUtf8(obs_property_description(status)).contains("7 days");
    obs_properties_destroy(active);
    QSettings state(QSettings::IniFormat, QSettings::UserScope, "Onkel J", "ColorStudio Trial");
    if (!shows_time || state.value("startedUtc").toLongLong() <= 0)
      throw std::runtime_error("The trial did not start or show time remaining");
    std::cout << "CHECK trial/first open starts the seven-day period\n";
  }
  std::cout << "CHECK filter panel/compact clickable logo, linked message and control order\n";

  if (obs_properties_get(properties, "basic_enabled") || obs_properties_get(properties, "reset_basic") ||
      obs_properties_get(properties, "exposure"))
    throw std::runtime_error("Basic Correction appeared in the OBS filter properties");
  QTimer::singleShot(0, [] {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog) return;
    auto *reset = dialog->findChild<QPushButton *>("reset_basic");
    if (reset) reset->click();
    dialog->accept();
  });
  const bool accepted = open && obs_property_button_clicked(open, filter.ptr);
  obs_properties_destroy(properties);
  auto *settings = obs_source_get_settings(filter.ptr);
  const bool matches = obs_data_get_double(settings, "exposure") == 0.0 &&
                       obs_data_get_double(settings, "saturation") == 0.0 &&
                       !obs_data_get_bool(settings, "basic_enabled") && obs_data_get_bool(settings, "force_pass");
  obs_data_release(settings);
  if (!accepted || !matches) throw std::runtime_error("Editor Basic Correction reset did not restore only its controls");
  std::cout << "CHECK basic/reset\n";
}

void verify_basic(gs_color_space space)
{
  constexpr uint32_t width = 256;
  constexpr uint32_t height = 16;
  const auto original = capture(width, height, space, 0, false);
  const auto exposure = capture(width, height, space, 1, false, false, "exposure", 1.0);
  const auto label = std::to_string(int(space)) + "/basic";
  compare(original, capture(width, height, space, 1, false, false, "exposure", 1.0, false), 0,
          label + "/disabled");
  if (space == GS_CS_709_EXTENDED) {
    compare(original, exposure, 0, label + "/extended-bypass");
    return;
  }

  const auto pixel = [](size_t x, size_t y, size_t channel) { return (y * width + x) * 4 + channel; };
  const auto check_alpha = [&](const std::vector<uint8_t> &graded, const char *control) {
    for (size_t i = 0; i < original.size(); i += 4) {
      if (graded[i + 3] != original[i + 3])
        throw std::runtime_error(label + "/" + control + " changed alpha");
      if (graded[i + 3] == 0 && (graded[i] != 0 || graded[i + 1] != 0 || graded[i + 2] != 0))
        throw std::runtime_error(label + "/" + control + " introduced RGB in a transparent pixel");
    }
  };
  check_alpha(exposure, "exposure");

  constexpr size_t mid = 96 * 4;
  const double srgb = original[mid] / 255.0;
  const double linear = std::pow((srgb + 0.055) / 1.055, 2.4);
  const int expected_exposure = static_cast<int>(std::lround((1.055 * std::pow(linear * 2.0, 1.0 / 2.4) - 0.055) * 255.0));
  if (std::abs(int(exposure[mid]) - expected_exposure) > 2)
    throw std::runtime_error(label + "/exposure does not double linear light at +1 EV (got " +
                             std::to_string(exposure[mid]) + ", expected " + std::to_string(expected_exposure) + ")");

  struct Sample {
    const char *control;
    double value;
    size_t x;
    size_t y;
    size_t channel;
    int direction;
  };
  const Sample cases[] = {
    {"temperature", 50.0, 96, 0, 0, 1},
    {"temperature", -50.0, 96, 0, 2, 1},
    {"tint", 50.0, 96, 0, 1, -1},
    {"contrast", 60.0, 60, 0, 0, -1},
    {"contrast", 60.0, 180, 0, 0, 1},
    {"highlights", 60.0, 210, 0, 0, 1},
    {"shadows", 60.0, 60, 0, 0, 1},
    {"whites", -60.0, 240, 0, 0, -1},
    {"blacks", 60.0, 8, 0, 0, 1},
  };
  for (const auto &test : cases) {
    const auto graded = capture(width, height, space, 1, false, false, test.control, test.value);
    check_alpha(graded, test.control);
    const size_t i = pixel(test.x, test.y, test.channel);
    if ((int(graded[i]) - int(original[i])) * test.direction < 2)
      throw std::runtime_error(label + "/" + test.control + " did not grade the sample as expected");
    std::cout << "CHECK " << label << '/' << test.control << " alpha preserved\n";
  }

  const auto gray = capture(width, height, space, 1, false, false, "saturation", -100.0);
  check_alpha(gray, "saturation");
  const size_t i = pixel(45, 1, 0);
  if (std::abs(int(gray[i]) - int(gray[i + 1])) > 1 || std::abs(int(gray[i]) - int(gray[i + 2])) > 1 ||
      std::abs(int(original[i]) - int(original[i + 1])) < 10)
    throw std::runtime_error(label + "/saturation did not neutralize the color sample");
  std::cout << "CHECK " << label << "/exposure and saturation\n";
}

}

int main(int argc, char **argv)
{
  if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "minimal");
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  if (argc != 4 && argc != 5) { std::cerr << "Usage: render-tests OBS-root plugin-dll plugin-data [trial|expired-trial]\n"; return 2; }
  const bool expired_trial = argc == 5 && std::strcmp(argv[4], "expired-trial") == 0;
  const bool trial = expired_trial || (argc == 5 && std::strcmp(argv[4], "trial") == 0);
  QTemporaryDir trial_settings;
  if (trial) {
    if (!trial_settings.isValid()) return 2;
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, trial_settings.path());
    if (expired_trial) {
      QSettings state(QSettings::IniFormat, QSettings::UserScope, "Onkel J", "ColorStudio Trial");
      state.setValue("startedUtc", QDateTime::currentSecsSinceEpoch() - 7 * 24 * 60 * 60);
      state.sync();
    }
  }
  QCoreApplication::addLibraryPath(QDir(QString::fromLocal8Bit(argv[1])).filePath("bin/64bit"));
  base_set_log_handler(log_message, nullptr);
  if (!obs_startup("en-US", nullptr, nullptr)) return 2;
  int status = 0;
  try {
    const std::string obs_root = argv[1];
    const auto graphics_path = obs_root + "/bin/64bit/libobs-d3d11.dll";
    obs_video_info video{};
    video.graphics_module = graphics_path.c_str();
    video.fps_num = 25; video.fps_den = 1;
    video.base_width = video.output_width = 1920;
    video.base_height = video.output_height = 1080;
    video.output_format = VIDEO_FORMAT_RGBA;
    video.colorspace = VIDEO_CS_709;
    video.range = VIDEO_RANGE_FULL;
    video.scale_type = OBS_SCALE_BILINEAR;
    if (obs_reset_video(&video) != OBS_VIDEO_SUCCESS) throw std::runtime_error("OBS video initialization failed");
    obs_module_t *module = nullptr;
    if (obs_open_module(&module, argv[2], argv[3]) != MODULE_SUCCESS || !obs_init_module(module))
      throw std::runtime_error("Plugin loading failed");
    register_pattern();
    const auto *filter_name = obs_source_get_display_name("color_studio_filter_v1");
    if (!filter_name || std::strcmp(filter_name, "ColorStudio 1.0") != 0)
      throw std::runtime_error("Unexpected ColorStudio filter name");
    if (expired_trial) {
      Source filter{obs_source_create_private("color_studio_filter_v1", "expired test", nullptr)};
      auto *properties = obs_source_properties(filter.ptr);
      auto *status = obs_properties_get(properties, "color_studio_support");
      const bool expired = status && QString::fromUtf8(obs_property_description(status)).contains("trial has ended");
      obs_properties_destroy(properties);
      if (!expired) throw std::runtime_error("Expired trial status was missing");
      compare(capture(256, 16, GS_CS_SRGB, 0, false),
              capture(256, 16, GS_CS_SRGB, 1, false, false, "exposure", 1.0), 0, "trial/expired-bypass");
    } else {
      verify_reset(trial);
      verify_files();
      verify_editor(GS_CS_SRGB);
      verify_editor(GS_CS_SRGB_16F);
      verify_pipette_editor();
      verify_hue_editor();
      verify_hue_pipette();
      verify_mask_editor();
      verify_secondary_editor();
      verify_vignette_editor();

      for (const auto space : {GS_CS_SRGB, GS_CS_SRGB_16F, GS_CS_709_EXTENDED}) {
        verify_basic(space);
        verify_input_lut(space);
        verify_curves(space);
        verify_hue(space);
        verify_mask(space);
        verify_secondary(space);
        verify_vignette(space);
        for (const auto width : {256u, 1920u}) {
          const uint32_t height = width == 256 ? 16 : 1080;
          const auto original = capture(width, height, space, 0, false);
          const int white_min = space == GS_CS_709_EXTENDED ? 100 : 250;
          if (original[0] != 0 || original[3] != 255 || original[(width - 1) * 4] < white_min)
            throw std::runtime_error("Empty fixture render");
          const auto label = std::to_string(int(space)) + "/" + std::to_string(width);
          compare(original, capture(width, height, space, 1, false), 0, label + "/bypass");
          compare(original, capture(width, height, space, 1, true), 1, label + "/forced");
          compare(original, capture(width, height, space, 3, true), 1, label + "/three-filters");

          auto expected_diagnostic = original;
          if (space != GS_CS_709_EXTENDED) {
            for (size_t i = 0; i < expected_diagnostic.size(); i += 4) {
              std::swap(expected_diagnostic[i], expected_diagnostic[i + 2]);
            }
            if (expected_diagnostic == original)
              throw std::runtime_error("Fixture cannot distinguish the diagnostic pass");
          }
          compare(expected_diagnostic, capture(width, height, space, 1, true, true),
                  space == GS_CS_709_EXTENDED ? 0 : 1, label + "/diagnostic");

          if (width == 1920 && space == GS_CS_SRGB) {
            const auto one_stop = capture(width, height, space, 1, false, false, "exposure", 1.0);
            const auto half_stops = capture(width, height, space, 2, false, false, "exposure", 0.5);
            if (one_stop == original) throw std::runtime_error("1080p grading unexpectedly bypassed");
            compare(one_stop, half_stops, 2, label + "/stacked-exposure");
          }
        }
      }
      obs_wait_for_destroy_queue();
      if (errors.load()) throw std::runtime_error("OBS reported errors during rendering");
    }
    std::cout << "PASS: Basic Correction, Input LUT, Curves, HSL Secondary, masks, presets and SDR editing\n";
  } catch (const std::exception &error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    status = 1;
  }
  obs_shutdown();
  return status;
}
