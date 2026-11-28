#pragma once

#include <cmath>
#include <vector>

namespace color_studio {
enum class MaskShape { Rectangle = 1, Ellipse, Polygon };
constexpr int max_mask_vertices = 16;

struct MaskPoint {
  double x = 0.0;
  double y = 0.0;

  bool operator==(const MaskPoint &other) const { return x == other.x && y == other.y; }
};

struct MaskSettings {
  bool enabled = false;
  MaskShape shape = MaskShape::Rectangle;
  bool inverted = false;
  double feather = 0.0;
  std::vector<MaskPoint> points;

  bool operator==(const MaskSettings &other) const
  {
    return enabled == other.enabled && shape == other.shape && inverted == other.inverted &&
           feather == other.feather && points == other.points;
  }

  [[nodiscard]] bool has_geometry() const
  {
    constexpr double epsilon = 0.00001;
    if (shape != MaskShape::Polygon) {
      return points.size() == 2 && std::abs(points[0].x - points[1].x) > epsilon &&
             std::abs(points[0].y - points[1].y) > epsilon;
    }
    if (points.size() < 3 || points.size() > max_mask_vertices) return false;
    double area = 0.0;
    for (size_t i = 0; i < points.size(); ++i) {
      const auto &a = points[i];
      const auto &b = points[(i + 1) % points.size()];
      area += a.x * b.y - b.x * a.y;
    }
    return std::abs(area) > epsilon;
  }
};
} // namespace color_studio
