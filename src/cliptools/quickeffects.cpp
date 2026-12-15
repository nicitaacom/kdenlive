/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "cliptool.h"
#include "animationpanel.h"
#include "core.h"
#include "effects/effectsrepository.hpp"
#include "monitor/monitormanager.h"
#include "timeline2/view/timelinewidget.h"

#include <KLocalizedString>
#include <QButtonGroup>
#include <QDialog>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

namespace ClipTools {
namespace {
class EffectButton final : public QToolButton
{
public:
    explicit EffectButton(int number)
        : m_key(QString::number(number))
    {
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QToolButton::paintEvent(event);
        QPainter painter(this);
        painter.setPen(palette().buttonText().color());
        painter.setOpacity(.64);
        painter.drawText(rect().adjusted(9, 5, -9, -5), Qt::AlignLeading | Qt::AlignTop, m_key);
        if (hasFocus()) {
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setOpacity(1.);
            painter.setPen(QPen(palette().highlight().color(), 2));
            painter.drawRoundedRect(rect().adjusted(1, 1, -2, -2), 5, 5);
        }
    }

private:
    const QString m_key;
};
} // namespace

void showQuickEffects(TimelineWidget *timeline, int clipId)
{
    if (!timeline || !timeline->model()) {
        return;
    }
    const auto model = timeline->model();
    auto *controller = timeline->controller();
    if (clipId < 0) {
        clipId = controller->getMainSelectedClip();
        if (!model->isClip(clipId)) {
            pCore->displayMessage(i18n("Select a timeline clip first."), InformationMessage, 2500);
            return;
        }
        // A linked selection can enumerate its audio track first. Shift+E
        // targets the picture, while double-clicking audio opens audio tools.
        if (model->getClipTrackId(clipId) >= 0 && model->isAudioTrack(model->getClipTrackId(clipId))) {
            const int video = model->getClipSplitPartner(clipId);
            if (model->isClip(video) && model->getCurrentSelection().count(video)) {
                clipId = video;
            }
        }
    }
    if (!model->isClip(clipId) || model->getClipTrackId(clipId) < 0) {
        return;
    }
    const auto state = model->getClipState(clipId);
    const bool audio = model->isAudioTrack(model->getClipTrackId(clipId));
    const bool editable = !model->trackIsLocked(model->getClipTrackId(clipId)) && state.first != PlaylistState::Disabled;
    if (!editable) {
        pCore->displayMessage(i18n("Unlock the track and enable the clip to edit it."), InformationMessage, 3000);
        return;
    }
    pCore->monitorManager()->pauseActiveMonitor();
    QPointer<TimelineWidget> target(timeline);
    QDialog picker(timeline->window(), Qt::Popup);
    picker.setObjectName(QStringLiteral("quickEffects"));
    picker.setAttribute(Qt::WA_NoMouseReplay);
    picker.setWindowTitle(i18n("Quick Effects"));
    auto *layout = new QVBoxLayout(&picker);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(10);
    auto *header = new QHBoxLayout;
    auto *title = new QLabel(picker.windowTitle());
    QFont font = title->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.18);
    title->setFont(font);
    header->addWidget(title);
    const QString name = model->getClipName(clipId);
    auto *clipName = new QLabel(picker.fontMetrics().elidedText(name, Qt::ElideMiddle, 225));
    clipName->setTextFormat(Qt::PlainText);
    header->addWidget(clipName, 1, Qt::AlignRight);
    auto *close = new QToolButton;
    close->setAutoRaise(true);
    close->setIcon(QIcon::fromTheme(QStringLiteral("window-close")));
    close->setToolTip(i18n("Close (Esc)"));
    QObject::connect(close, &QToolButton::clicked, &picker, &QDialog::reject);
    header->addWidget(close);
    layout->addLayout(header);

