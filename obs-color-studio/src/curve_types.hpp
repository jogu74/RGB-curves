#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace rgb_curves {

enum class NeutralSample { None, Shadow, Midtone, Highlight };

struct CurvePoint {
  double x = 0.0;
  double y = 0.0;
  NeutralSample sample = NeutralSample::None;
};

inline bool operator==(const CurvePoint &lhs, const CurvePoint &rhs)
{
  return lhs.x == rhs.x && lhs.y == rhs.y && lhs.sample == rhs.sample;
}

inline bool operator!=(const CurvePoint &lhs, const CurvePoint &rhs)
{
  return !(lhs == rhs);
}

using CurvePoints = std::vector<CurvePoint>;

struct PreparedCurve {
  CurvePoints points;
  std::vector<double> tangents;
};

inline CurvePoints default_curve()
{
  return {{0.0, 0.0}, {1.0, 1.0}};
}

inline std::array<CurvePoints, 4> default_curves()
{
  return {default_curve(), default_curve(), default_curve(), default_curve()};
}

inline double clamp01(double value)
{
  return std::clamp(value, 0.0, 1.0);
}

inline double constrain_drag_x(const CurvePoints &points, size_t index, double requested_x)
{
  constexpr double spacing = 0.001;
  const double current = points[index].x;
  const double min_x = index == 0 ? 0.0 : std::min(current, points[index - 1].x + spacing);
  const double max_x = index + 1 == points.size() ? 1.0 : std::max(current, points[index + 1].x - spacing);
  return std::clamp(requested_x, min_x, max_x);
}

inline CurvePoints sanitize_curve(CurvePoints points)
{
  if (points.size() < 2) {
    return default_curve();
  }

  for (auto &point : points) {
    point.x = clamp01(point.x);
    point.y = clamp01(point.y);
  }

  std::sort(points.begin(), points.end(), [](const CurvePoint &lhs, const CurvePoint &rhs) {
    return lhs.x < rhs.x;
  });

  CurvePoints unique_points;
  unique_points.reserve(points.size());

  for (const auto &point : points) {
    if (!unique_points.empty() && std::abs(unique_points.back().x - point.x) < 1e-6) {
      unique_points.back().y = point.y;
      continue;
    }

    unique_points.push_back(point);
  }

  unique_points.front().sample = NeutralSample::None;
  unique_points.front().y = clamp01(unique_points.front().y);
  unique_points.back().sample = NeutralSample::None;
  unique_points.back().y = clamp01(unique_points.back().y);

  if (unique_points.size() < 2) {
    unique_points = default_curve();
  }

  return unique_points;
}

inline void restore_sample_tags(CurvePoints &points, const QJsonObject &root, const char *channel)
{
  const auto samples = root.value("neutral_samples").toObject().value(channel).toObject();
  for (int tag = static_cast<int>(NeutralSample::Shadow); tag <= static_cast<int>(NeutralSample::Highlight); ++tag) {
    const auto value = samples.value(QString::number(tag));
    if (!value.isDouble()) {
      continue;
    }
    const auto point = std::find_if(points.begin(), points.end(), [x = value.toDouble()](const CurvePoint &point) {
      return point.x == x && point.sample == NeutralSample::None;
    });
    if (point != points.end()) {
      point->sample = static_cast<NeutralSample>(tag);
    }
  }
}

inline QString curves_to_json(const std::array<CurvePoints, 4> &curves)
{
  QJsonObject root;
  QJsonObject sample_channels;
  const std::array<const char *, 4> names = {"master", "red", "green", "blue"};

  for (size_t index = 0; index < curves.size(); ++index) {
    QJsonArray curve_array;
    QJsonObject samples;
    for (const auto &point : curves[index]) {
      QJsonArray point_array;
      point_array.append(point.x);
      point_array.append(point.y);
      curve_array.append(point_array);
      if (point.sample != NeutralSample::None) {
        samples.insert(QString::number(static_cast<int>(point.sample)), point.x);
      }
    }
    root.insert(names[index], curve_array);
    if (!samples.isEmpty()) {
      sample_channels.insert(names[index], samples);
    }
  }

  if (!sample_channels.isEmpty()) {
    root.insert("neutral_samples", sample_channels);
  }
  return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

inline bool try_curves_from_json(const char *json, std::array<CurvePoints, 4> &result)
{
  if (!json || !*json) {
    return false;
  }

  QJsonParseError parse_error;
  const auto document = QJsonDocument::fromJson(QByteArray(json), &parse_error);
  if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
    return false;
  }

  std::array<CurvePoints, 4> curves;
  const QJsonObject root = document.object();
  const std::array<const char *, 4> names = {"master", "red", "green", "blue"};

  for (size_t index = 0; index < curves.size(); ++index) {
    const auto value = root.value(names[index]);
    if (!value.isArray()) {
      return false;
    }

    CurvePoints points;
    const auto point_array = value.toArray();
    points.reserve(static_cast<size_t>(point_array.size()));

    for (const auto &entry : point_array) {
      if (!entry.isArray()) {
        return false;
      }

      const auto tuple = entry.toArray();
      if (tuple.size() != 2 || !tuple.at(0).isDouble() || !tuple.at(1).isDouble()) {
        return false;
      }

      points.push_back({tuple.at(0).toDouble(), tuple.at(1).toDouble()});
    }

    if (points.size() < 2) {
      return false;
    }

    if (index != 0) {
      restore_sample_tags(points, root, names[index]);
    }
    curves[index] = sanitize_curve(std::move(points));
  }

  result = std::move(curves);
  return true;
}

