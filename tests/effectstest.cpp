/*
    SPDX-FileCopyrightText: 2017-2019 Nicolas Carion <french.ebook.lover@gmail.com>
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/
#include "catch.hpp"
#include "test_utils.hpp"
// test specific headers
#include "doc/docundostack.hpp"
#include "doc/kdenlivedoc.h"

#include "assets/keyframes/model/keyframemodellist.hpp"
#include "assets/model/assetcommand.hpp"
#include "cliptools/animationpanel.h"
#include "cliptools/clipparameters.h"
#include "cliptools/cliptool.h"
#include "cliptools/transformedit.h"
#include "cliptools/transitionduration.h"
#include "core.h"
#include "effects/effectsrepository.hpp"
#include "effects/effectstack/model/effectitemmodel.hpp"
#include "effects/effectstack/model/effectstackmodel.hpp"
#include "effects/effectstack/model/nativepresetanimation.hpp"
#include "timeline2/view/timelinecontroller.h"

#include <QAbstractButton>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTabBar>

QString anEffect;
TEST_CASE("Effects stack", "[Effects]")
{
    // Create timeline
    auto binModel = pCore->projectItemModel();
    std::shared_ptr<DocUndoStack> undoStack = std::make_shared<DocUndoStack>(nullptr);

    // Here we do some trickery to enable testing.
    // We mock the project class so that the undoStack function returns our undoStack
    KdenliveDoc document(undoStack);

    pCore->projectManager()->testSetDocument(&document);
    QDateTime documentDate = QDateTime::currentDateTime();
    KdenliveTests::updateTimeline(false, QString(), QString(), documentDate, 0);
    auto timeline = document.getTimeline(document.uuid());
    pCore->projectManager()->testSetActiveTimeline(timeline);

    // Create a request
    int tid1;
    REQUIRE(timeline->requestTrackInsertion(-1, tid1));

    // Create clip
    QString binId = KdenliveTests::createProducer(pCore->getProjectProfile(), "red", binModel);
    int cid1;
    REQUIRE(timeline->requestClipInsertion(binId, tid1, 100, cid1));
    std::shared_ptr<ProjectClip> clip = binModel->getClipByBinID(binId);

    auto model = clip->getEffectStack();

    REQUIRE(model->checkConsistency());
    REQUIRE(model->rowCount() == 0);

    // Check whether repo works
    QVector<QPair<QString, QString>> effects = EffectsRepository::get()->getNames();
    REQUIRE(!effects.isEmpty());

    anEffect = QStringLiteral("sepia"); // effects.first().first;

    REQUIRE(!anEffect.isEmpty());

    SECTION("Either side of a video cut identifies the same transition")
    {
        TimelineController controller(nullptr);
        controller.setModel(timeline);
        const int cut = timeline->getClipPosition(cid1) + timeline->getClipPlaytime(cid1);
        int next;
        REQUIRE(timeline->requestClipInsertion(binId, tid1, cut, next));
        CHECK(controller.transitionCuts(cid1) == QList<int>{next});
        CHECK(controller.transitionCuts(next) == QList<int>{next});
        CHECK(controller.cutTransitionAt(tid1, cut - .5, 1.) == next);
        CHECK(controller.cutTransitionAt(tid1, cut, 1.) == next);
        CHECK(controller.cutTransitionAt(tid1, cut + .5, 1.) == next);
        CHECK(controller.cutTransitionAt(tid1, cut + 2., 1.) == -1);
        CHECK(controller.cutTransitionAt(-1, cut, 1.) == -1);
        timeline->setTrackLockedState(tid1, true);
        CHECK(controller.cutTransitionAt(tid1, cut, 1.) == -1);
        timeline->setTrackLockedState(tid1, false);
        const int end = cut + timeline->getClipPlaytime(next);
        int last;
        REQUIRE(timeline->requestClipInsertion(binId, tid1, end, last));
        const QList<int> both{next, last};
        CHECK(controller.transitionCuts(next) == both);
        CHECK(controller.cutTransitionAt(tid1, cut + .5, end - cut) == next);
        CHECK(controller.cutTransitionAt(tid1, end - .5, end - cut) == last);
        REQUIRE(timeline->requestClipMove(next, tid1, end + timeline->getClipPlaytime(last) + 1));
        CHECK(controller.transitionCuts(next).isEmpty());
        CHECK(controller.cutTransitionAt(tid1, cut, 1.) == -1);
    }

    SECTION("Paired native transition fits the cut and undoes atomically")
    {
        const int cut = 100 + timeline->getClipPlaytime(cid1);
        REQUIRE(timeline->getClipPlaytime(cid1) > 15);
        int incoming;
        REQUIRE(timeline->requestClipInsertion(binId, tid1, cut, incoming));
        REQUIRE(timeline->getClipPlaytime(incoming) > 15);
        const QString outId = QStringLiteral("native.transition.18709a02-705f-4e45-b4b7-e1d01ea36578");
        const QString inId = QStringLiteral("native.transition.80972334-1476-4e39-8f92-d515a72d12de");
        Fun undo = []() { return true; };
        Fun redo = []() { return true; };
        int inSegment = -1;
        REQUIRE(TimelineFunctions::requestCutTransition(timeline, cid1, incoming, outId, inId, undo, redo, &inSegment));
        const int outSegment = timeline->getClipByPosition(tid1, cut - 1);
        REQUIRE(inSegment == timeline->getClipByPosition(tid1, cut));
        CHECK(timeline->getClipPlaytime(outSegment) == 15);
        CHECK(timeline->getClipPlaytime(inSegment) == 15);
        CHECK(timeline->getClipEffectStackModel(outSegment)->rowCount() == 2);
        CHECK(timeline->getClipEffectStackModel(inSegment)->rowCount() == 2);
        pCore->pushUndo(undo, redo, QStringLiteral("Add transition"));
        undoStack->undo();
        CHECK(timeline->getClipByPosition(tid1, cut - 1) == cid1);
        CHECK(timeline->getClipByPosition(tid1, cut) == incoming);
        CHECK(timeline->getClipEffectStackModel(cid1)->rowCount() == 0);
        CHECK(timeline->getClipEffectStackModel(incoming)->rowCount() == 0);
        undoStack->redo();
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut - 1)) == 15);
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut)) == 15);
        CHECK(timeline->getClipEffectStackModel(timeline->getClipByPosition(tid1, cut))->rowCount() == 2);
    }

    SECTION("Camera transitions preserve the cut and scale both halves to the requested duration")
    {
        const QString outId = QStringLiteral("camera.pan-left.out");
        const QString inId = QStringLiteral("camera.pan-left.in");
        const auto catalog = EffectsRepository::get()->cutTransitions();
        REQUIRE(catalog.size() > 6);
        CHECK(catalog[0].outgoingId == outId);
        CHECK(catalog[0].incomingId == inId);
        CHECK(catalog[0].frames == 33);
        CHECK(catalog[2].frames == 34);
        CHECK(catalog[4].frames == 27);
        CHECK(catalog[6].camera == 0);
        for (const auto &name : {"pan-left", "pan-right", "pan-up", "pan-down", "rotate-left", "rotate-right"}) {
            for (const auto &half : {"in", "out"}) {
                const auto id = QStringLiteral("camera.%1.%2").arg(QLatin1String(name), QLatin1String(half));
                REQUIRE(EffectsRepository::get()->exists(id));
                REQUIRE(EffectsRepository::get()->isGroup(id));
            }
        }
        const int cut = 100 + timeline->getClipPlaytime(cid1);
        int incoming;
        REQUIRE(timeline->requestClipInsertion(binId, tid1, cut, incoming));
        REQUIRE(timeline->getClipPlaytime(incoming) >= 16);
        Fun undo = [] { return true; };
        Fun redo = [] { return true; };
        int right = -1;
        REQUIRE(TimelineFunctions::requestCutTransition(timeline, cid1, incoming, outId, inId, undo, redo, &right, 20));
        const int left = timeline->getClipByPosition(tid1, cut - 1);
        CHECK(timeline->getClipPosition(right) == cut);
        CHECK(timeline->getClipPlaytime(left) == 5);
        CHECK(timeline->getClipPlaytime(right) == 15);
        for (int id : {left, right}) {
            const auto stack = timeline->getClipEffectStackModel(id);
            REQUIRE(stack->rowCount() == 1);
            const auto camera = std::static_pointer_cast<EffectItemModel>(stack->getEffectStackRow(0));
            CHECK(camera->getAssetId() == QStringLiteral("kdenlive_camera_motion"));
            CHECK(camera->filter().get_int("camera_preset") == 15);
            CHECK(camera->filter().get_int("native_event_frames") == timeline->getClipPlaytime(id));
            CHECK(QString::fromUtf8(camera->filter().get("native_event_role")) == (id == left ? QStringLiteral("outgoing") : QStringLiteral("incoming")));
        }
        {
            const auto stack = timeline->getClipEffectStackModel(right);
            const auto camera = std::static_pointer_cast<EffectItemModel>(stack->getEffectStackRow(0));
            int modelChanges = 0, childChanges = 0;
            QObject observer;
            QObject::connect(camera.get(), &AssetParameterModel::modelChanged, &observer, [&] {
                ++modelChanges;
                CHECK(camera->getOwnerId().type == KdenliveObjectType::TimelineClip);
            });
            QObject::connect(camera.get(), &AssetParameterModel::updateChildren, &observer, [&](const QStringList &names) {
                ++childChanges;
                CHECK(names.size() == 2);
                CHECK(camera->filter().get_int("motion_blur") == 75);
                CHECK(camera->filter().get_int("color_split") == 25);
            });
            camera->setParameters({{QStringLiteral("motion_blur"), 75}, {QStringLiteral("color_split"), 25}}, false);
            CHECK(modelChanges == 1);
            CHECK(childChanges == 1);
        }
        pCore->pushUndo(undo, redo, QStringLiteral("Camera pan"));
        undoStack->undo();
        CHECK(timeline->getClipByPosition(tid1, cut - 1) == cid1);
        CHECK(timeline->getClipByPosition(tid1, cut) == incoming);
        CHECK(timeline->getClipEffectStackModel(incoming)->rowCount() == 0);
        undoStack->redo();
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut - 1)) == 5);
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut)) == 15);
    }

    SECTION("Edit Camera Motion from either side in a single undo step")
    {
        using namespace ClipTools;
        const QString source = KdenliveTests::createProducer(pCore->getProjectProfile(), "blue", binModel, 320);
        int first, second;
        REQUIRE(timeline->requestClipInsertion(source, tid1, 1000, first));
        const int cut = 1000 + timeline->getClipPlaytime(first);
        REQUIRE(timeline->requestClipInsertion(source, tid1, cut, second));
        const int end = cut + timeline->getClipPlaytime(second);
        Fun undo = [] { return true; };
        Fun redo = [] { return true; };
        int right;
        REQUIRE(TimelineFunctions::requestCutTransition(timeline, first, second, QStringLiteral("camera.pan-left.out"),
                                                       QStringLiteral("camera.pan-left.in"), undo, redo, &right, 60));
        pCore->pushUndo(undo, redo, QStringLiteral("Add pan"));
        const int left = timeline->getClipByPosition(tid1, cut - 1);
        const int tail = timeline->getClipByPosition(tid1, end - 1);
        auto out = std::static_pointer_cast<EffectItemModel>(timeline->getClipEffectStack(left)->getEffectStackRow(0));
        auto in = std::static_pointer_cast<EffectItemModel>(timeline->getClipEffectStack(right)->getEffectStackRow(0));
        REQUIRE(cameraDurationFrames(in) == 60);
        const int start = undoStack->index();
        REQUIRE(setCameraDurationFrames(in, 120));
        CHECK(undoStack->index() == start + 1);
        CHECK(cameraDurationFrames(out) == 120);
        CHECK(timeline->getClipPlaytime(left) == 29);
        CHECK(timeline->getClipPlaytime(right) == 91);
        CHECK(timeline->getClipPosition(right) == cut);
        CHECK(timeline->getClipPosition(first) == 1000);
        CHECK(timeline->getClipPosition(tail) + timeline->getClipPlaytime(tail) == end);
        CHECK(timeline->getClipIn(right) == 0);
        CHECK(timeline->getClipIn(tail) == 91);
        CHECK(timeline->checkConsistency());
        undoStack->undo();
        CHECK(cameraDurationFrames(in) == 60);
        undoStack->redo();
        CHECK(cameraDurationFrames(out) == 120);
        REQUIRE(setCameraDurationFrames(out, 75));
        CHECK(cameraDurationFrames(in) == 75);
        CHECK(timeline->getClipPosition(right) == cut);
        CHECK(timeline->checkConsistency());
        CHECK_FALSE(setCameraDurationFrames(in, 1));
        CHECK_FALSE(setCameraDurationFrames(in, 2000));
        CHECK(cameraDurationFrames(in) == 75);
    }

    SECTION("An extremely short incoming shot borrows time from the outgoing shot")
    {
        const int cut = 100 + timeline->getClipPlaytime(cid1);
        int incoming;
        REQUIRE(timeline->requestClipInsertion(binId, tid1, cut, incoming));
        REQUIRE(timeline->requestItemResize(incoming, 3, true) == 3);
        Fun undo = [] { return true; };
        Fun redo = [] { return true; };
        int right = -1;
        REQUIRE(TimelineFunctions::requestCutTransition(timeline, cid1, incoming, QStringLiteral("camera.pan-up.out"),
                                                       QStringLiteral("camera.pan-up.in"), undo, redo, &right, 14));
        CHECK(timeline->getClipPlaytime(right) == 3);
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut - 1)) == 11);
        CHECK(timeline->getClipPosition(right) == cut);
        REQUIRE(undo());
    }

    SECTION("Paired native transition supports different outgoing and incoming durations")
    {
        const QString longBinId = KdenliveTests::createProducer(pCore->getProjectProfile(), "blue", binModel, 100);
        int outgoing;
        REQUIRE(timeline->requestClipInsertion(longBinId, tid1, 200, outgoing));
        const int cut = 200 + timeline->getClipPlaytime(outgoing);
        REQUIRE(timeline->getClipPlaytime(outgoing) > 45);
        int incoming;
        REQUIRE(timeline->requestClipInsertion(longBinId, tid1, cut, incoming));
        REQUIRE(timeline->getClipPlaytime(incoming) > 45);
        const QString outId = QStringLiteral("native.transition.a1c938de-4f58-4ab3-abd9-d986aaba68cf");
        const QString inId = QStringLiteral("native.transition.7b7cc980-5669-44c9-a142-ce84afa06957");
        Fun undo = []() { return true; };
        Fun redo = []() { return true; };
        int inSegment = -1;
        REQUIRE(TimelineFunctions::requestCutTransition(timeline, outgoing, incoming, outId, inId, undo, redo, &inSegment));
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut - 1)) == 30);
        CHECK(timeline->getClipPlaytime(inSegment) == 45);
        pCore->pushUndo(undo, redo, QStringLiteral("Add transition"));
        undoStack->undo();
        CHECK(timeline->getClipByPosition(tid1, cut - 1) == outgoing);
        CHECK(timeline->getClipByPosition(tid1, cut) == incoming);
        undoStack->redo();
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut - 1)) == 30);
        CHECK(timeline->getClipPlaytime(timeline->getClipByPosition(tid1, cut)) == 45);
    }

    SECTION("Create and delete effects")
    {
        REQUIRE(model->appendEffect(anEffect));
        REQUIRE(model->checkConsistency());
        REQUIRE(model->rowCount() == 1);

        REQUIRE(model->appendEffect(anEffect));
        REQUIRE(model->checkConsistency());
        REQUIRE(model->rowCount() == 2);

        undoStack->undo();
        REQUIRE(model->checkConsistency());
        REQUIRE(model->rowCount() == 1);
    }

    SECTION("Cancel Transform restores only the active edit")
    {
        using namespace ClipTools;
        const auto stack = timeline->getClipEffectStackModel(cid1);
        const int start = undoStack->index();
        REQUIRE(stack->appendEffect(TransformId, true));
        REQUIRE(stack->rowCount() == 1);
        auto transform = std::static_pointer_cast<EffectItemModel>(stack->getEffectStackRow(0));
        transform->prepareKeyframes();
        const auto rect = transform->getParamIndexFromName(QStringLiteral("rect"));
        const auto rotation = transform->getParamIndexFromName(QStringLiteral("rotation"));
        REQUIRE(rect.isValid());
        REQUIRE(rotation.isValid());
        const auto keys = transform->getKeyframeModel();
        const auto pos = GenTime(timeline->getClipIn(cid1), pCore->getCurrentFps());
        const auto changed = QStringLiteral("185 110 640 360 1");
        SECTION("Single and multiple parameter edits have independent undo")
        {
            AssetCommand single(transform, rect, changed);
            AssetCommand moved(transform, rect, QStringLiteral("195 105 640 360 1"));
            AssetMultiCommand combined(transform, {rect, rotation}, {changed, QStringLiteral("10")});
            CHECK(single.id() != combined.id());
            CHECK_FALSE(single.mergeWith(&combined));
            CHECK_FALSE(combined.mergeWith(&single));
            CHECK(single.mergeWith(&moved));
        }
        SECTION("A new transform and all its edits cancel together")
        {
            TransformEdit edit(transform, {cid1});
            REQUIRE(keys->updateKeyframe(pos, changed, -1, rect));
            REQUIRE(keys->updateKeyframe(pos, 18., -1, rotation));
            edit.cancel();
            CHECK(undoStack->index() == start);
            CHECK(stack->rowCount() == 0);
            CHECK(stack->checkConsistency());
        }
        SECTION("Canceling a new Transform leaves a later effect and its undo history alone")
        {
            TransformEdit edit(transform, {cid1});
            REQUIRE(keys->updateKeyframe(pos, changed, -1, rect));
            REQUIRE(stack->appendEffect(anEffect));
            const auto other = stack->getEffectStackRow(1);
            edit.cancel();
            REQUIRE(stack->rowCount() == 1);
            CHECK(stack->getEffectStackRow(0) == other);
            CHECK(stack->checkConsistency());
            undoStack->undo();
            REQUIRE(stack->rowCount() == 2);
            CHECK(stack->getEffectStackRow(0) == transform);
            CHECK(stack->getEffectStackRow(1) == other);
            undoStack->redo();
            REQUIRE(stack->rowCount() == 1);
            CHECK(stack->getEffectStackRow(0) == other);
        }
        SECTION("An existing transform keeps its original coordinates and rotation")
        {
            REQUIRE(keys->updateKeyframe(pos, changed, -1, rect));
            undoStack->setClean();
            const auto before = transform->getAllParameters();
            TransformEdit edit(transform);
            REQUIRE(keys->updateKeyframe(pos, 14., -1, rotation));
            REQUIRE(keys->updateKeyframe(pos, QStringLiteral("90 10 400 225 1"), -1, rect));
            CHECK(transform->getAllParameters() != before);
            edit.cancel();
            CHECK(transform->getAllParameters() == before);
            CHECK(undoStack->isClean());
            CHECK(stack->rowCount() == 1);
        }
        SECTION("Unrelated edits survive cancellation and stay undoable")
        {
            TransformEdit edit(transform);
            const auto before = transform->getAllParameters();
            REQUIRE(keys->updateKeyframe(pos, changed, -1, rect));
            REQUIRE(stack->appendEffect(anEffect));
            REQUIRE(keys->updateKeyframe(pos, 18., -1, rotation));
            edit.cancel();
            CHECK(stack->rowCount() == 2);
            CHECK(transform->getAllParameters() == before);
            undoStack->undo();
            CHECK(transform->getAllParameters() != before);
            undoStack->redo();
            CHECK(transform->getAllParameters() == before);
        }
        SECTION("A second transform on the same frame has independent undo")
        {
            REQUIRE(stack->appendEffect(TransformId, true));
            auto second = std::static_pointer_cast<EffectItemModel>(stack->getEffectStackRow(1));
            second->prepareKeyframes();
            const auto rotation2 = second->getParamIndexFromName(QStringLiteral("rotation"));
            const auto before = second->getAllParameters();
            REQUIRE(keys->updateKeyframe(pos, 9., -1, rotation));
            const int first = undoStack->index();
            REQUIRE(second->getKeyframeModel()->updateKeyframe(pos, -8., -1, rotation2));
            CHECK(undoStack->index() == first + 1);
            undoStack->undo();
            CHECK(keys->getInterpolatedValue(pos, rotation).toDouble() == 9.);
            CHECK(second->getAllParameters() == before);
        }
    }

    SECTION("Fitted Combo follows the timeline through trims and undo")
    {
        using namespace ClipTools;
        const auto stack = timeline->getClipEffectStackModel(cid1);
        const int length = timeline->getClipPlaytime(cid1);
        REQUIRE(length > 15);
        REQUIRE(stack->appendEffect(QStringLiteral("clip_animation"), true));
        REQUIRE(stack->rowCount() == 1);
        const auto effect = std::static_pointer_cast<EffectItemModel>(stack->getEffectStackRow(0));
        REQUIRE(effect->getParamIndexFromName(QStringLiteral("animation_timing")).isValid());
        effect->setParameters({{QStringLiteral("preset_in"), int(Preset::Right)}, {QStringLiteral("preset_out"), int(Preset::Right)},
                               {QStringLiteral("animation_timing"), int(AnimationTiming::FitClip)}}, false);
        auto checkTurn = [&](int expected) {
            const int count = effect->filter().get_out() - effect->filter().get_in() + 1;
            REQUIRE(count == expected);
            const auto animation = readAnimation(effect->filter().get_properties());
            REQUIRE(animation.timing == AnimationTiming::FitClip);
            const int turn = (expected - 1) / 2;
            CHECK(motionAt(animation, turn, count, 25.).preset == Preset::None);
            CHECK(motionAt(animation, turn + 1, count, 25.).outgoing);
        };
        checkTurn(length);
        REQUIRE(timeline->requestItemResize(cid1, 15, true) == 15);
        checkTurn(15);
        undoStack->undo();
        checkTurn(length);
        undoStack->redo();
        checkTurn(15);
    }

    SECTION("Quick Effects blur covers the whole image")
    {
        REQUIRE(model->appendEffect(QStringLiteral("blur_full"), true));
        REQUIRE(model->rowCount() == 1);
        const auto effect = std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(0));
        CHECK(effect->getAssetId() == QLatin1String("blur_full"));
        CHECK(effect->getAssetMltService() == QLatin1String("kdenlive_region_blur"));
        CHECK(effect->filter().get_int("region_full_frame") == 1);
        CHECK(effect->getParamIndexFromName(QStringLiteral("region_strength")).isValid());
        CHECK_FALSE(effect->getParamIndexFromName(QStringLiteral("region_rect")).isValid());
        REQUIRE(model->checkConsistency());
        undoStack->undo();
        REQUIRE(model->rowCount() == 0);
    }

    SECTION("New blur has an editable area in one undoable effect")
    {
        const QString blurId = QStringLiteral("box_blur");
        const QString regionId = EffectsRepository::get()->regionBlurId(blurId);
        REQUIRE(regionId != blurId);
        const int commands = undoStack->count();
        REQUIRE(model->appendEffect(blurId, true));
        REQUIRE(model->rowCount() == 1);
        REQUIRE(model->checkConsistency());
        REQUIRE(undoStack->count() == commands + 1);
        auto effect = std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(0));
        REQUIRE(effect->getAssetId() == regionId);
        REQUIRE(effect->getAssetMltService() == QLatin1String("kdenlive_region_blur"));
        REQUIRE(effect->getParamIndexFromName(QStringLiteral("region_rect")).isValid());
        REQUIRE(effect->filter().get("region_filter") == blurId);
        REQUIRE(effect->filter().get_int("region_full_frame") == 0);
        undoStack->undo();
        REQUIRE(model->rowCount() == 0);
        REQUIRE(model->checkConsistency());
        undoStack->redo();
        REQUIRE(model->rowCount() == 1);
        REQUIRE(model->checkConsistency());

        // Copy/paste preserves the edited mask and original blur settings.
        effect->setParameter(QStringLiteral("region_rect"), QStringLiteral("0=20 30 80 60"));
        QDomDocument xml;
        QDomElement saved = model->toXml(xml);
        REQUIRE(model->copyXmlEffect(saved));
        REQUIRE(model->rowCount() == 2);
        auto pasted = std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(1));
        REQUIRE(pasted->getAssetId() == regionId);
        REQUIRE(pasted->filter().get("region_filter") == blurId);
        REQUIRE(pasted->getParamFromName(QStringLiteral("region_rect")) == effect->getParamFromName(QStringLiteral("region_rect")));
        REQUIRE(model->checkConsistency());
        model->removeEffect(pasted);
        REQUIRE(model->rowCount() == 1);
        model->removeEffect(effect);
        REQUIRE(model->rowCount() == 0);
        REQUIRE(model->checkConsistency());
        undoStack->undo();
        REQUIRE(model->rowCount() == 1);
        REQUIRE(model->checkConsistency());
    }

    SECTION("Privacy blur effects expose monitor geometry and serialize as one effect")
    {
        for (const QString &id : {QStringLiteral("blur_area"), QStringLiteral("blur_moving_object")}) {
            REQUIRE(EffectsRepository::get()->exists(id));
            REQUIRE(model->appendEffect(id));
            REQUIRE(model->checkConsistency());
            auto effect = std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(model->rowCount() - 1));
            REQUIRE(effect->getAssetMltService() == QLatin1String("kdenlive_region_blur"));
            REQUIRE(effect->getParamIndexFromName(QStringLiteral("region_rect")).isValid());
            REQUIRE(effect->getParamIndexFromName(QStringLiteral("region_mode")).isValid());
            REQUIRE(effect->getParamIndexFromName(QStringLiteral("region_strength")).isValid());
            if (id == QLatin1String("blur_moving_object")) {
                REQUIRE(effect->getParamIndexFromName(QStringLiteral("selections_per_minute")).isValid());
            }
            QDomDocument xml;
            const QDomElement saved = model->toXml(xml);
            REQUIRE(model->copyXmlEffect(saved));
            REQUIRE(model->checkConsistency());
            model->removeEffect(std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(model->rowCount() - 1)));
            model->removeEffect(std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(model->rowCount() - 1)));
        }
    }

    SECTION("Saved full-frame blurs are not given a new mask")
    {
        QDomDocument xml;
        QDomElement saved = xml.createElement(QStringLiteral("effects"));
        QDomElement blur = xml.createElement(QStringLiteral("effect"));
        blur.setAttribute(QStringLiteral("id"), QStringLiteral("box_blur"));
        saved.appendChild(blur);
        REQUIRE(model->copyXmlEffect(saved));
        REQUIRE(model->rowCount() == 1);
        auto effect = std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(0));
        REQUIRE(effect->getAssetId() == QLatin1String("box_blur"));
        REQUIRE(effect->getAssetMltService() == QLatin1String("box_blur"));
        REQUIRE_FALSE(effect->getParamIndexFromName(QStringLiteral("region_rect")).isValid());
        REQUIRE(model->checkConsistency());
    }

    SECTION("Blur added inside an existing mask uses that mask")
    {
        REQUIRE(model->appendEffect(QStringLiteral("mask_start-rotoscoping")));
        REQUIRE(model->appendEffect(QStringLiteral("box_blur")));
        REQUIRE(model->rowCount() == 2);
        REQUIRE(std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(1))->getAssetId() == QLatin1String("box_blur"));
        REQUIRE(model->appendEffect(QStringLiteral("mask_apply")));
        REQUIRE(model->appendEffect(QStringLiteral("box_blur")));
        REQUIRE(model->rowCount() == 4);
        REQUIRE(std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(3))->getAssetId() == QLatin1String("box_blur-region"));
        REQUIRE(model->checkConsistency());
    }

    SECTION("All supported CPU blurs expose an area variant")
    {
        for (const QString &id : {QStringLiteral("box_blur"), QStringLiteral("avfilter.avgblur"), QStringLiteral("avfilter.gblur"),
                                  QStringLiteral("avfilter.smartblur"), QStringLiteral("avfilter.boxblur"), QStringLiteral("avfilter.sab"),
                                  QStringLiteral("avfilter.dblur"), QStringLiteral("frei0r.squareblur"), QStringLiteral("kdenlive_spatial_blur"),
                                  QStringLiteral("kdenlive_motion_vector_blur"), QStringLiteral("kdenlive_blur_motion"), QStringLiteral("motion_transform_blur")}) {
            if (!EffectsRepository::get()->exists(id)) {
                continue;
            }
            const QString regionId = EffectsRepository::get()->regionBlurId(id);
            INFO(id.toStdString());
            REQUIRE(regionId != id);
            REQUIRE(EffectsRepository::get()->getType(regionId) == AssetListType::AssetType::Hidden);
            REQUIRE(model->appendEffect(id));
            REQUIRE(std::static_pointer_cast<EffectItemModel>(model->getEffectStackRow(model->rowCount() - 1))->getAssetId() == regionId);
            REQUIRE(model->checkConsistency());
        }
    }

    SECTION("Create cut with fade in")
    {
        auto clipModel = timeline->getClipEffectStackModel(cid1);
        REQUIRE(clipModel->rowCount() == 0);
        clipModel->appendEffect("fade_from_black");
        REQUIRE(clipModel->checkConsistency());
        REQUIRE(clipModel->rowCount() == 1);

        int l = timeline->getClipPlaytime(cid1);
        REQUIRE(TimelineFunctions::requestClipCut(timeline, cid1, 100 + l - 10));
        int splitted = timeline->getClipByPosition(tid1, 100 + l - 9);
        auto splitModel = timeline->getClipEffectStackModel(splitted);
        REQUIRE(clipModel->rowCount() == 1);
        REQUIRE(splitModel->rowCount() == 0);
    }

    SECTION("Create cut with fade out")
    {
        auto clipModel = timeline->getClipEffectStackModel(cid1);
        REQUIRE(clipModel->rowCount() == 0);
        clipModel->appendEffect("fade_to_black");
        REQUIRE(clipModel->checkConsistency());
        REQUIRE(clipModel->rowCount() == 1);

        int l = timeline->getClipPlaytime(cid1);
        REQUIRE(TimelineFunctions::requestClipCut(timeline, cid1, 100 + l - 10));
        int splitted = timeline->getClipByPosition(tid1, 100 + l - 9);
        auto splitModel = timeline->getClipEffectStackModel(splitted);
        REQUIRE(clipModel->rowCount() == 0);
        REQUIRE(splitModel->rowCount() == 1);
    }

    SECTION("Apply and undo a fitted native transition with event-relative adjustment curves")
    {
        auto clipModel = timeline->getClipEffectStackModel(cid1);
        REQUIRE(clipModel->rowCount() == 0);
        // Exercise the exact generated Effects Library record rather than a
        // hand-built stand-in: source identity, role, values, and editable
        // adjustment curves must survive EffectStackModel insertion.
        const QString presetId = QStringLiteral("native.transition.5ca7af07-aeac-4dc1-84ff-2adde18ede37");
        REQUIRE(EffectsRepository::get()->exists(presetId));
        const QDomElement group = EffectsRepository::get()->getXml(presetId);
        REQUIRE(group.attribute(QStringLiteral("sourceId")) == QStringLiteral("{5CA7AF07-AEAC-4DC1-84FF-2ADDE18EDE37}"));
        REQUIRE(group.attribute(QStringLiteral("nativePresetVersion")) == QStringLiteral("1"));
        REQUIRE(group.attribute(QStringLiteral("transitionRole")) == QStringLiteral("out"));

        Fun undo = []() { return true; };
        Fun redo = []() { return true; };
        REQUIRE(clipModel->fromXml(group, undo, redo));
        REQUIRE(clipModel->rowCount() == 1);
        auto asset = clipModel->getAssetModelById(QStringLiteral("kdenlive_motion_curve"));
        REQUIRE(asset != nullptr);
        auto fittedEffect = std::static_pointer_cast<EffectItemModel>(asset);
        const int filterIn = fittedEffect->filter().get_in();
        const int eventFrames = timeline->getClipPlaytime(cid1);
        REQUIRE(eventFrames > 1);
        CHECK(QString::fromUtf8(fittedEffect->filter().get("native_preset_id")) ==
              QStringLiteral("{5CA7AF07-AEAC-4DC1-84FF-2ADDE18EDE37}"));
        const char *raw = fittedEffect->filter().get("shift_y_adjust");
        REQUIRE(raw != nullptr);
        Mlt::Properties animationProperties;
        animationProperties.set("value", raw);
        (void)animationProperties.anim_get_double("value", filterIn, filterIn + eventFrames);
        Mlt::Animation animationKeys = animationProperties.get_animation("value");
        REQUIRE(animationKeys.is_valid());
        REQUIRE(animationKeys.key_count() == 2);
        CHECK(animationKeys.key_get_frame(0) == filterIn);
        CHECK(animationKeys.key_get_frame(1) == filterIn + eventFrames - 1);
        CHECK(animationProperties.anim_get_double("value", filterIn, filterIn + eventFrames) == Approx(0.0));
        CHECK(animationProperties.anim_get_double("value", filterIn + eventFrames - 1, filterIn + eventFrames) == Approx(0.75));

        pCore->pushUndo(undo, redo, QStringLiteral("Apply native transition"));
        undoStack->undo();
        CHECK(clipModel->rowCount() == 0);
        undoStack->redo();
        CHECK(clipModel->rowCount() == 1);
    }
    SECTION("Apply and undo the sparse-key Scroll Left native group")
    {
        auto clipModel = timeline->getClipEffectStackModel(cid1);
        const int durationBefore = timeline->getClipPlaytime(cid1);
        const QString presetId = QStringLiteral("native.transition.a3c456be-54de-4fc4-ab4c-8cfd7aa28a72");
        REQUIRE(EffectsRepository::get()->exists(presetId));
        const QDomElement group = EffectsRepository::get()->getXml(presetId);
        REQUIRE(group.attribute(QStringLiteral("sourceId")) == QStringLiteral("{A3C456BE-54DE-4FC4-AB4C-8CFD7AA28A72}"));
        REQUIRE(group.attribute(QStringLiteral("transitionRole")) == QStringLiteral("out"));
        REQUIRE(group.attribute(QStringLiteral("transitionFrames")) == QStringLiteral("20"));

        Fun undo = []() { return true; };
        Fun redo = []() { return true; };
        REQUIRE(clipModel->fromXml(group, undo, redo));
        REQUIRE(clipModel->rowCount() == 2);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);

        auto motionAsset = clipModel->getAssetModelById(QStringLiteral("kdenlive_motion_curve"));
        auto fisheyeAsset = clipModel->getAssetModelById(QStringLiteral("kdenlive_fisheye_warp"));
        REQUIRE(motionAsset != nullptr);
        REQUIRE(fisheyeAsset != nullptr);
        auto motion = std::static_pointer_cast<EffectItemModel>(motionAsset);
        CHECK(QString::fromUtf8(motion->filter().get("native_preset_id")) ==
              QStringLiteral("{A3C456BE-54DE-4FC4-AB4C-8CFD7AA28A72}"));
        CHECK(QString::fromUtf8(motion->filter().get("native_event_role")) == QStringLiteral("outgoing"));
        CHECK(QString::fromUtf8(motion->filter().get("native_event_frames")) == QString::number(durationBefore));
        const char *curveData = motion->filter().get("native_curves");
        REQUIRE(curveData != nullptr);
        const QJsonDocument curveDocument = QJsonDocument::fromJson(QByteArray(curveData));
        REQUIRE(curveDocument.isObject());
        const QJsonArray shiftX = curveDocument.object().value(QStringLiteral("shift_x")).toArray();
        REQUIRE(shiftX.size() == 3);
        CHECK(shiftX[0].toArray()[1].toDouble() == Approx(0.0));
        CHECK(shiftX[1].toArray()[1].toDouble() == Approx(-0.2));
        CHECK(shiftX[2].toArray()[1].toDouble() == Approx(5.0));
        CHECK(shiftX[0].toArray()[0].toDouble() == Approx(0.049).epsilon(0.001));
        CHECK(shiftX[1].toArray()[0].toDouble() == Approx(0.125).epsilon(0.001));
        CHECK(shiftX[2].toArray()[0].toDouble() == Approx(1.0));

        pCore->pushUndo(undo, redo, QStringLiteral("Apply Scroll Left native transition"));
        undoStack->undo();
        CHECK(clipModel->rowCount() == 0);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
        undoStack->redo();
        CHECK(clipModel->rowCount() == 2);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
    }
    SECTION("Apply and undo the outgoing 2.7 Scroll Right cut-peak stack")
    {
        auto clipModel = timeline->getClipEffectStackModel(cid1);
        const int durationBefore = timeline->getClipPlaytime(cid1);
        const QString presetId = QStringLiteral("native.transition.a00199b4-139c-420e-88be-4189a635b769");
        REQUIRE(EffectsRepository::get()->exists(presetId));
        const QDomElement group = EffectsRepository::get()->getXml(presetId);
        REQUIRE(group.attribute(QStringLiteral("sourceId")) == QStringLiteral("{A00199B4-139C-420E-88BE-4189A635B769}"));
        REQUIRE(group.attribute(QStringLiteral("transitionRole")) == QStringLiteral("out"));
        REQUIRE(group.attribute(QStringLiteral("transitionFrames")) == QStringLiteral("20"));

        Fun undo = []() { return true; };
        Fun redo = []() { return true; };
        REQUIRE(clipModel->fromXml(group, undo, redo));
        REQUIRE(clipModel->rowCount() == 2);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
        auto motionAsset = clipModel->getAssetModelById(QStringLiteral("kdenlive_motion_curve"));
        auto fisheyeAsset = clipModel->getAssetModelById(QStringLiteral("kdenlive_fisheye_warp"));
        REQUIRE(motionAsset != nullptr);
        REQUIRE(fisheyeAsset != nullptr);
        auto motion = std::static_pointer_cast<EffectItemModel>(motionAsset);
        CHECK(QString::fromUtf8(motion->filter().get("native_preset_id")) ==
              QStringLiteral("{A00199B4-139C-420E-88BE-4189A635B769}"));
        CHECK(QString::fromUtf8(motion->filter().get("native_event_role")) == QStringLiteral("outgoing"));
        CHECK(QString::fromUtf8(motion->filter().get("native_event_frames")) == QString::number(durationBefore));
        CHECK(QString::fromUtf8(motion->filter().get("shutter_gain_adjust")) == QStringLiteral("0=8"));
        CHECK(QString::fromUtf8(motion->filter().get("quality_samples")) == QStringLiteral("0=32"));

        pCore->pushUndo(undo, redo, QStringLiteral("Apply 2.7 Scroll Right outgoing"));
        undoStack->undo();
        CHECK(clipModel->rowCount() == 0);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
        undoStack->redo();
        CHECK(clipModel->rowCount() == 2);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
    }
    SECTION("Apply and undo the incoming 2.7 Scroll Right cut-peak stack")
    {
        auto clipModel = timeline->getClipEffectStackModel(cid1);
        const int durationBefore = timeline->getClipPlaytime(cid1);
        const QString presetId = QStringLiteral("native.transition.cefdee77-588e-4932-9cbd-5d707852264a");
        REQUIRE(EffectsRepository::get()->exists(presetId));
        const QDomElement group = EffectsRepository::get()->getXml(presetId);
        REQUIRE(group.attribute(QStringLiteral("sourceId")) == QStringLiteral("{CEFDEE77-588E-4932-9CBD-5D707852264A}"));
        REQUIRE(group.attribute(QStringLiteral("transitionRole")) == QStringLiteral("in"));
        REQUIRE(group.attribute(QStringLiteral("transitionFrames")) == QStringLiteral("20"));

        Fun undo = []() { return true; };
        Fun redo = []() { return true; };
        REQUIRE(clipModel->fromXml(group, undo, redo));
        REQUIRE(clipModel->rowCount() == 3);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
        auto motionAsset = clipModel->getAssetModelById(QStringLiteral("kdenlive_motion_curve"));
        auto shakeAsset = clipModel->getAssetModelById(QStringLiteral("kdenlive_shake"));
        auto fisheyeAsset = clipModel->getAssetModelById(QStringLiteral("kdenlive_fisheye_warp"));
        REQUIRE(motionAsset != nullptr);
        REQUIRE(shakeAsset != nullptr);
        REQUIRE(fisheyeAsset != nullptr);
        auto motion = std::static_pointer_cast<EffectItemModel>(motionAsset);
        CHECK(QString::fromUtf8(motion->filter().get("native_preset_id")) ==
              QStringLiteral("{CEFDEE77-588E-4932-9CBD-5D707852264A}"));
        CHECK(QString::fromUtf8(motion->filter().get("native_event_role")) == QStringLiteral("incoming"));
        CHECK(QString::fromUtf8(motion->filter().get("native_event_frames")) == QString::number(durationBefore));
        CHECK(QString::fromUtf8(motion->filter().get("shutter_gain_adjust")) == QStringLiteral("0=16"));
        CHECK(QString::fromUtf8(motion->filter().get("quality_samples")) == QStringLiteral("0=32"));

        pCore->pushUndo(undo, redo, QStringLiteral("Apply 2.7 Scroll Right incoming"));
        undoStack->undo();
        CHECK(clipModel->rowCount() == 0);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
        undoStack->redo();
        CHECK(clipModel->rowCount() == 3);
        CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
    }
    SECTION("Every active native transition group inserts and undoes as one event-local edit")
    {
        auto clipModel = timeline->getClipEffectStackModel(cid1);
        const int durationBefore = timeline->getClipPlaytime(cid1);
        QStringList presetIds;
        for (const auto &entry : EffectsRepository::get()->getNames()) {
            if (entry.first.startsWith(QStringLiteral("native.transition."))) {
                const QDomElement group = EffectsRepository::get()->getXml(entry.first);
                if (group.attribute(QStringLiteral("nativePresetVersion")) == QLatin1String("1")) {
                    presetIds.append(entry.first);
                }
            }
        }
        REQUIRE(presetIds.size() == 194);
        for (const QString &presetId : presetIds) {
            CAPTURE(presetId);
            REQUIRE(clipModel->rowCount() == 0);
            const QDomElement group = EffectsRepository::get()->getXml(presetId);
            REQUIRE(group.attribute(QStringLiteral("nativePresetVersion")) == QLatin1String("1"));
            const int components = group.elementsByTagName(QStringLiteral("effect")).count();
            REQUIRE(components > 0);

            Fun undo = []() { return true; };
            Fun redo = []() { return true; };
            REQUIRE(clipModel->fromXml(group, undo, redo));
            CHECK(clipModel->rowCount() == components);
            CHECK(clipModel->checkConsistency());
            CHECK(timeline->getClipPlaytime(cid1) == durationBefore);

            pCore->pushUndo(undo, redo, QStringLiteral("Apply native transition"));
            undoStack->undo();
            CHECK(clipModel->rowCount() == 0);
            CHECK(clipModel->checkConsistency());
            CHECK(timeline->getClipPlaytime(cid1) == durationBefore);
        }
    }
    timeline.reset();
    clip.reset();
    pCore->projectManager()->closeCurrentDocument(false, false);
}

TEST_CASE("Clip Animation keeps Combo and standalone durations distinct", "[Effects]")
{
    using namespace ClipTools;
    Animation animation{Preset::None, Preset::None};
    AnimationPanel panel(animation, 125, 25., AnimationPanel::Combo);
    auto *duration = panel.findChild<QDoubleSpinBox *>();
    auto *tabs = panel.findChild<QTabBar *>(QStringLiteral("animationTabs"));
    auto *left = panel.findChild<QAbstractButton *>(QStringLiteral("preset_%1").arg(int(Preset::Left)));
    REQUIRE(duration);
    REQUIRE(tabs);
    REQUIRE(left);
    REQUIRE(panel.currentTab() == AnimationPanel::Combo);
    left->click();
    CHECK(animation.timing == AnimationTiming::FitClip);
    CHECK(motionRange(animation, 125, 25.).inEnd == 62);
    duration->setValue(.68);
    CHECK(animation.timing == AnimationTiming::PerSide);
    CHECK(motionRange(animation, 125, 25.).outEnd == 34);
    tabs->setCurrentIndex(AnimationPanel::In);
    tabs->setCurrentIndex(AnimationPanel::Out);
    tabs->setCurrentIndex(AnimationPanel::Combo);
    CHECK(duration->value() == Approx(.68));
    CHECK(animation.timing == AnimationTiming::PerSide);
    duration->setValue(0.);
    CHECK(animation.timing == AnimationTiming::FitClip);
    tabs->setCurrentIndex(AnimationPanel::In);
    duration->setValue(.68);
    tabs->setCurrentIndex(AnimationPanel::Out);
    duration->setValue(.68);
    tabs->setCurrentIndex(AnimationPanel::Combo);
    CHECK_FALSE(left->isChecked());
    CHECK(animation.effectiveTiming() == AnimationTiming::Separate);
    CHECK(motionRange(animation, 125, 25.).outStart == 107);
    left->click();
    CHECK(animation.effectiveTiming() == AnimationTiming::FitClip);
    panel.reset();
    CHECK(animation.in == Preset::None);
    CHECK(animation.out == Preset::None);
}

TEST_CASE("Native transition adjustment curves fit inclusive event frames", "[Effects]")
{
    QString fitted;
    REQUIRE(NativePresetAnimation::fitScalarAnimation(QStringLiteral("0=0;14=0.75"), 15, 120, 42, true, &fitted));
    Mlt::Properties properties;
    properties.set("value", fitted.toUtf8().constData());
    (void)properties.anim_get_double("value", 42, 162);
    Mlt::Animation keys = properties.get_animation("value");
    REQUIRE(keys.is_valid());
    REQUIRE(keys.key_count() == 2);
    CHECK(keys.key_get_frame(0) == 42);
    CHECK(keys.key_get_frame(1) == 161);
    CHECK(properties.anim_get_double("value", 42, 162) == Approx(0.0));
    CHECK(properties.anim_get_double("value", 161, 162) == Approx(0.75));

    REQUIRE(NativePresetAnimation::fitScalarAnimation(QStringLiteral("0=-0.75;14=0"), 15, 120, 240, false, &fitted));
    properties.set("value", fitted.toUtf8().constData());
    (void)properties.anim_get_double("value", 240, 360);
    keys = properties.get_animation("value");
    REQUIRE(keys.key_count() == 2);
    CHECK(keys.key_get_frame(0) == 240);
    CHECK(keys.key_get_frame(1) == 359);
    CHECK(properties.anim_get_double("value", 240, 360) == Approx(-0.75));
    CHECK(properties.anim_get_double("value", 359, 360) == Approx(0.0));

    REQUIRE(NativePresetAnimation::fitScalarAnimation(QStringLiteral("0=-0.75;14=0"), 15, 1, 7, false, &fitted));
    properties.set("value", fitted.toUtf8().constData());
    (void)properties.anim_get_double("value", 7, 8);
    CHECK(properties.anim_get_double("value", 7, 8) == Approx(-0.75));
    REQUIRE(NativePresetAnimation::fitScalarAnimation(QStringLiteral("0=0;14=0.75"), 15, 1, 7, true, &fitted));
    properties.set("value", fitted.toUtf8().constData());
    (void)properties.anim_get_double("value", 7, 8);
    CHECK(properties.anim_get_double("value", 7, 8) == Approx(0.75));

    CHECK_FALSE(NativePresetAnimation::fitScalarAnimation(QStringLiteral("bad"), 15, 20, 0, true, &fitted));
}
