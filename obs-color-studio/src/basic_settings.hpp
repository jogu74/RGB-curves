#pragma once

#include "curve_types.hpp"
#include "mask_settings.hpp"
#include "secondary_settings.hpp"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace color_studio {
struct Control {
  const char *key;
  const char *label;
  double limit;
  double step;
};

enum Parameter { Temperature, Tint, Exposure, Contrast, Highlights, Shadows, Whites, Blacks, Saturation };
constexpr std::array controls {
  Control{"temperature", "Temperature", 100.0, 1.0},
  Control{"tint", "Tint", 100.0, 1.0},
  Control{"exposure", "Exposure (EV)", 4.0, 0.05},
  Control{"contrast", "Contrast", 100.0, 1.0},
  Control{"highlights", "Highlights", 100.0, 1.0},
  Control{"shadows", "Shadows", 100.0, 1.0},
  Control{"whites", "Whites", 100.0, 1.0},
  Control{"blacks", "Blacks", 100.0, 1.0},
  Control{"saturation", "Saturation", 100.0, 1.0},
};

struct CubeLut {
  std::string name;
  std::string source;
  int size = 0;
  std::array<float, 3> minimum{0, 0, 0};
  std::array<float, 3> maximum{1, 1, 1};
  std::vector<std::array<float, 4>> samples;
};

using CurveSet = std::array<rgb_curves::CurvePoints, 4>;

inline const CurveSet &curve_points(const std::shared_ptr<const CurveSet> &points)
{
  static const auto defaults = rgb_curves::default_curves();
  return points ? *points : defaults;
}

inline std::shared_ptr<const CurveSet> store_curves(CurveSet points)
{
  static const auto defaults = rgb_curves::default_curves();
  return points == defaults ? nullptr : std::make_shared<const CurveSet>(std::move(points));
}

using HueCurveSet = std::array<hue_curves::CurvePoints, 3>;

inline const HueCurveSet &hue_points(const std::shared_ptr<const HueCurveSet> &points)
{
  static const HueCurveSet defaults{};
  return points ? *points : defaults;
}

inline std::shared_ptr<const HueCurveSet> store_hue(HueCurveSet points)
{
  // Keep user-created anchors even if they currently map to the neutral value.
  if (std::all_of(points.begin(), points.end(), [](const auto &curve) { return curve.empty(); })) return {};
  return std::make_shared<const HueCurveSet>(std::move(points));
}

struct VignetteSettings {
  int amount = 0;
  int midpoint = 50;
  int roundness = 0;
  int feather = 50;

  bool operator==(const VignetteSettings &other) const
  {
    return amount == other.amount && midpoint == other.midpoint && roundness == other.roundness &&
           feather == other.feather;
  }
};

struct VignetteControl {
  const char *key;
  const char *label;
  int VignetteSettings::*value;
  int minimum;
};

constexpr std::array vignette_controls{
  VignetteControl{"amount", "Amount", &VignetteSettings::amount, -100},
  VignetteControl{"midpoint", "Midpoint", &VignetteSettings::midpoint, 0},
  VignetteControl{"roundness", "Roundness", &VignetteSettings::roundness, -100},
  VignetteControl{"feather", "Feather", &VignetteSettings::feather, 0},
};

struct StudioSettings {
  bool enabled = true;
  bool curves_enabled = true;
  bool hue_enabled = true;
  MaskSettings mask;
  SecondarySettings secondary;
  VignetteSettings vignette;
  std::shared_ptr<const HueCurveSet> hue;
  std::shared_ptr<const CurveSet> curves;
  std::shared_ptr<const CubeLut> input_lut;
  std::array<double, controls.size()> values{};

  bool operator==(const StudioSettings &other) const
  {
    return enabled == other.enabled && values == other.values && input_lut == other.input_lut &&
           curves_enabled == other.curves_enabled && curve_points(curves) == curve_points(other.curves) &&
           hue_enabled == other.hue_enabled && hue_points(hue) == hue_points(other.hue) && mask == other.mask &&
           secondary == other.secondary && vignette == other.vignette;
  }
};
} // namespace color_studio
