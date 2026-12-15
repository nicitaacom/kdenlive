/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "cliptools/clipparameters.h"
#include "cliptools/objecttracker.h"
#include <QPainter>
#include <cmath>
#include <cstdio>
#include <cstdlib>

extern "C" mlt_filter createClipTool(mlt_profile, mlt_service_type, const char *, const void *);

namespace {
using namespace ClipTools;
void require(bool ok, const char *description)
{
    if (!ok) {
        std::fprintf(stderr, "Failed: %s\n", description);
        std::exit(1);
    }
}

QImage render(mlt_filter filter, const QImage &source, int position)
{
    auto input = source.convertToFormat(QImage::Format_RGBA8888);
    int w = input.width(), h = input.height();
    auto frame = mlt_frame_init(nullptr);
    mlt_frame_set_position(frame, position);
    auto props = MLT_FRAME_PROPERTIES(frame);
    mlt_properties_set_int(props, "width", w);
    mlt_properties_set_int(props, "height", h);
    mlt_properties_set_int(props, "format", mlt_image_rgba);
    auto *data = input.bits();
    mlt_frame_set_image(frame, data, int(input.sizeInBytes()), nullptr);
    mlt_filter_process(filter, frame);
    mlt_image_format format = mlt_image_rgba;
    require(mlt_frame_get_image(frame, &data, &format, &w, &h, 0) == 0 && data && format == mlt_image_rgba, "rendered RGBA image");
    const auto output = QImage(data, w, h, QImage::Format_RGBA8888).copy();
    mlt_frame_close(frame);
    return output;
}

void configure(mlt_filter filter, const Parameters &params)
{
    for (auto it = params.cbegin(); it != params.cend(); ++it) {
        mlt_properties_set(MLT_FILTER_PROPERTIES(filter), it.key().toUtf8().constData(), it.value().toUtf8().constData());
    }
}

QImage sample(int x, int y)
{
    QImage image(160, 90, QImage::Format_RGBA8888);
    image.fill(QColor(23, 182, 38));
    QPainter painter(&image);
    painter.fillRect(x - 9, y - 9, 18, 18, QColor(210, 41, 52));
    painter.fillRect(x - 4, y - 6, 5, 6, QColor(249, 218, 93));
    painter.fillRect(x, y, 4, 6, QColor(57, 48, 65));
    painter.end();
    return image;
}

void checkMotion(mlt_filter filter)
{
    QImage badge(160, 90, QImage::Format_RGBA8888);
    badge.fill(Qt::transparent);
    QPainter painter(&badge);
    painter.fillRect(60, 25, 40, 40, QColor(224, 90, 158, 170));
    painter.end();
    mlt_filter_set_in_and_out(filter, 31, 130);
    for (int i = 1; i < int(Preset::Count); ++i) {
        Animation animation{Preset(i), Preset(i), 400, 400, Ease::Natural, AnimationTiming::Separate};
        configure(filter, parameters(animation));
        for (auto ease : {Ease::Natural, Ease::Smooth, Ease::Linear}) {
            animation.ease = ease;
            configure(filter, parameters(animation));
            require(render(filter, badge, 77) == badge, "unmodified hold frame");
            for (int step = 1; step <= 10; ++step) {
                const auto departure = motionAt(animation, 99 - step, 100, 25);
                const auto arrival = motionAt(animation, step, 100, 25);
                require(render(filter, badge, 130 - step) == animate(badge, departure, ease).convertToFormat(badge.format()), "exit after seeking");
                require(render(filter, badge, 31 + step) == animate(badge, arrival, ease).convertToFormat(badge.format()), "entrance after seeking");
            }
            require(render(filter, badge, 34) != badge, "preset transforms the image");
        }
        QImage first = render(filter, badge, 31);
        require(first == render(filter, badge, 130), "identical first and last frame");
        for (int y = 0; y < first.height(); ++y) {
            for (int x = 0; x < first.width(); ++x) {
                require(first.pixelColor(x, y).alpha() == 0, "transparent at both ends");
            }
        }
    }
    Animation pan{Preset::PanLeft, Preset::PanLeft, 1000, 1000, Ease::Natural, AnimationTiming::Separate};
    configure(filter, parameters(pan));
    const auto overlay = render(filter, badge, 33);
    require(overlay.pixelColor(10, 45).alpha() > 0, "camera overlay enters at the edge");
    require(overlay.pixelColor(148, 45).alpha() == 0, "a transparent object has no mirrored duplicate");
    Animation slide{Preset::Right, Preset::Right, 400, 400, Ease::Linear, AnimationTiming::Separate};
    configure(filter, parameters(slide));
    auto halfway = render(filter, badge, 36);
    require(halfway.pixelColor(155, 45).alpha() == 170 && halfway.pixelColor(80, 45).alpha() == 0, "enters from right over transparent background");
    require(render(filter, badge, 125) == halfway, "returns to the right");
    require(motionAt(slide, 1, 3, 25).preset == Preset::None && motionAt(slide, 0, 1, 60).preset == Preset::None, "short clips stay visible");
    slide.out = Preset::Left;
    configure(filter, parameters(slide));
    require(render(filter, badge, 125).pixelColor(4, 45).alpha() == 170, "independent exit direction");
    require(motionAt(slide, 12, 180, 60).progress == .5, "durations use project fps");
    slide.outMs = 800;
    require(motionAt(slide, 5, 100, 25).progress == .5 && motionAt(slide, 89, 100, 25).progress == .5, "independent durations");
    require(motionAt(slide, 4, 13, 25).preset == Preset::None, "short independent effects keep one fully visible frame");
    slide.in = Preset::None;
    require(motionAt(slide, 0, 100, 25).preset == Preset::None, "exit alone does not affect the entrance");
}

void checkComboTiming(mlt_filter filter)
{
    for (int id = 1; id < int(Preset::Count); ++id) {
        Animation combo{Preset(id), Preset(id), 500, 500, Ease::Natural, AnimationTiming::FitClip};
        for (const int length : {3, 4, 35, 36, 99, 100, 125, 200, 230, 601}) {
            const int turn = (length - 1) / 2;
            const auto range = motionRange(combo, length, 60.);
            require(range.inEnd == turn && range.outStart == turn && range.outEnd == length - 1, "Combo adjusts to the whole cut");
            double previous = -1.;
            for (int frame = 0; frame < length; ++frame) {
                const auto motion = motionAt(combo, frame, length, 60.);
                require(motion.preset == (frame == turn ? Preset::None : Preset(id)), "exactly one frame at the turn");
                require(motion.outgoing == (frame > turn), "exit begins on the next frame");
                require(frame <= turn ? motion.progress > previous : motion.progress < previous, "continuous motion on both sides");
                previous = motion.progress;
            }
            require(previous == 0., "exit completes at the end of the clip");
        }
        require(motionAt(combo, 0, 1, 25.).preset == Preset::None && motionAt(combo, 1, 2, 25.).preset == Preset::None, "tiny cuts stay visible");
    }
    for (const auto side : {Preset::Left, Preset::Right, Preset::Top, Preset::Bottom}) {
        const Animation combo{side, side, 500, 500, Ease::Natural, AnimationTiming::FitClip};
        // A 3 s 49 f cut at 60 fps should visibly reverse, including on an
        // object with only a few hundred pixels of travel.
        constexpr int length = 230, turn = 114;
        const auto before = motionAt(combo, turn - 1, length, 60.).sample(combo.ease);
        const auto after = motionAt(combo, turn + 1, length, 60.).sample(combo.ease);
        require(before.degrees * after.degrees < 0., "the bank reverses as soon as the object turns");
        require(before.offset.manhattanLength() > .0005 && after.offset.manhattanLength() > .0005, "no stationary frames next to the turn");
        for (const int frame : {turn - 12, turn + 12}) {
            const auto motion = motionAt(combo, frame, length, 60.);
            const auto state = motion.sample(combo.ease);
            require(state.offset.manhattanLength() > .02, "long slides carry travel through the final fifth of a second");
            require(motion.sample(Ease::Smooth).offset.manhattanLength() > .02, "Smooth also keeps moving into the turn");
            require(motion.sample(Ease::Linear).offset.manhattanLength() == 1. - motion.progress, "Linear retains constant speed");
            require(state.degrees == pose(side, motion.progress, combo.ease, motion.outgoing).degrees, "long slides keep the reference tilt");
        }
    }

    // Older projects had only two equal presets and durations. Reopening
    // should remove the hold without changing explicitly independent effects.
    Animation slide{Preset::Left, Preset::Left, 680, 680};
    mlt_filter_set_in_and_out(filter, 31, 155);
    auto props = MLT_FILTER_PROPERTIES(filter);
    configure(filter, parameters(slide));
    mlt_properties_clear(props, "animation_timing");
    require(readAnimation(props).effectiveTiming() == AnimationTiming::FitClip, "legacy Combo");
    const auto badge = sample(80, 45);
    for (int frame : {62, 63, 61, 110, 0, 124, 24, 63}) {
        const auto motion = motionAt(slide, frame, 125, 25.);
        const auto result = render(filter, badge, 31 + frame);
        require(result == animate(badge, motion, slide.ease).convertToFormat(badge.format()), "preview and MLT agree after seeking");
        require((result == badge) == (frame == 62), "no rendered hold around the turn");
    }
    slide.outMs = 720;
    require(slide.effectiveTiming() == AnimationTiming::Separate, "legacy unequal durations stay separate");
    slide.outMs = slide.inMs;
    slide.out = Preset::Right;
    require(slide.effectiveTiming() == AnimationTiming::Separate, "legacy unequal presets stay separate");
    slide.out = slide.in;
    slide.timing = AnimationTiming::Separate;
    configure(filter, parameters(slide));
    require(readAnimation(props).effectiveTiming() == AnimationTiming::Separate && render(filter, badge, 31 + 63) == badge,
            "independent In and Out keep their hold even with matching settings");
    slide.timing = AnimationTiming::PerSide;
    configure(filter, parameters(slide));
    const auto timed = motionRange(readAnimation(props), 125, 25.);
    require(timed.inEnd == 17 && timed.outStart == 17 && timed.outEnd == 34, "manual duration is applied to each leg");
    require(render(filter, badge, 48) == badge && render(filter, badge, 49) != badge, "manual duration returns immediately");
    require(render(filter, badge, 65) == render(filter, badge, 155) && render(filter, badge, 155).pixelColor(80, 45).alpha() == 0,
            "a shorter Combo stays offscreen after exiting");
    const auto shortened = motionRange(slide, 14, 30000. / 1001.);
    require(shortened.inEnd == shortened.outStart && shortened.outEnd == 13, "an overlong Combo compresses to fit");
}

void checkObjectMotion(mlt_filter filter)
{
    const auto natural = Ease::Natural;
    for (auto preset : {Preset::Left, Preset::Right, Preset::WhooshLeft, Preset::WhooshRight}) {
        for (auto ease : {Ease::Natural, Ease::Smooth, Ease::Linear}) {
            const Animation pass{preset, preset, 1500, 1500, ease, AnimationTiming::PerSide};
            for (int frame = 0; frame <= 180; ++frame) {
                require(motionAt(pass, frame, 300, 60.).sample(ease).scale == 1., "horizontal passes keep the original size throughout both legs");
            }
        }
    }
    for (bool out : {false, true}) {
        const auto left = pose(Preset::Left, .25, natural, out);
        const auto right = pose(Preset::Right, .25, natural, out);
        const auto up = pose(Preset::Bottom, .25, natural, out);
        const auto down = pose(Preset::Top, .25, natural, out);
        require(left.offset.x() < -.24 && left.offset.x() == -right.offset.x(), "left and right share travel");
        require(left.degrees == -right.degrees && (out ? left.degrees < -2 : left.degrees > 2), "bank in the direction of travel");
        require(up.offset.y() == right.offset.x() && down.offset.y() == -up.offset.y() && up.degrees == -down.degrees, "vertical banking");
    }
    require(pose(Preset::ZoomIn, .6, natural).scale > 1.05 && pose(Preset::ZoomIn, .83, natural).scale < 1., "zoom overshoot and correction");
    require(pose(Preset::ZoomOut, .58, natural).scale < .95 && pose(Preset::ZoomOut, .83, natural).scale > 1., "inverse zoom settles");
    require(pose(Preset::Pop, .405, natural).scale > 1.12 && pose(Preset::Pop, .64, natural).scale < .97, "pop rebounds");
    require(pose(Preset::WhooshLeft, .54, natural).offset.x() > .04 && pose(Preset::WhooshRight, .54, natural).offset.x() < -.04, "whoosh crosses its mark");
    require(pose(Preset::Spin, .58, natural).degrees > 6 && pose(Preset::Spin, .81, natural).degrees < 0, "spin follows through");
    require(pose(Preset::Rise, .56, natural).offset.y() < -.01 && pose(Preset::Swing, .4, natural).degrees > 9, "rise and swing settle past center");
    require(pose(Preset::Bounce, .55, natural).offset.y() < -.15 && pose(Preset::Bounce, .4, natural).scale < 1., "impact and rebound");

    // The icon is close to the left edge, far from the centre of its frame.
    // The reference reaches x=222 on frame 4, rests at x=370 on 17 and
    // returns with the opposite tilt. Test the actual MLT output at half size.
    QImage icon(960, 540, QImage::Format_RGBA8888);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.fillRect(7, 168, 178, 178, QColor(75, 120, 221));
    painter.end();
    mlt_filter_set_in_and_out(filter, 0, 35);
    configure(filter, parameters(Animation{Preset::Left, Preset::Left, 680, 720, Ease::Natural, AnimationTiming::FitClip}));
    auto edge = [](const QImage &frame, int y, int alpha = 128) {
        for (int x = frame.width() - 1; x >= 0; --x) {
            if (frame.pixelColor(x, y).alpha() >= alpha) return x + 1;
        }
        return 0;
    };
    const auto in = render(filter, icon, 4);
    const auto out = render(filter, icon, 32);
    require(std::abs(edge(in, 257) - 111) <= 1, "arrival matches the reference edge");
    require(std::abs(edge(out, 257) - 107) <= 1, "departure matches the reference edge");
    require(edge(in, 192) > edge(in, 321) + 3 && edge(out, 192) + 3 < edge(out, 321), "opposite tilt on exit in the rendered frame");
    require(edge(in, 257, 32) - edge(in, 257, 220) > 7, "fast entrance blurs across a continuous range");
    require(edge(out, 257, 32) - edge(out, 257, 220) < 3, "exit stays sharp");
    require(render(filter, icon, 17) == icon, "exact resting pose even without a hold");
    // Measure the visible edges, including the shutter, on a much longer
    // journey. A small subject should never swell as it enters the frame.
    QImage badge(960, 180, QImage::Format_RGBA8888);
    badge.fill(Qt::transparent);
    QPainter badgePainter(&badge);
    badgePainter.fillRect(400, 50, 160, 80, Qt::white);
    badgePainter.end();
    for (auto side : {Preset::Left, Preset::Right}) {
        configure(filter, parameters(Animation{side, side, 680, 720, natural, AnimationTiming::FitClip}));
        for (int frame : {4, 9, 17, 26, 32}) {
            const auto result = render(filter, badge, frame);
            int solid = 0, visible = 0;
            for (int x = 0; x < result.width(); ++x) {
                const int alpha = result.pixelColor(x, 90).alpha();
                solid += alpha >= 128;
                visible += alpha > 0;
            }
            require(std::abs(solid - 160) <= 1 && visible <= 174, "rendered slide preserves width through entry, turn and exit");
        }
    }
    const auto zoom = animate(icon, {Preset::ZoomIn, .60, .05}, natural);
    require(std::abs(edge(zoom, 257) - 190) <= 1 && zoom.pixelColor(4, 257).alpha() > 0, "zoom around visible content");
    require(animate(icon, {Preset::Left, .45, .05}, natural).pixelColor(500, 257).alpha() == 0, "transparent padding remains clear");
}

void checkCamera(mlt_filter filter)
{
    const auto source = sample(70, 32);
    mlt_filter_set_in_and_out(filter, 31, 55);
    for (int id = int(Preset::PanLeft); id < int(Preset::Count); ++id) {
        const auto preset = Preset(id);
        // About six final frames of a one-second move at 60 fps. Include
        // rotation as the displacement of a corner of a 1080p image.
        auto distanceToRest = [preset](double time) {
            const auto pose = cameraPose(preset, time, false);
            return std::hypot(1920 * pose.offset.x(), 1080 * pose.offset.y()) + 19.2 * std::abs(pose.degrees);
        };
        double remaining = distanceToRest(.85);
        double step = remaining;
        for (int frame = 35; frame <= 40; ++frame) {
            const double next = distanceToRest(frame / 40.);
            require(next < remaining && remaining - next < step, "camera slows on each final frame without a pause or bounce");
            step = remaining - next;
            remaining = next;
        }
        require(step < .15 && remaining == 0., "final camera correction is subpixel");
        for (bool outgoing : {true, false}) {
            configure(filter, {{"camera_preset", QString::number(id)}, {"native_event_role", outgoing ? "outgoing" : "incoming"}});
            for (int frame = 0; frame <= 24; ++frame) {
                const auto image = render(filter, source, outgoing ? 55 - frame : 31 + frame);
                const double time = outgoing ? 1. - (24 - frame) / 24. : frame / 24.;
                const auto mode = outgoing ? CameraMode::Outgoing : CameraMode::Incoming;
                if (image != cameraImage(source, preset, time, mode).convertToFormat(source.format())) {
                    std::fprintf(stderr, "Preset %d, outgoing %d, frame %d\n", id, outgoing, frame);
                    require(false, "camera preview and MLT agree");
                }
                if (frame == 24) require(image == source, "camera settles exactly");
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 0; x < image.width(); ++x) {
                        if (image.constScanLine(y)[4 * x + 3] != 255) {
                            std::fprintf(stderr, "Preset %d, outgoing %d, frame %d at %d,%d, alpha %d\n", id, outgoing, frame, x, y,
                                         image.constScanLine(y)[4 * x + 3]);
                            require(false, "no holes along reflected edges");
                        }
                    }
                }
            }
        }
    }
    const auto dip = cameraPose(Preset::PanLeft, .292, false);
    const auto peak = cameraPose(Preset::PanLeft, .458, false);
    const auto rebound = cameraPose(Preset::PanLeft, .708, false);
    require(dip.offset.y() > .04 && peak.offset.x() > .024 && rebound.offset.y() < -.016, "horizontal drift and rebound");
    require(peak.offset.x() == -cameraPose(Preset::PanRight, .458, false).offset.x(), "opposite pan mirrors the path");
    require(cameraPose(Preset::PanUp, .577, false).offset.x() < -.026 && cameraPose(Preset::PanDown, .673, false).offset.y() > .036, "vertical return arc");
    require(cameraPose(Preset::RollRight, 0, true).degrees > 38 && cameraPose(Preset::RollRight, 0, false).degrees < -53, "roll across the cut");
    configure(filter, {{"camera_preset", "15"}, {"native_event_role", "incoming"}, {"native_curve_start", "0.5"}, {"native_curve_end", "1"}});
    require(render(filter, source, 31) == cameraImage(source, Preset::PanLeft, .5, CameraMode::Incoming).convertToFormat(source.format()), "split preserves arrival progress");
    require(cameraImage(source, Preset::PanUp, .025, CameraMode::Incoming, 1, 0, 0) != cameraImage(source, Preset::PanUp, .025, CameraMode::Incoming),
            "shutter and color are adjustable");

    configure(filter, {{"native_curve_start", "0"}, {"native_event_frames", "7"}, {"native_event_role", "outgoing"}});
    require(render(filter, source, 45) == source, "short departure leaves the first frames alone");
    require(render(filter, source, 52) == cameraImage(source, Preset::PanLeft, .5, CameraMode::Outgoing).convertToFormat(source.format()),
            "short departure ends at the cut");

    // At a two-frame cut each half consists of just the frame next to the cut.
    // Neither a one-frame span nor a non-zero source in-point should skip it.
    mlt_filter_set_in_and_out(filter, 107, 107);
    for (bool outgoing : {true, false}) {
        configure(filter, {{"native_curve_start", "0"}, {"native_event_frames", "1"}, {"native_event_role", outgoing ? "outgoing" : "incoming"}});
        const auto mode = outgoing ? CameraMode::Outgoing : CameraMode::Incoming;
        const auto expected = cameraImage(source, Preset::PanLeft, 0, mode).convertToFormat(source.format());
        require(render(filter, source, 107) == expected, "single-frame cut uses the near side of the motion");
    }

    // Odd dimensions, non-square pixels and a translucent layer make gaps
    // or double-exposed seams between mirrored tiles easy to detect.
    QImage portrait(73, 129, QImage::Format_ARGB32_Premultiplied);
    portrait.fill(QColor(48, 170, 212, 170));
    for (int id = int(Preset::PanLeft); id < int(Preset::Count); ++id) {
        for (auto mode : {CameraMode::Incoming, CameraMode::Outgoing}) {
            for (double t : {0., .082, .27, .5, .76, .95}) {
                const auto image = cameraImage(portrait, Preset(id), t, mode, 4. / 3.);
                require(image.size() == portrait.size(), "portrait camera move preserves frame dimensions");
                for (int y = 0; y < image.height(); ++y) {
                    const auto *pixels = reinterpret_cast<const QRgb *>(image.constScanLine(y));
                    for (int x = 0; x < image.width(); ++x) {
                        require(qAbs(qAlpha(pixels[x]) - 170) <= 1, "portrait camera move preserves translucent edges");
                    }
                }
            }
        }
    }
}

