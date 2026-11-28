#pragma once

#include <array>

namespace color_studio {
struct SecondaryTone {
  double x = 0.0;
  double y = 0.0;
  double lightness = 0.0;

  bool operator==(const SecondaryTone &other) const
  {
    return x == other.x && y == other.y && lightness == other.lightness;
  }
};

struct SecondarySettings {
  bool enabled = true;
  bool inverted = false;
  std::array<bool, 3> channels{true, true, true};
  std::array<double, 3> center{0.0, 0.5, 0.5};
  std::array<double, 3> width{1.0, 1.0, 1.0};
  double feather = 0.06;
  double temperature = 0.0;
  double tint = 0.0;
  double contrast = 0.0;
  double sharpen = 0.0;
  double saturation = 0.0;
  double lightness = 0.0;

  std::array<SecondaryTone, 3> tones{};

  bool has_correction() const
  {
    return temperature != 0.0 || tint != 0.0 || contrast != 0.0 || sharpen != 0.0 ||
           saturation != 0.0 || lightness != 0.0 || tones != std::array<SecondaryTone, 3>{};
  }

  bool operator==(const SecondarySettings &other) const
  {
    return enabled == other.enabled && inverted == other.inverted && channels == other.channels && center == other.center &&
           width == other.width && feather == other.feather && saturation == other.saturation &&
           lightness == other.lightness && temperature == other.temperature && tint == other.tint &&
           contrast == other.contrast && sharpen == other.sharpen && tones == other.tones;
  }
};
} // namespace color_studio
