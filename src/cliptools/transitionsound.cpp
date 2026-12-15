/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "transitionsound.h"
#include "bin/clipcreator.hpp"
#include "bin/googledrivebrowser.h"
#include "bin/projectclip.h"
#include "bin/projectfolder.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "doc/kdenlivedoc.h"
#include "effects/effectstack/model/effectitemmodel.hpp"
#include "effects/effectstack/model/effectstackmodel.hpp"
#include "mainwindow.h"
#include "timeline2/model/timelineitemmodel.hpp"

#include <KLocalizedString>
#include <QFileInfo>
#include <QFormLayout>
#include <QMenu>
#include <QNetworkReply>
#include <QToolButton>
#include <algorithm>

namespace ClipTools {
namespace {
struct Sound {
    const char *name;
    const char *driveId;
    int peakMs;
};

// The strongest 60 ms of each recording should land on the cut.
constexpr Sound sounds[] = {
    {"Slide.mp3", "1qvWTq4Zx9OKi1SQqBvh-jnS9-gUjo7mL", 390},
    {"Slide+short.mp3", "1L0IbTGcL8JAP-cpWci5Goe52l2SEKBT3", 230},
    {"Slide+long.mp3", "1yT7g0x5iinmAdflN2sySqRIuWUgfHvJC", 610},
    {"Slide+elastic.mp3", "1aTNguYsBsumjaNBC5lLaZA-LVzH8rZTA", 490},
    {"Slide+glitch.mp3", "1RCO6A_h81QvA9F1CUMAtdjnOUEMqkCMK", 90},
    {"Slide+hit.mp3", "1VL_NFNvA5W1ZZLWAlj6puOc2yzFJ7WW8", 450},
};

struct Target {
    std::weak_ptr<EffectItemModel> camera;
    Sound sound;

    // Both the download and the bin import can complete after the user edits
    // or closes the sequence. Resolve the cut from the live effect each time.
    std::shared_ptr<TimelineItemModel> resolve(int &cut) const
    {
        const auto effect = camera.lock();
        if (!effect || !pCore->currentDoc()) return {};
        const auto owner = effect->getOwnerId();
        if (owner.uuid != pCore->currentTimelineId()) return {};
        const auto timeline = pCore->currentDoc()->getTimeline(owner.uuid, true);
        if (!timeline || !timeline->isClip(owner.itemId) || timeline->getClipTrackId(owner.itemId) < 0) return {};
        const auto stack = timeline->getClipEffectStack(owner.itemId);
        const int row = effect->row();
        if (row < 0 || row >= stack->rowCount() || stack->getEffectStackRow(row) != effect) return {};
        cut = timeline->getClipPosition(owner.itemId);
        if (qstrcmp(effect->filter().get("native_event_role"), "outgoing") == 0) {
            cut += timeline->getClipPlaytime(owner.itemId);
        }
        return timeline;
    }

    void insert(const QString &binId) const
    {
        int cut;
        const auto timeline = resolve(cut);
        if (!timeline) return;
        const auto clip = pCore->projectItemModel()->getClipByBinID(binId);
        if (!clip || !clip->statusReady() || !clip->hasAudio() || !clip->frameDuration()) {
            pCore->displayMessage(i18n("Could not load the transition sound."), ErrorMessage);
            return;
        }
        const int length = int(clip->frameDuration());
        const int peak = std::min(length - 1, qRound(sound.peakMs * pCore->getCurrentFps() / 1000.));
        const int start = std::max(0, cut - peak);
        const int trim = std::max(0, peak - cut);
        int track = -1;
        for (const int tid : timeline->getTracksIds(true)) {
            const int existing = timeline->getClipByPosition(tid, start);
            if (existing >= 0 && timeline->getClipBinId(existing) == binId && timeline->getClipPosition(existing) == start) {
                pCore->displayMessage(i18n("%1 is already at this cut.", QString::fromLatin1(sound.name)), InformationMessage);
                return;
            }
            if (track < 0 && !timeline->trackIsLocked(tid) && !(timeline->getTrackProperty(tid, QStringLiteral("hide")).toInt() & 2) &&
                timeline->getItemsInRange(tid, start, start + length - trim, false).empty()) {
                track = tid;
            }
        }
        Fun undo = [] { return true; };
        Fun redo = [] { return true; };
        int id = -1;
        QString source = QLatin1Char('A') + binId;
        if (trim > 0) source += QStringLiteral("/%1/%2").arg(trim).arg(length - 1);
        if ((track < 0 && !timeline->requestTrackInsertion(0, track, i18n("Sound effects"), true, undo, redo)) ||
            !timeline->requestClipInsertion(source, track, start, id, true, true, false, undo, redo)) {
            undo();
            pCore->displayMessage(i18n("Could not insert the transition sound."), ErrorMessage);
            return;
        }
        pCore->pushUndo(undo, redo, i18n("Add transition sound"));
        pCore->window()->showActionStatus(i18n("Added %1 at the cut", QString::fromLatin1(sound.name)), OperationCompletedMessage, 2200);
    }

    void import(const QUrl &url) const
    {
        int cut;
        if (!resolve(cut)) return;
        const auto bin = pCore->projectItemModel();
        const auto existing = bin->getClipByUrl(QFileInfo(url.toLocalFile()));
        if (!existing.isEmpty()) {
            insert(existing.first());
            return;
        }
        const auto xml = ClipCreator::getXmlFromUrl(url.toLocalFile(), ClipType::Audio);
        QString id;
        if (xml.isNull() || !bin->requestAddBinClip(id, xml.documentElement(), bin->getRootFolder()->clipId(), i18n("Import transition sound"),
                                                   [target = *this](const QString &binId) { target.insert(binId); })) {
            pCore->displayMessage(i18n("Could not import the transition sound."), ErrorMessage);
        }
    }
};
} // namespace

void addTransitionSound(QFormLayout *layout, const std::shared_ptr<AssetParameterModel> &model)
{
    const auto camera = std::dynamic_pointer_cast<EffectItemModel>(model);
    if (!camera) return;
    auto *button = new QToolButton(layout->parentWidget());
    button->setText(i18n("Add %1", QString::fromLatin1(sounds[0].name)));
    button->setIcon(QIcon::fromTheme(QStringLiteral("audio-volume-high")));
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setPopupMode(QToolButton::MenuButtonPopup);
    button->setToolTip(i18n("Add the recommended sound at the cut. Use the arrow for other sounds. Downloads once from Google Drive."));
    auto *menu = new QMenu(button);
    button->setMenu(menu);
    auto add = [button, camera](Sound sound) {
        const Target target{camera, sound};
        auto *reply = GoogleDriveBrowser::downloadFile(QString::fromLatin1(sound.driveId), QString::fromLatin1(sound.name), pCore->window(),
                                                      [target](const QUrl &url) { target.import(url); });
        if (reply) {
            button->setEnabled(false);
            button->setText(i18n("Downloading…"));
            QObject::connect(reply, &QNetworkReply::finished, button, [button] {
                button->setEnabled(true);
                button->setText(i18n("Add %1", QString::fromLatin1(sounds[0].name)));
            });
        }
    };
    QObject::connect(button, &QToolButton::clicked, button, [add] { add(sounds[0]); });
    for (const auto &sound : sounds) {
        menu->addAction(QString::fromLatin1(sound.name), button, [add, sound] { add(sound); });
    }
    layout->insertRow(1, i18n("Sound"), button);
}
} // namespace ClipTools
