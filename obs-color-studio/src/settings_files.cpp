#include "settings_files.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <cmath>
#include <locale>
#include <sstream>
#include <utility>

namespace color_studio {
std::shared_ptr<const CubeLut> parse_cube(std::string name, std::string source, QString &error)
{
  if (source.size() > max_cube_bytes) {
    error = "The LUT exceeds the 16 MB limit.";
    return {};
  }

  auto lut = std::make_shared<CubeLut>();
  lut->name = std::move(name);
  if (source.compare(0, 3, "\xef\xbb\xbf") == 0) source.erase(0, 3);
  lut->source = std::move(source);
  std::istringstream input(lut->source);
  input.imbue(std::locale::classic());
  std::string line;
  int line_number = 0;
  bool min_seen = false;
  bool max_seen = false;
  size_t expected = 0;
  const auto invalid = [&](const char *message) -> std::shared_ptr<const CubeLut> {
    error = QString("Line %1. %2").arg(line_number).arg(message);
    return {};
  };
  const auto read_number = [](std::istringstream &row, float &value) {
    return bool(row >> value) && std::isfinite(value);
  };
  while (std::getline(input, line)) {
    ++line_number;
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos || line[first] == '#') continue;
    if (line.compare(first, 6, "TITLE ") == 0 || line.compare(first, 6, "TITLE\t") == 0) continue;
    if (const auto comment = line.find('#'); comment != std::string::npos) line.erase(comment);
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    std::string key;
    row >> key;
    if (key == "LUT_3D_SIZE") {
      if (expected || !(row >> lut->size) || lut->size < 2 || lut->size > 65)
        return invalid("Expected one LUT_3D_SIZE between 2 and 65.");
      expected = size_t(lut->size) * lut->size * lut->size;
      lut->samples.reserve(expected);
    } else if (key == "DOMAIN_MIN" || key == "DOMAIN_MAX") {
      auto &seen = key == "DOMAIN_MIN" ? min_seen : max_seen;
      auto &domain = key == "DOMAIN_MIN" ? lut->minimum : lut->maximum;
      if (seen || !lut->samples.empty() || !read_number(row, domain[0]) || !read_number(row, domain[1]) ||
          !read_number(row, domain[2]))
        return invalid("Invalid or repeated domain.");
      seen = true;
    } else if (key == "LUT_3D_INPUT_RANGE") {
      float minimum = 0;
      float maximum = 0;
      if (min_seen || max_seen || !lut->samples.empty() || !read_number(row, minimum) || !read_number(row, maximum))
        return invalid("Invalid or repeated input range.");
      lut->minimum.fill(minimum);
      lut->maximum.fill(maximum);
      min_seen = max_seen = true;
    } else {
      if (key == "LUT_1D_SIZE" || key == "LUT_1D_INPUT_RANGE")
        return invalid("Only standalone 3D .cube LUTs are supported.");
      if (!expected || lut->samples.size() >= expected) return invalid("Unexpected LUT row.");
      row.clear();
      row.seekg(0);
      std::array<float, 4> sample{0, 0, 0, 1};
      for (size_t i = 0; i < 3; ++i) {
        if (!read_number(row, sample[i])) return invalid("Expected three finite RGB values.");
      }
      lut->samples.push_back(sample);
    }
    if (row >> key) return invalid("Unexpected data at the end of the line.");
  }

  if (lut->samples.size() != expected || !expected) {
    error = "The LUT does not contain the number of RGB rows specified by LUT_3D_SIZE.";
    return {};
  }
  for (size_t i = 0; i < lut->minimum.size(); ++i) {
    const float span = lut->maximum[i] - lut->minimum[i];
    if (!std::isfinite(span) || span < 0.000001f) {
      error = "The LUT input domain must have a positive range in each channel.";
      return {};
    }
  }
  return lut;
}

