#pragma once

#include "basic_settings.hpp"

#include <QJsonObject>
#include <QString>
#include <optional>

namespace color_studio {
constexpr int max_cube_bytes = 16 * 1024 * 1024;
constexpr int max_preset_bytes = max_cube_bytes * 2;

QJsonObject vignette_to_json(const VignetteSettings &settings);
std::optional<VignetteSettings> vignette_from_json(const QJsonObject &object);
QJsonObject secondary_to_json(const SecondarySettings &settings);
std::optional<SecondarySettings> secondary_from_json(const QJsonObject &object);
QJsonObject mask_to_json(const MaskSettings &mask);
std::optional<MaskSettings> mask_from_json(const QJsonObject &object);
std::shared_ptr<const CubeLut> parse_cube(std::string name, std::string source, QString &error);
std::optional<StudioSettings> load_preset(const QString &path, QString &error);
bool save_preset(const QString &path, const StudioSettings &settings, QString &error);
} // namespace color_studio