inline std::vector<double> monotone_tangents(const CurvePoints &points)
{
  const size_t count = points.size();
  std::vector<double> tangents(count, 0.0);

  if (count < 2) {
    return tangents;
  }

  std::vector<double> dx(count - 1, 0.0);
  std::vector<double> slopes(count - 1, 0.0);

  for (size_t i = 0; i + 1 < count; ++i) {
    dx[i] = std::max(points[i + 1].x - points[i].x, 1e-6);
    slopes[i] = (points[i + 1].y - points[i].y) / dx[i];
  }

  tangents[0] = slopes[0];
  tangents[count - 1] = slopes[count - 2];

  for (size_t i = 1; i + 1 < count; ++i) {
    if (slopes[i - 1] * slopes[i] <= 0.0) {
      tangents[i] = 0.0;
      continue;
    }

    const double w1 = 2.0 * dx[i] + dx[i - 1];
    const double w2 = dx[i] + 2.0 * dx[i - 1];
    tangents[i] = (w1 + w2) / ((w1 / slopes[i - 1]) + (w2 / slopes[i]));
  }

  return tangents;
}

inline PreparedCurve prepare_curve(const CurvePoints &input_points)
{
  PreparedCurve prepared;
  prepared.points = sanitize_curve(input_points);
  prepared.tangents = monotone_tangents(prepared.points);
  return prepared;
}

inline double sample_prepared_curve(const PreparedCurve &prepared, double x)
{
  const auto &points = prepared.points;
  if (points.size() < 2) {
    return clamp01(x);
  }

  x = clamp01(x);

  if (x <= points.front().x) {
    return clamp01(points.front().y);
  }

  if (x >= points.back().x) {
    return clamp01(points.back().y);
  }

  size_t segment = 0;
  while (segment + 1 < points.size() && points[segment + 1].x < x) {
    ++segment;
  }

  const auto &p0 = points[segment];
  const auto &p1 = points[segment + 1];
  const double span = std::max(p1.x - p0.x, 1e-6);
  const double t = (x - p0.x) / span;
  const double t2 = t * t;
  const double t3 = t2 * t;

  const double h00 = (2.0 * t3) - (3.0 * t2) + 1.0;
  const double h10 = t3 - (2.0 * t2) + t;
  const double h01 = (-2.0 * t3) + (3.0 * t2);
  const double h11 = t3 - t2;

  const double value = (h00 * p0.y) + (h10 * span * prepared.tangents[segment]) + (h01 * p1.y) +
                       (h11 * span * prepared.tangents[segment + 1]);

  return clamp01(value);
}

inline std::array<double, 3> apply_master_curve(const PreparedCurve &master_curve,
                                                const std::array<double, 3> &input)
{
  const double luminance = (0.2126 * input[0]) + (0.7152 * input[1]) + (0.0722 * input[2]);
  const double mapped_luminance = sample_prepared_curve(master_curve, luminance);
  if (luminance <= 1e-4) {
    return {mapped_luminance, mapped_luminance, mapped_luminance};
  }

  const double gain = mapped_luminance / luminance;
  return {
    clamp01(input[0] * gain),
    clamp01(input[1] * gain),
    clamp01(input[2] * gain),
  };
}

inline std::optional<std::array<CurvePoints, 4>> neutralize_sample(
  std::array<CurvePoints, 4> curves, const PreparedCurve &master_curve,
  const std::array<double, 3> &sample, NeutralSample tag)
{
  if (tag == NeutralSample::None) {
    return std::nullopt;
  }
  const auto input = apply_master_curve(master_curve, sample);
  const double target = 0.2126 * input[0] + 0.7152 * input[1] + 0.0722 * input[2];
  constexpr double tolerance = 1e-6;
  for (size_t i = 0; i < input.size(); ++i) {
    auto &channel = curves[i + 1];
    channel.erase(std::remove_if(channel.begin(), channel.end(), [tag](const CurvePoint &point) {
      return point.sample == tag;
    }), channel.end());
    if (channel.size() < 2 || input[i] <= channel.front().x + tolerance ||
        input[i] >= channel.back().x - tolerance) {
      return std::nullopt;
    }
    const auto point = std::lower_bound(channel.begin(), channel.end(), input[i],
                                        [](const CurvePoint &point, double x) { return point.x < x; });
    if (point->x - input[i] <= tolerance || input[i] - (point - 1)->x <= tolerance) {
      return std::nullopt;
    }
    channel.insert(point, {input[i], target, tag});
  }
  return curves;
}

} // namespace rgb_curves

