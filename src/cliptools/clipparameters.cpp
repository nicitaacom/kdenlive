/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "clipparameters.h"

#include <algorithm>

namespace ClipTools {
Parameters parameters(const Animation &animation)
{
    return {{QStringLiteral("preset_in"), QString::number(int(animation.in))},
            {QStringLiteral("preset_out"), QString::number(int(animation.out))},
            {QStringLiteral("in_ms"), QString::number(animation.inMs)},
            {QStringLiteral("out_ms"), QString::number(animation.outMs)},
            {QStringLiteral("easing"), QString::number(int(animation.ease))},
            {QStringLiteral("animation_timing"), QString::number(int(animation.timing))}};
}

Parameters parameters(const Zoom &zoom)
{
    return {{QStringLiteral("zoom_percent"), QString::number(zoom.percent)},
            {QStringLiteral("in_ms"), QString::number(zoom.inMs)},
            {QStringLiteral("out_ms"), QString::number(zoom.outMs)},
            {QStringLiteral("zoom_first"), QString::number(zoom.first)},
            {QStringLiteral("zoom_last"), QString::number(zoom.last)},
            {QStringLiteral("focus_path"), QString::fromUtf8(encodePath(zoom.path))}};
}

Parameters parameters(const Key &key)
{
    return {{QStringLiteral("screen_color"), QStringLiteral("0x%1ff").arg(key.color.name().mid(1))},
            {QStringLiteral("tolerance"), QString::number(key.tolerance)},
            {QStringLiteral("softness"), QString::number(key.softness)},
            {QStringLiteral("spill"), QString::number(key.spill)},
            {QStringLiteral("shrink"), QString::number(key.shrink)}};
}

Animation readAnimation(mlt_properties props)
{
    auto preset = [props](const char *name) {
        const int value = mlt_properties_get_int(props, name);
        return (value >= 0 && value < int(Preset::Count)) ? Preset(value) : Preset::None;
    };
    const int timing = mlt_properties_get_int(props, "animation_timing");
    return {preset("preset_in"), preset("preset_out"), std::clamp(mlt_properties_get_int(props, "in_ms"), 40, 5000),
            std::clamp(mlt_properties_get_int(props, "out_ms"), 40, 5000), Ease(std::clamp(mlt_properties_get_int(props, "easing"), 0, 2)),
            timing >= 0 && timing <= int(AnimationTiming::PerSide) ? AnimationTiming(timing) : AnimationTiming::Automatic};
}

Zoom readZoom(mlt_properties props)
{
    Zoom result;
    result.percent = std::clamp(mlt_properties_get_int(props, "zoom_percent"), 100, 1000);
    result.inMs = std::clamp(mlt_properties_get_int(props, "in_ms"), 0, 10000);
    result.outMs = std::clamp(mlt_properties_get_int(props, "out_ms"), 0, 10000);
    result.first = mlt_properties_get_int(props, "zoom_first");
    result.last = mlt_properties_get_int(props, "zoom_last");
    // A long track can hold thousands of samples. Parse them once per change.
    struct PathCache {
        QByteArray encoded;
        FocusPath points;
    };
    auto *cache = static_cast<PathCache *>(mlt_properties_get_data(props, "_zoom_cache", nullptr));
    if (!cache) {
        cache = new PathCache;
        mlt_properties_set_data(props, "_zoom_cache", cache, 0, [](void *p) { delete static_cast<PathCache *>(p); }, nullptr);
    }
    const char *path = mlt_properties_get(props, "focus_path");
    if (cache->encoded != path) {
        cache->encoded = path;
        cache->points = decodePath(cache->encoded);
    }
    result.path = cache->points;
    return result;
}

Key readKey(mlt_properties props)
{
    const auto color = mlt_properties_get_color(props, "screen_color");
    return {QColor(color.r, color.g, color.b), std::clamp(mlt_properties_get_int(props, "tolerance"), 0, 100),
            std::clamp(mlt_properties_get_int(props, "softness"), 0, 100), std::clamp(mlt_properties_get_int(props, "spill"), 0, 100),
            std::clamp(mlt_properties_get_int(props, "shrink"), 0, 100)};
}
} // namespace ClipTools