QJsonObject mask_to_json(const MaskSettings &mask)
{
  QJsonArray points;
  for (const auto &point : mask.points) points.append(QJsonArray{point.x, point.y});
  return {{"enabled", mask.enabled}, {"shape", static_cast<int>(mask.shape)}, {"inverted", mask.inverted},
          {"feather", mask.feather}, {"points", points}};
}

std::optional<MaskSettings> mask_from_json(const QJsonObject &object)
{
  const auto enabled = object.value("enabled");
  const auto shape = object.value("shape");
  const auto inverted = object.value("inverted");
  const auto feather = object.value("feather");
  const auto geometry = object.value("points");
  const int shape_id = shape.toInt(-1);
  if (!enabled.isBool() || shape_id < int(MaskShape::Rectangle) || shape_id > int(MaskShape::Polygon) ||
      !inverted.isBool() || !feather.isDouble() || feather.toDouble() < 0.0 || feather.toDouble() > 0.5 ||
      !geometry.isArray()) return std::nullopt;

  MaskSettings mask;
  mask.enabled = enabled.toBool();
  mask.shape = static_cast<MaskShape>(shape_id);
  mask.inverted = inverted.toBool();
  mask.feather = feather.toDouble();
  const auto points = geometry.toArray();
  if (points.size() > max_mask_vertices) return std::nullopt;
  for (const auto &entry : points) {
    const auto pair = entry.toArray();
    if (pair.size() != 2 || !pair[0].isDouble() || !pair[1].isDouble()) return std::nullopt;
    const double x = pair[0].toDouble();
    const double y = pair[1].toDouble();
    if (x < 0.0 || x > 1.0 || y < 0.0 || y > 1.0) return std::nullopt;
    mask.points.push_back({x, y});
  }
  if (!mask.points.empty() && !mask.has_geometry()) return std::nullopt;
  return mask;
}

QJsonObject secondary_to_json(const SecondarySettings &settings)
{
  QJsonArray center;
  QJsonArray width;
  QJsonArray channels;
  QJsonArray tones;
  for (const auto &tone : settings.tones) tones.append(QJsonArray{tone.x, tone.y, tone.lightness});
  for (bool channel : settings.channels) channels.append(channel);
  for (double value : settings.center) center.append(value);
  for (double value : settings.width) width.append(value);
  return {{"enabled", settings.enabled}, {"inverted", settings.inverted}, {"center", center},
          {"width", width}, {"channels", channels}, {"feather", settings.feather}, {"saturation", settings.saturation},
          {"lightness", settings.lightness}, {"tones", tones}, {"temperature", settings.temperature},
          {"tint", settings.tint}, {"contrast", settings.contrast}, {"sharpen", settings.sharpen}};
}