namespace hue_curves {

using CurvePoint = rgb_curves::CurvePoint;
using CurvePoints = rgb_curves::CurvePoints;

struct PreparedCurve {
  CurvePoints points;
};

inline CurvePoints default_curve()
{
  return {};
}

inline std::array<CurvePoints, 3> default_curves()
{
  return {default_curve(), default_curve(), default_curve()};
}

inline CurvePoints sanitize_curve(CurvePoints points)
{
  if (points.empty()) {
    return {};
  }

  for (auto &point : points) {
    point.x = rgb_curves::clamp01(point.x);
    if (point.x == 1.0) point.x = 0.0;
    point.y = rgb_curves::clamp01(point.y);
  }

  std::sort(points.begin(), points.end(), [](const CurvePoint &lhs, const CurvePoint &rhs) {
    return lhs.x < rhs.x;
  });

  CurvePoints unique_points;
  unique_points.reserve(points.size());

  for (const auto &point : points) {
    if (!unique_points.empty() && std::abs(unique_points.back().x - point.x) < 1e-6) {
      unique_points.back().y = point.y;
      continue;
    }

    unique_points.push_back(point);
  }

  return unique_points;
}

inline QString curves_to_json(const std::array<CurvePoints, 3> &curves)
{
  QJsonObject root;
  const std::array<const char *, 3> names = {"hue_vs_sat", "hue_vs_hue", "hue_vs_luma"};

  for (size_t index = 0; index < curves.size(); ++index) {
    QJsonArray curve_array;
    for (const auto &point : curves[index]) {
      QJsonArray point_array;
      point_array.append(point.x);
      point_array.append(point.y);
      curve_array.append(point_array);
    }
    root.insert(names[index], curve_array);
  }

  return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

inline bool try_curves_from_json(const char *json, std::array<CurvePoints, 3> &result)
{
  if (!json || !*json) {
    return false;
  }

  QJsonParseError parse_error;
  const auto document = QJsonDocument::fromJson(QByteArray(json), &parse_error);
  if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
    return false;
  }

  std::array<CurvePoints, 3> curves;
  const QJsonObject root = document.object();
  const std::array<const char *, 3> names = {"hue_vs_sat", "hue_vs_hue", "hue_vs_luma"};

  for (size_t index = 0; index < curves.size(); ++index) {
    const auto value = root.value(names[index]);
    if (!value.isArray()) {
      return false;
    }

    CurvePoints points;
    const auto point_array = value.toArray();
    points.reserve(static_cast<size_t>(point_array.size()));

    for (const auto &entry : point_array) {
      if (!entry.isArray()) {
        return false;
      }

      const auto tuple = entry.toArray();
      if (tuple.size() != 2 || !tuple.at(0).isDouble() || !tuple.at(1).isDouble()) {
        return false;
      }

      points.push_back({tuple.at(0).toDouble(), tuple.at(1).toDouble()});
    }

    curves[index] = ::hue_curves::sanitize_curve(std::move(points));
  }

  result = std::move(curves);
  return true;
}

inline double wrap_unit(double value)
{
  value = std::fmod(value, 1.0);
  if (value < 0.0) {
    value += 1.0;
  }
  return value;
}

inline void add_neutral_neighbors(CurvePoints &points, double hue)
{
  if (!points.empty()) return;
  constexpr double span = 1.0 / 6.0;
  points.push_back({wrap_unit(hue - span), 0.5});
  points.push_back({wrap_unit(hue + span), 0.5});
}

inline PreparedCurve prepare_curve(const CurvePoints &input_points)
{
  PreparedCurve prepared;
  prepared.points = ::hue_curves::sanitize_curve(input_points);
  return prepared;
}

inline double sample_prepared_curve(const PreparedCurve &prepared, double x)
{
  constexpr double kPi = 3.14159265358979323846;

  const auto &points = prepared.points;
  if (points.empty()) {
    return 0.5;
  }

  if (points.size() == 1) {
    return rgb_curves::clamp01(points.front().y);
  }

  x = wrap_unit(x);
  const auto right = std::upper_bound(points.begin(), points.end(), x,
                                      [](double value, const CurvePoint &point) { return value < point.x; });
  const bool first_segment = right == points.begin();
  const bool wraps = first_segment || right == points.end();
  const auto &p0 = first_segment ? points.back() : *(right - 1);
  const auto &p1 = right == points.end() ? points.front() : *right;
  const double x1 = p1.x + (wraps ? 1.0 : 0.0);
  const double sample_x = x + (first_segment ? 1.0 : 0.0);
  const double t = std::clamp((sample_x - p0.x) / (x1 - p0.x), 0.0, 1.0);
  const double smooth_t = 0.5 - 0.5 * std::cos(kPi * t);
  return rgb_curves::clamp01(p0.y + (p1.y - p0.y) * smooth_t);
}
} // namespace hue_curves
