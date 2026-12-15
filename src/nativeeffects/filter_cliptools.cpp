/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "cliptools/clipparameters.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace {
enum class Tool { Animation, Zoom, Screen, Camera };

template<Tool tool> int getImage(mlt_frame frame, uint8_t **image, mlt_image_format *format, int *width, int *height, int writable)
{
    using namespace ClipTools;
    auto filter = static_cast<mlt_filter>(mlt_frame_pop_service(frame));
    auto props = MLT_FILTER_PROPERTIES(filter);
    auto service = MLT_FILTER_SERVICE(filter);
    const auto profile = mlt_service_profile(service);
    const double fps = profile && profile->frame_rate_den > 0 ? mlt_profile_fps(profile) : 25.;
    const int frameIndex = int(mlt_filter_get_position(filter, frame));
    const int length = std::max(1, int(mlt_filter_get_length2(filter, frame)));
    const int clipIn = int(mlt_filter_get_in(filter));
    Motion motion;
    Animation animation;
    bool outgoing = false;
    double shutter = 1., split = 1.;
    QRectF crop;
    Key key;
    mlt_service_lock(service);
    if constexpr (tool == Tool::Animation) {
        animation = readAnimation(props);
        motion = motionAt(animation, frameIndex, length, fps);
    } else if constexpr (tool == Tool::Camera) {
        const char *role = mlt_properties_get(props, "native_event_role");
        outgoing = role && std::strcmp(role, "outgoing") == 0;
        const double start = mlt_properties_get_double(props, "native_curve_start");
        const double end = mlt_properties_get_double(props, "native_curve_end");
        const int frames = mlt_properties_get_int(props, "native_event_frames");
        const int span = (frames > 0 ? frames : length) - 1;
        const int offset = outgoing && frames > 0 ? std::max(0, length - frames) : 0;
        const int local = frameIndex - offset - mlt_properties_get_int(props, "native_reference_source_in");
        const double t = span > 0 ? std::clamp(double(local) / span, 0., 1.) : (outgoing ? 1. : 0.);
        const double at = start + (end - start) * t;
        motion.preset = Preset(mlt_properties_get_int(props, "camera_preset"));
        motion.progress = outgoing ? 1. - at : at;
        shutter = mlt_properties_get_double(props, "motion_blur") / 100.;
        split = mlt_properties_get_double(props, "color_split") / 100.;
    } else if constexpr (tool == Tool::Zoom) {
        crop = readZoom(props).crop(clipIn + frameIndex, clipIn, length, fps);
    } else {
        key = readKey(props);
    }
    mlt_service_unlock(service);
    // Let MLT keep the original format throughout the hold. Do not incur an
    // extra RGB conversion or lose precision when the transform is inactive.
    if ((tool == Tool::Animation && motion.preset == Preset::None) || (tool == Tool::Zoom && crop.width() >= 1.) ||
        (tool == Tool::Camera && (!isCamera(motion.preset) || motion.progress >= 1.))) {
        return mlt_frame_get_image(frame, image, format, width, height, writable);
    }
    *format = mlt_image_rgba;
    const int error = mlt_frame_get_image(frame, image, format, width, height, 0);
    if (error || !*image || *format != mlt_image_rgba || *width <= 0 || *height <= 0 ||
        *width > std::numeric_limits<int>::max() / 4 / *height) {
        return error ? error : 1;
    }
    const QImage input(static_cast<const uint8_t *>(*image), *width, *height, *width * 4, QImage::Format_RGBA8888);
    QImage output;
    if constexpr (tool == Tool::Animation) {
        const double aspect = profile && profile->sample_aspect_den > 0 ? mlt_profile_sar(profile) : 1.;
        output = animate(input, motion, animation.ease, aspect);
    } else if constexpr (tool == Tool::Camera) {
        const double aspect = profile && profile->sample_aspect_den > 0 ? mlt_profile_sar(profile) : 1.;
        output = cameraImage(input, motion.preset, motion.progress, outgoing ? CameraMode::Outgoing : CameraMode::Incoming, aspect, shutter, split);
    } else if constexpr (tool == Tool::Zoom) {
        output = zoomImage(input, crop);
    } else {
        output = keyImage(input, key);
    }
    output.convertTo(QImage::Format_RGBA8888);
    if (output.isNull()) {
        return 1;
    }
    const int bytes = *width * *height * 4;
    auto *pixels = static_cast<uint8_t *>(mlt_pool_alloc(bytes));
    if (!pixels) {
        return 1;
    }
    std::memcpy(pixels, output.constBits(), bytes);
    mlt_frame_set_image(frame, pixels, bytes, mlt_pool_release);
    *image = pixels;
    return 0;
}

template<Tool tool> mlt_frame process(mlt_filter filter, mlt_frame frame)
{
    mlt_frame_push_service(frame, filter);
    mlt_frame_push_get_image(frame, getImage<tool>);
    return frame;
}
} // namespace

extern "C" mlt_filter createClipTool(mlt_profile, mlt_service_type, const char *id, const void *)
{
    auto filter = mlt_filter_new();
    if (!filter) {
        return nullptr;
    }
    ClipTools::Parameters defaults;
    if (std::strcmp(id, "kdenlive_clip_animation") == 0) {
        filter->process = process<Tool::Animation>;
        defaults = ClipTools::parameters(ClipTools::Animation{});
    } else if (std::strcmp(id, "kdenlive_camera_motion") == 0) {
        filter->process = process<Tool::Camera>;
        defaults = {{QStringLiteral("camera_preset"), QString::number(int(ClipTools::Preset::PanLeft))},
                    {QStringLiteral("motion_blur"), QStringLiteral("100")}, {QStringLiteral("color_split"), QStringLiteral("100")},
                    {QStringLiteral("native_event_role"), QStringLiteral("incoming")}, {QStringLiteral("native_curve_start"), QStringLiteral("0")},
                    {QStringLiteral("native_curve_end"), QStringLiteral("1")}};
    } else if (std::strcmp(id, "kdenlive_smooth_zoom") == 0) {
        filter->process = process<Tool::Zoom>;
        defaults = ClipTools::parameters(ClipTools::Zoom{});
    } else {
        filter->process = process<Tool::Screen>;
        defaults = ClipTools::parameters(ClipTools::Key{});
    }
    for (auto it = defaults.cbegin(); it != defaults.cend(); ++it) {
        mlt_properties_set(MLT_FILTER_PROPERTIES(filter), it.key().toUtf8().constData(), it.value().toUtf8().constData());
    }
    return filter;
}

extern "C" mlt_properties clipToolMetadata(mlt_service_type, const char *id, void *)
{
    auto props = mlt_properties_new();
    mlt_properties_set(props, "identifier", id);
    mlt_properties_set(props, "title", std::strcmp(id, "kdenlive_clip_animation") == 0 ? "Clip Animation"
                                       : std::strcmp(id, "kdenlive_camera_motion") == 0 ? "Camera Motion"
                                       : std::strcmp(id, "kdenlive_smooth_zoom") == 0 ? "Zoom and Follow" : "Green Screen");
    mlt_properties_set(props, "version", "1.0");
    return props;
}