void checkZoom(mlt_filter filter)
{
    Zoom zoom;
    zoom.inMs = zoom.outMs = 400;
    zoom.path = {{31, {.25, .5}}, {91, {.75, .5}}};
    const auto image = sample(40, 45);
    mlt_filter_set_in_and_out(filter, 31, 91);
    configure(filter, parameters(zoom));
    require(zoom.path == decodePath(encodePath(zoom.path)), "path round trip");
    require(decodePath("[[], [-1,0,1],[9,\"x\",1]]").isEmpty(), "ignore broken paths");
    require(focusAt(zoom.path, 61) == QPointF(.5, .5), "interpolated path");
    require(render(filter, image, 31) == image && render(filter, image, 91) == image, "unzoomed endpoints at trimmed in/out");
    require(render(filter, image, 41) == zoomImage(image, zoom.crop(41, 31, 61, 25)).convertToFormat(image.format()), "preview and rendered focus agree");
    require(render(filter, image, 41).pixelColor(80, 45).red() > 150, "zoom follows subject near edge");
    zoom.first = 40;
    zoom.last = 70;
    zoom.path = {{40, {1, 1}}};
    configure(filter, parameters(zoom));
    require(render(filter, image, 39) == image && render(filter, image, 71) == image, "outside custom range");
    require(render(filter, image, 52).pixelColor(80, 45).red() < 50, "updated focus is used");
    require(zoom.crop(52, 31, 61, 25) == QRectF(.5, .5, .5, .5), "no empty edges");
    zoom.first = zoom.last = -1;
    zoom.inMs = zoom.outMs = 0;
    zoom.path = {{31, {.2, .4}}, {50, {.45, .6}}, {70, {.65, .5}}, {91, {.8, .4}}};
    require(zoom.crop(50, 31, 61, 25) == zoom.crop(50, 45, 28, 25), "trims keep focus points in source time");
    for (int i = 32; i < 91; ++i) {
        require(focusAt(zoom.path, i - 1).x() <= focusAt(zoom.path, i).x(), "smooth path does not overshoot");
    }
}