    // Close the chooser before invoking an editor so Escape and pointer grabs
    // belong to one window at a time.
    std::function<void()> apply;
    int number = 0;
    auto *tiles = new QButtonGroup(&picker);
    tiles->setExclusive(false);
    QToolButton *first = nullptr;
    auto section = [layout](const QString &heading) {
        auto *label = new QLabel(heading);
        auto font = label->font();
        font.setBold(true);
        label->setFont(font);
        layout->addWidget(label);
        auto *grid = new QGridLayout;
        grid->setSpacing(6);
        layout->addLayout(grid);
        return grid;
    };
    auto tile = [&](QGridLayout *grid, const QString &label, const QString &icon, const QString &tip, const std::function<void()> &action,
                    bool enabled = true) {
        auto *button = new EffectButton(++number);
        tiles->addButton(button);
        button->setText(label);
        button->setIcon(QIcon::fromTheme(icon, QIcon::fromTheme(QStringLiteral("tools-wizard"))));
        button->setIconSize(QSize(26, 26));
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setMinimumSize(142, 70);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        button->setEnabled(enabled);
        button->setToolTip(i18n("%1  (%2)", tip, number));
        button->setAccessibleName(label);
        const int index = grid->count();
        grid->addWidget(button, index / 3, index % 3);
        if (!first && enabled) {
            first = button;
        }
        QObject::connect(button, &QToolButton::clicked, &picker, [&, action] {
            apply = action;
            picker.accept();
        });
        new QShortcut(QKeySequence(QString::number(number)), &picker, [button] { button->click(); });
    };
    auto effect = [&](QGridLayout *grid, const QString &label, const QString &icon, const QString &tip, const QString &id) {
        tile(grid, label, icon, tip, [=] { controller->addEffectToClip(id, clipId); }, EffectsRepository::get()->exists(id));
    };
    if (audio) {
        auto *grid = section(i18n("Audio"));
        effect(grid, i18n("Fade in"), QStringLiteral("fade-in"), i18n("Fade up at the beginning"), QStringLiteral("fadein"));
        effect(grid, i18n("Fade out"), QStringLiteral("fade-out"), i18n("Fade down at the end"), QStringLiteral("fadeout"));
        effect(grid, i18n("Volume"), QStringLiteral("audio-volume-high"), i18n("Adjust gain"), QStringLiteral("volume"));
    } else {
        auto *motion = section(i18n("Animation"));
        auto animate = [=](AnimationPanel::Tab tab) { openEditor(timeline, AnimationId, clipId, tab); };
        tile(motion, i18nc("clip entrance", "In"), QStringLiteral("go-next"), i18n("Choose an entrance and its duration"),
             [=] { animate(AnimationPanel::In); });
        tile(motion, i18nc("clip exit", "Out"), QStringLiteral("go-previous"), i18n("Choose an exit and its duration"),
             [=] { animate(AnimationPanel::Out); });
        tile(motion, i18nc("clip entrance and exit", "Combo"), QStringLiteral("media-playlist-repeat"), i18n("Enter and immediately return"),
             [=] { animate(AnimationPanel::Combo); });

        auto *tools = section(i18n("Image"));
        tile(tools, i18n("Zoom and Follow"), QStringLiteral("zoom-in"), i18n("Animate a zoom or track an object"),
             [=] { openEditor(timeline, ZoomId, clipId); });
        tile(tools, i18n("Green Screen"), QStringLiteral("color-picker"), i18n("Remove a background color"),
             [=] { openEditor(timeline, ScreenId, clipId); });
        effect(tools, i18n("Transform"), QStringLiteral("transform-scale"), i18n("Move, scale and rotate"), QStringLiteral("qtblend"));
        effect(tools, i18n("Blur"), QStringLiteral("blurfx"), i18n("Soften the full frame"), QStringLiteral("blur_full"));
        effect(tools, i18n("Blur Area"), QStringLiteral("draw-rectangle"), i18n("Blur part of the frame"), QStringLiteral("blur_area"));
        effect(tools, i18n("Moving Blur"), QStringLiteral("transform-move"), i18n("Follow an object with blur"), QStringLiteral("blur_moving_object"));
    }
    auto *footer = new QHBoxLayout;
    auto link = [&](const QString &label, const std::function<void()> &action) {
        auto *button = new QPushButton(label);
        button->setAutoDefault(false);
        footer->addWidget(button);
        QObject::connect(button, &QPushButton::clicked, &picker, [&, action] {
            apply = action;
            picker.accept();
        });
        return button;
    };
    link(i18n("&Duration…"), [controller] { controller->editItemDuration(); })->setToolTip(i18n("Edit clip duration (Alt+D)"));
    link(i18n("&Captions…"), [=] { openCaptions(timeline, clipId); });
    if (!audio && !controller->transitionCuts(clipId).isEmpty()) {
        link(i18n("+ Transition…"), [=] { controller->chooseClipTransition(clipId); });
    }
    footer->addStretch();
    footer->addWidget(new QLabel(i18n("Esc to close")));
    layout->addLayout(footer);
    auto *activate = new QShortcut(&picker);
    activate->setKeys({Qt::Key_Return, Qt::Key_Enter, Qt::CTRL | Qt::Key_Return, Qt::CTRL | Qt::Key_Enter});
    QObject::connect(activate, &QShortcut::activated, &picker, [&picker] {
        if (auto *button = qobject_cast<QAbstractButton *>(picker.focusWidget())) {
            button->click();
        }
    });
    if (first) {
        first->setFocus();
    }
    picker.adjustSize();
    const auto center = timeline->window()->frameGeometry().center();
    picker.move(center - picker.rect().center());
    if (picker.exec() == QDialog::Accepted && apply && target && target->model() == model && model->isClip(clipId)) {
        apply();
    }
}
} // namespace ClipTools