std::optional<SecondarySettings> secondary_from_json(const QJsonObject &object)
{
  const auto enabled = object.value("enabled");
  const auto inverted = object.value("inverted");
  const auto channels = object.value("channels");
  const auto center = object.value("center").toArray();
  const auto width = object.value("width").toArray();
  const auto feather = object.value("feather");
  const auto saturation = object.value("saturation");
  const auto lightness = object.value("lightness");
  const auto valid = [](const QJsonValue &value, double limit, double minimum = 0.0) {
    return value.isDouble() && value.toDouble() >= minimum && value.toDouble() <= limit;
  };
  if (!enabled.isBool() || !inverted.isBool() || center.size() != 3 || width.size() != 3 ||
      !valid(feather, 0.5) || !valid(saturation, 1.0, -1.0) || !valid(lightness, 1.0, -1.0))
    return std::nullopt;

  SecondarySettings settings;
  settings.enabled = enabled.toBool();
  settings.inverted = inverted.toBool();
  settings.feather = feather.toDouble();
  settings.saturation = saturation.toDouble();
  settings.lightness = lightness.toDouble();
  const auto read_control = [&](const char *name, double &target, double minimum) {
    const auto value = object.value(name);
    if (value.isUndefined()) return true;
    if (!valid(value, 1.0, minimum)) return false;
    target = value.toDouble();
    return true;
  };
  if (!read_control("temperature", settings.temperature, -1.0) || !read_control("tint", settings.tint, -1.0) ||
      !read_control("contrast", settings.contrast, -1.0) || !read_control("sharpen", settings.sharpen, 0.0))
    return std::nullopt;
  if (!channels.isUndefined()) {
    const auto list = channels.toArray();
    if (list.size() != 3) return std::nullopt;
    for (qsizetype i = 0; i < list.size(); ++i) {
      if (!list[i].isBool()) return std::nullopt;
      settings.channels[size_t(i)] = list[i].toBool();
    }
  }
  for (qsizetype i = 0; i < 3; ++i) {
    if (!valid(center[i], 1.0) || !valid(width[i], 1.0)) return std::nullopt;
    settings.center[size_t(i)] = center[i].toDouble();
    settings.width[size_t(i)] = width[i].toDouble();
  }
  const auto tones = object.value("tones");
  if (!tones.isUndefined()) {
    const auto list = tones.toArray();
    if (list.size() != 3) return std::nullopt;
    for (qsizetype i = 0; i < list.size(); ++i) {
      const auto tone = list[i].toArray();
      if (tone.size() != 3 || !valid(tone[0], 1.0, -1.0) || !valid(tone[1], 1.0, -1.0) ||
          !valid(tone[2], 1.0, -1.0) || std::hypot(tone[0].toDouble(), tone[1].toDouble()) > 1.000001)
        return std::nullopt;
      settings.tones[size_t(i)] = {tone[0].toDouble(), tone[1].toDouble(), tone[2].toDouble()};
    }
  }
  return settings;
}

QJsonObject vignette_to_json(const VignetteSettings &settings)
{
  QJsonObject object;
  for (const auto &control : vignette_controls) object.insert(control.key, settings.*control.value);
  return object;
}

std::optional<VignetteSettings> vignette_from_json(const QJsonObject &object)
{
  VignetteSettings settings;
  for (const auto &control : vignette_controls) {
    const auto value = object.value(control.key);
    const auto number = value.toDouble();
    if (!value.isDouble() || number < control.minimum || number > 100 || std::floor(number) != number)
      return std::nullopt;
    settings.*control.value = static_cast<int>(number);
  }
  return settings;
}