void checkKey(mlt_filter filter)
{
    auto image = sample(68, 45);
    image.setPixelColor(2, 4, QColor(255, 255, 255, 120));
    image.setPixelColor(3, 4, Qt::black);
    image.setPixelColor(4, 4, QColor(16, 95, 18));
    image.setPixelColor(5, 4, QColor(12, 65, 220));
    image.setPixelColor(6, 4, QColor(172, 210, 173));
    Key key;
    key.color = estimateScreen(image);
    require(key.color == sampleColor(image, {.2, .5}), "screen color from corners");
    configure(filter, parameters(key));
    const auto result = render(filter, image, 0);
    require(result == keyImage(image, key), "preview and rendered key agree");
    require(!result.pixelColor(4, 4).alpha() && !result.pixelColor(34, 24).alpha(), "lit and shadowed green removed");
    require(result.pixelColor(2, 4).alpha() == 120 && result.pixelColor(3, 4).alpha() == 255, "existing alpha and black retained");
    require(result.pixelColor(66, 45) == image.pixelColor(66, 45), "foreground unchanged");
    require(result.pixelColor(6, 4).alpha() == 255 && result.pixelColor(6, 4).green() < 210, "green spill removed without erasing the foreground");
    require(keyImage(image, key, true).pixelColor(68, 45) == Qt::white, "white foreground matte");
    key.shrink = 100;
    require(keyImage(image, key).pixelColor(59, 45).alpha() == 0, "edge cleanup trims mask");
    key.color = Qt::blue;
    configure(filter, parameters(key));
    require(!render(filter, image, 0).pixelColor(5, 4).alpha(), "blue screen");
}