std::optional<StudioSettings> load_preset(const QString &path, QString &error)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    error = file.errorString();
    return std::nullopt;
  }
  const auto bytes = file.read(max_preset_bytes + 1);
  const auto document = QJsonDocument::fromJson(bytes);
  const auto object = document.object();
  if (bytes.size() > max_preset_bytes || !document.isObject() ||
      object.value("format").toString() != "color-studio-basic") {
    error = "This is not a Color Studio Basic Correction preset.";
    return std::nullopt;
  }
  const double version = object.value("version").toDouble();
  if (version < 1 || version > 9 || std::floor(version) != version) {
    error = "This preset version is unsupported.";
    return std::nullopt;
  }
  const auto enabled = object.value("enabled");
  const auto values = object.value("values").toObject();
  if (!enabled.isBool() || values.isEmpty()) {
    error = "The preset is missing Basic Correction settings.";
    return std::nullopt;
  }
  StudioSettings settings;
  settings.enabled = enabled.toBool();
  for (size_t i = 0; i < controls.size(); ++i) {
    const auto value = values.value(controls[i].key);
    if (!value.isDouble() || std::abs(value.toDouble()) > controls[i].limit) {
      error = QString("Invalid value for %1.").arg(controls[i].label);
      return std::nullopt;
    }
    settings.values[i] = value.toDouble();
  }

  const auto lut_entry = object.value("input_lut");
  if (!lut_entry.isUndefined()) {
    const auto lut = lut_entry.toObject();
    if (!lut.value("name").isString() || !lut.value("cube").isString()) {
      error = "Invalid embedded Input LUT.";
      return std::nullopt;
    }
    settings.input_lut = parse_cube(lut.value("name").toString().toStdString(),
                                   lut.value("cube").toString().toStdString(), error);
    if (!settings.input_lut) return std::nullopt;
  }
  if (version >= 2) {
    const auto enabled_curves = object.value("curves_enabled");
    const auto curves = object.value("curves");
    CurveSet parsed;
    const auto serialized = QJsonDocument(curves.toObject()).toJson(QJsonDocument::Compact);
    if (!enabled_curves.isBool() || !curves.isObject() ||
        !rgb_curves::try_curves_from_json(serialized.constData(), parsed)) {
      error = "The preset has invalid Curves settings.";
      return std::nullopt;
    }
    settings.curves_enabled = enabled_curves.toBool();
    settings.curves = store_curves(std::move(parsed));
  }
  if (version >= 3) {
    const auto hue_enabled = object.value("hue_enabled");
    const auto hue = object.value("hue_curves");
    HueCurveSet points;
    const auto serialized = QJsonDocument(hue.toObject()).toJson(QJsonDocument::Compact);
    if (!hue_enabled.isBool() || !hue.isObject() ||
        !hue_curves::try_curves_from_json(serialized.constData(), points)) {
      error = "The preset has invalid Hue Curves settings.";
      return std::nullopt;
    }
    settings.hue_enabled = hue_enabled.toBool();
    settings.hue = store_hue(std::move(points));
  }
  if (version >= 4) {
    const auto mask = mask_from_json(object.value("mask").toObject());
    if (!mask) {
      error = "The preset has invalid mask settings.";
      return std::nullopt;
    }
    settings.mask = *mask;
  }
  if (version >= 5) {
    const auto secondary = secondary_from_json(object.value("secondary").toObject());
    if (!secondary) {
      error = "The preset has invalid HSL Secondary settings.";
      return std::nullopt;
    }
    settings.secondary = *secondary;
  }
  if (version >= 9) {
    const auto vignette = vignette_from_json(object.value("vignette").toObject());
    if (!vignette) {
      error = "The preset has invalid vignette settings.";
      return std::nullopt;
    }
    settings.vignette = *vignette;
  }
  return settings;
}

bool save_preset(const QString &path, const StudioSettings &settings, QString &error)
{
  QJsonObject values;
  for (size_t i = 0; i < controls.size(); ++i) values.insert(controls[i].key, settings.values[i]);
  QJsonObject object{{"format", "color-studio-basic"}, {"version", 9}, {"enabled", settings.enabled}, {"values", values}};
  if (settings.input_lut) {
    object.insert("input_lut", QJsonObject{{"name", QString::fromStdString(settings.input_lut->name)},
                                          {"cube", QString::fromStdString(settings.input_lut->source)}});
  }

  object.insert("curves_enabled", settings.curves_enabled);
  object.insert("curves", QJsonDocument::fromJson(rgb_curves::curves_to_json(curve_points(settings.curves)).toUtf8()).object());
  object.insert("hue_enabled", settings.hue_enabled);
  const auto hue_json = hue_curves::curves_to_json(hue_points(settings.hue)).toUtf8();
  object.insert("hue_curves", QJsonDocument::fromJson(hue_json).object());
  object.insert("mask", mask_to_json(settings.mask));
  object.insert("secondary", secondary_to_json(settings.secondary));
  object.insert("vignette", vignette_to_json(settings.vignette));
  const auto bytes = QJsonDocument(object).toJson();
  if (bytes.size() > max_preset_bytes) {
    error = "The preset exceeds the file size limit.";
    return false;
  }
  QFile existing(path);
  if (existing.exists()) {
    if (!existing.open(QIODevice::ReadOnly)) {
      error = existing.errorString();
      return false;
    }
    const auto header = existing.read(max_preset_bytes + 1);
    const auto current = QJsonDocument::fromJson(header).object();
    if (header.size() > max_preset_bytes ||
        (current.value("format").toString() == "color-studio-basic" && current.value("version").toDouble() > 9)) {
      error = "The existing file is too large or uses a newer preset version.";
      return false;
    }
  }
  existing.close();

  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
    error = file.errorString();
    return false;
  }
  return true;
}
} // namespace color_studio