void checkTracker()
{
    ObjectTracker tracker;
    require(tracker.start(sample(41, 38), {31 / 160., 28 / 90., 20 / 160., 20 / 90.}), "start tracking textured box");
    for (int i = 1; i < 21; ++i) {
        require(tracker.advance(sample(41 + 4 * i, 38 + i)), "track moving object");
        require(std::abs(160 * tracker.center().x() - (41 + 4 * i)) < 1 && std::abs(90 * tracker.center().y() - (38 + i)) < 1, "follow path");
    }
    QImage blank(160, 90, QImage::Format_RGB32);
    blank.fill(QColor(23, 182, 38));
    require(!tracker.advance(blank), "stop on lost object");
    require(!tracker.start(blank, {.3, .2, .2, .3}), "reject uniform selection");

    // At preview resolution a regular grid can completely miss a small
    // horizontal displacement on a graphic with broad flat colour bands.
    auto badge = [](int frame) {
        QImage image(480, 270, QImage::Format_RGB32);
        image.fill(QColor(10, 158, 35));
        QPainter paint(&image);
        paint.translate(86 + qRound(2.3 * frame), 120 + qRound(32 * std::sin(frame / 16.)));
        paint.fillRect(-36, -32, 72, 64, QColor(255, 91, 56));
        paint.fillRect(-29, -25, 58, 50, QColor(255, 218, 91));
        paint.fillRect(-22, -18, 44, 36, QColor(255, 91, 56));
        paint.fillRect(-6, -10, 12, 20, QColor(24, 35, 67));
        paint.end();
        return image;
    };
    const QRectF box(39.4 / 480., 80.4 / 270., 90. / 480., 80. / 270.);
    require(tracker.start(badge(0), box), "start tracking a flat graphic");
    for (int i = 1; i < 125; ++i) {
        require(tracker.advance(badge(i)), "keep tracking the moving graphic");
        const auto displacement = tracker.center() - box.center();
        require(std::abs(displacement.x() * 480 - qRound(2.3 * i)) < .6 &&
                    std::abs(displacement.y() * 270 - qRound(32 * std::sin(i / 16.))) < .6,
                "retain the selected point when edges fall between grid samples");
    }
}
} // namespace

int main()
{
    mlt_factory_init(nullptr);
    auto profile = mlt_profile_init("atsc_1080p_25");
    require(profile != nullptr, "project profile");
    auto create = [&](const char *id) {
        auto filter = createClipTool(profile, mlt_service_filter_type, id, nullptr);
        require(filter != nullptr, "native filter");
        mlt_service_set_profile(MLT_FILTER_SERVICE(filter), profile);
        return filter;
    };
    auto animation = create("kdenlive_clip_animation");
    auto camera = create("kdenlive_camera_motion");
    auto zoom = create("kdenlive_smooth_zoom");
    auto screen = create("kdenlive_green_screen");
    checkMotion(animation);
    checkComboTiming(animation);
    checkObjectMotion(animation);
    checkCamera(camera);
    checkZoom(zoom);
    checkKey(screen);
    checkTracker();
    mlt_filter_close(animation);
    mlt_filter_close(camera);
    mlt_filter_close(zoom);
    mlt_filter_close(screen);
    mlt_profile_close(profile);
    mlt_factory_close();
    std::puts("Clip animation, focus, tracking and keying checks passed.");
    return 0;
}
