/*
    SPDX-FileCopyrightText: 2017 Nicolas Carion
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "assetpanel.hpp"
#include "bin/bin.h"
#include "bin/projectclip.h"
#include "cliptools/animationpanel.h"
#include "cliptools/cliptool.h"
#include "cliptools/transitionduration.h"
#include "cliptools/transformedit.h"
#include "core.h"
#include "definitions.h"
#include "effects/effectsrepository.hpp"
#include "effects/effectstack/model/effectitemmodel.hpp"
#include "effects/effectstack/model/effectstackmodel.hpp"
#include "effects/effectstack/view/effectstackview.hpp"
#include "effects/effectstack/view/maskmanager.hpp"
#include "kdenlivesettings.h"
#include "mainwindow.h"
#include "model/assetparametermodel.hpp"
#include "monitor/monitor.h"
#include "monitor/monitormanager.h"
#include "timeline2/view/timelinewidget.h"
#include "transitions/transitionsrepository.hpp"
#include "transitions/view/mixstackview.hpp"
#include "transitions/view/transitionstackview.hpp"

#include "view/assetparameterview.hpp"
#include "utils/colorcontrast.h"

#include <KColorScheme>
#include <KColorUtils>
#include <KDualAction>
#include <KIconEffect>
#include <KLocalizedString>
#include <KMessageBox>
#include <KMessageWidget>
#include <KSqueezedTextLabel>
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMovie>
#include <QPainter>
#include <QPixmapCache>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace {
enum TransitionRole { OutgoingId = Qt::UserRole, IncomingId, PreviewFile, CameraPreset, Poster };
enum TransitionCategory { AllMoves, Pan, Rotate, Zoom };
}

AssetPanel::AssetPanel(QWidget *parent)
    : QWidget(parent)
    , m_lay(new QVBoxLayout(this))
    , m_assetTitle(new KSqueezedTextLabel(this))
    , m_container(new QWidget(this))
    , m_transitionWidget(new TransitionStackView(this))
    , m_mixWidget(new MixStackView(this))
    , m_effectStackWidget(new EffectStackView(this))
    , m_maskManager(new MaskManager(this))
{
    auto *buttonToolbar = new QToolBar(this);
    m_titleAction = buttonToolbar->addWidget(m_assetTitle);
    m_assetTitle->setTextFormat(Qt::PlainText);
    // Renaming a title keeps the same stack. Refresh just its heading so
    // changing the text or undoing an edit preserves every open effect.
    connect(pCore->bin(), &Bin::clipNameChanged, this, [this](int binId, const QString &name) {
        const auto owner = m_effectStackWidget->stackOwner();
        if (owner.type == KdenliveObjectType::BinClip && owner.itemId == binId) {
            m_assetTitle->setText(i18n("Bin %1 effects", name));
        } else if (owner.type == KdenliveObjectType::TimelineClip && pCore->getTimelineClipBinId(owner) == QString::number(binId)) {
            const auto clip = pCore->bin()->getBinClip(QString::number(binId));
            m_assetTitle->setText(i18n("%1 effects", clip ? clip->timelineName() : name));
        }
    }, Qt::QueuedConnection);
    int size = style()->pixelMetric(QStyle::PM_SmallIconSize);
    QSize iconSize(size, size);
    buttonToolbar->setIconSize(iconSize);
    // Edit composition button
    m_switchCompoButton = new QComboBox(this);
    m_switchCompoButton->setFrame(false);
    auto allTransitions = TransitionsRepository::get()->getNames();
    for (const auto &transition : std::as_const(allTransitions)) {
        if (transition.first != QLatin1String("mix")) {
            m_switchCompoButton->addItem(transition.second, transition.first);
        }
    }
    connect(m_switchCompoButton, static_cast<void (QComboBox::*)(int)>(&QComboBox::activated), this, [&]() {
        if (m_transitionWidget->stackOwner().type == KdenliveObjectType::TimelineComposition) {
            Q_EMIT switchCurrentComposition(m_transitionWidget->stackOwner().itemId, m_switchCompoButton->currentData().toString());
        } else if (m_mixWidget->isVisible()) {
            Q_EMIT switchCurrentComposition(m_mixWidget->stackOwner().itemId, m_switchCompoButton->currentData().toString());
        }
    });
    m_switchCompoButton->setToolTip(i18n("Change composition type"));
    m_switchAction = buttonToolbar->addWidget(m_switchCompoButton);
    m_switchAction->setVisible(false);

    // spacer
    QWidget *empty = new QWidget();
    empty->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Maximum);
    buttonToolbar->addWidget(empty);

    m_applyEffectGroups = new QMenu(this);
    m_applyEffectGroups->setIcon(QIcon::fromTheme(QStringLiteral("link")));
    QAction *applyToSameOnly = new QAction(i18n("Apply only to effects with same value"), this);
    applyToSameOnly->setCheckable(true);
    applyToSameOnly->setChecked(KdenliveSettings::applyEffectParamsToGroupWithSameValue());
    connect(applyToSameOnly, &QAction::toggled, this, [](bool enabled) { KdenliveSettings::setApplyEffectParamsToGroupWithSameValue(enabled); });
    m_applyEffectGroups->addAction(applyToSameOnly);
    m_applyEffectGroups->menuAction()->setCheckable(true);
    m_applyEffectGroups->menuAction()->setToolTip(i18n("Apply effect change to all clips in the group…"));
    m_applyEffectGroups->menuAction()->setWhatsThis(
        xi18nc("@info:whatsthis", "When enabled and the clip is in a group, all clips in this group that have the same effect will see the parameters adjusted "
                                  "as well. Deleting an effect will delete it in all clips in the group."));
    buttonToolbar->addAction(m_applyEffectGroups->menuAction());
    m_applyEffectGroups->menuAction()->setChecked(KdenliveSettings::applyEffectParamsToGroup());
    connect(m_applyEffectGroups->menuAction(), &QAction::triggered, this, [this]() {
        KdenliveSettings::setApplyEffectParamsToGroup(m_applyEffectGroups->menuAction()->isChecked());
        Q_EMIT m_effectStackWidget->updateEffectsGroupesInstances();
    });
    m_applyEffectGroups->menuAction()->setVisible(false);

    m_showMaskPanel = new QAction(QIcon::fromTheme(QStringLiteral("path-mask-edit")), QString(), this);
    m_showMaskPanel->setToolTip(i18n("Create an object mask"));
    m_showMaskPanel->setCheckable(true);
    connect(pCore.get(), &Core::switchMaskPanel, this, [this](bool show) {
        m_showMaskPanel->setChecked(show);
        slotShowMaskPanel();
    });
    m_showMaskPanel->setWhatsThis(
        xi18nc("@info:whatsthis", "This shows the mask creation panel. Masks can be used for example to remove the background in a video."));
    connect(m_showMaskPanel, &QAction::triggered, this, &AssetPanel::slotShowMaskPanel);
    buttonToolbar->addAction(m_showMaskPanel);
    m_showMaskPanel->setVisible(false);

    m_saveEffectStack = new QAction(QIcon::fromTheme(QStringLiteral("document-save-all")), QString(), this);
    m_saveEffectStack->setToolTip(i18n("Save Effect Stack…"));
    m_saveEffectStack->setWhatsThis(xi18nc("@info:whatsthis", "Saves the entire effect stack as an XML file for use in other projects."));
    connect(m_saveEffectStack, &QAction::triggered, this, &AssetPanel::slotSaveStack);
    buttonToolbar->addAction(m_saveEffectStack);
    m_saveEffectStack->setVisible(false);

    m_splitButton = new KDualAction(i18n("Normal view"), i18n("Compare effect"), this);
    m_splitButton->setActiveIcon(QIcon::fromTheme(QStringLiteral("view-right-close")));
    m_splitButton->setInactiveIcon(QIcon::fromTheme(QStringLiteral("view-split-left-right")));
    m_splitButton->setCheckable(true);
    m_splitButton->setToolTip(i18n("Compare effect"));
    m_splitButton->setWhatsThis(xi18nc(
        "@info:whatsthis",
        "Turns on or off the split view in the project and/or clip monitor: on the left the clip with effect is shown, on the right the clip without effect."));
    m_splitButton->setVisible(false);
    connect(m_splitButton, &KDualAction::activeChangedByUser, this, &AssetPanel::processSplitEffect);
    buttonToolbar->addAction(m_splitButton);

    m_enableStackButton = new KDualAction(i18n("Effects disabled"), i18n("Effects enabled"), this);
    m_enableStackButton->setWhatsThis(
        xi18nc("@info:whatsthis",
               "Toggles the effect stack to be enabled or disabled. Useful to see the difference between original and edited or to speed up scrubbing."));
    m_enableStackButton->setInactiveIcon(QIcon::fromTheme(QStringLiteral("hint")));
    m_enableStackButton->setActiveIcon(QIcon::fromTheme(QStringLiteral("visibility")));
    connect(m_enableStackButton, &KDualAction::activeChangedByUser, this, &AssetPanel::enableStack);
    m_enableStackButton->setVisible(false);
    buttonToolbar->addAction(m_enableStackButton);
    m_compositionHelpLink = new QAction(QIcon::fromTheme(QStringLiteral("help-about")), QString(), this);
    m_compositionHelpLink->setToolTip(i18n("Open composition documentation in browser"));
    buttonToolbar->addAction(m_compositionHelpLink);
    connect(m_compositionHelpLink, &QAction::triggered, this, [this]() { m_transitionWidget->openCompositionHelp(); });
    m_compositionHelpLink->setVisible(false);
    m_timelineButton = new KDualAction(i18n("Display keyframes in timeline"), i18n("Hide keyframes in timeline"), this);
    m_timelineButton->setWhatsThis(xi18nc("@info:whatsthis", "Toggles the display of keyframes in the clip on the timeline"));
    m_timelineButton->setInactiveIcon(QIcon::fromTheme(QStringLiteral("keyframe-disable")));
    m_timelineButton->setActiveIcon(QIcon::fromTheme(QStringLiteral("keyframe")));
    m_timelineButton->setVisible(false);
    connect(m_timelineButton, &KDualAction::activeChangedByUser, this, &AssetPanel::showKeyframes);
    buttonToolbar->addAction(m_timelineButton);
    m_lay->addWidget(buttonToolbar);
    m_clipActions = new QWidget(this);
    m_clipActions->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto *actions = new QHBoxLayout(m_clipActions);
    actions->setContentsMargins(5, 3, 5, 5);
    auto *addEffect = new QPushButton(i18n("+ Effect"), m_clipActions);
    addEffect->setToolTip(i18n("Add a clip effect or animation"));
    m_addTransition = new QPushButton(i18n("+ Transition"), m_clipActions);
    m_addTransition->setToolTip(i18n("Preview and add a transition between clips"));
    actions->addWidget(addEffect);
    actions->addWidget(m_addTransition);
    m_clipActions->hide();
    connect(addEffect, &QPushButton::clicked, this, [this] {
        const auto owner = m_effectStackWidget->stackOwner();
        if (owner.uuid == pCore->currentTimelineId()) {
            ClipTools::showQuickEffects(pCore->window()->getCurrentTimeline(), owner.itemId);
        }
    });
    connect(m_addTransition, &QPushButton::clicked, this, [this] {
        const auto owner = m_effectStackWidget->stackOwner();
        auto *timeline = pCore->window()->getCurrentTimeline();
        if (timeline && timeline->model()->uuid() == owner.uuid) {
            timeline->controller()->chooseClipTransition(owner.itemId);
        }
    });
    m_lay->addWidget(m_clipActions);
    m_lay->setContentsMargins(0, 0, 0, 0);
    m_lay->setSpacing(0);
    auto *content = new QGridLayout(m_container);
    content->setContentsMargins(0, 0, 0, 0);
    auto *lay = new QVBoxLayout;
    lay->setContentsMargins(0, 0, 0, 0);
    content->addLayout(lay, 0, 0);
    lay->addWidget(m_transitionWidget);
    lay->addWidget(m_mixWidget);
    lay->addWidget(m_effectStackWidget);
    lay->addWidget(m_maskManager);
    m_cutTransitions = new QWidget(m_container);
    auto *cutLayout = new QVBoxLayout(m_cutTransitions);
    cutLayout->setContentsMargins(6, 4, 6, 6);
    auto *back = new QToolButton(m_cutTransitions);
    back->setIcon(QIcon::fromTheme(QStringLiteral("go-previous")));
    back->setToolTip(i18n("Back to effects (Esc)"));
    back->setAccessibleName(i18n("Back to effects"));
    connect(back, &QToolButton::clicked, this, &AssetPanel::closeCutTransitions);
    m_cutTransitionSearch = new QLineEdit(m_cutTransitions);
    m_cutTransitionSearch->setPlaceholderText(i18n("Search transitions"));
    m_cutTransitionSearch->setClearButtonEnabled(true);
    m_cutTransitionSearch->setToolTip(i18n("Find a transition (Ctrl+F)"));
    m_cutTransitionList = new QListWidget(m_cutTransitions);
    auto *applyTransition = new QPushButton(i18n("Add Transition"), m_cutTransitions);
    auto *cutSearchLayout = new QHBoxLayout;
    cutSearchLayout->addWidget(back);
    cutSearchLayout->addWidget(m_cutTransitionSearch, 1);
    cutSearchLayout->addWidget(applyTransition);
    cutLayout->addLayout(cutSearchLayout);
    applyTransition->setToolTip(i18n("Add the selected transition (Ctrl+Enter)"));
    m_cutHint = new QLabel(m_cutTransitions);
    m_cutHint->setWordWrap(true);
    m_cutHint->setText(i18n("To add a transition, place two clips side by side on an unlocked video track."));
    cutLayout->addWidget(m_cutHint);
    m_cutCategories = new QTabBar(m_cutTransitions);
    // Keep Alt+D and Ctrl+Enter in the picker after a category click.
    m_cutCategories->setFocusPolicy(Qt::StrongFocus);
    m_cutCategories->addTab(i18n("All"));
    m_cutCategories->addTab(i18n("Pan"));
    m_cutCategories->addTab(i18n("Rotate"));
    m_cutCategories->addTab(i18n("Zoom"));
    cutLayout->addWidget(m_cutCategories);
    auto *timing = new QHBoxLayout;
    auto *durationLabel = new QLabel(i18n("Duration"), m_cutTransitions);
    m_cutDuration = ClipTools::transitionDurationBox(m_cutTransitions);
    m_cutDuration->setToolTip(i18n("Total time across both clips, from 1 to 5 seconds (Alt+D)"));
    m_cutDuration->setAccessibleName(durationLabel->text());
    auto *timingHint = new QLabel(m_cutTransitions);
    timing->addWidget(durationLabel);
    timing->addWidget(m_cutDuration);
    timing->addWidget(timingHint, 1);
    cutLayout->addLayout(timing);
    cutLayout->addWidget(m_cutTransitionList, 1);
    m_cutTransitionList->setViewMode(QListView::IconMode);
    m_cutTransitionList->setResizeMode(QListView::Adjust);
    m_cutTransitionList->setMovement(QListView::Static);
    m_cutTransitionList->setIconSize(QSize(144, 81));
    m_cutTransitionList->setGridSize(QSize(160, 118));
    m_cutTransitionList->setWordWrap(true);
    m_cutTransitionList->setMouseTracking(true);
    QWidget::setTabOrder(m_cutTransitionSearch, m_cutDuration);
    QWidget::setTabOrder(m_cutDuration, m_cutTransitionList);
    QWidget::setTabOrder(m_cutTransitionList, applyTransition);
    for (auto *child : m_cutTransitions->findChildren<QWidget *>()) {
        child->installEventFilter(this);
    }
    auto updateTiming = [this, timingHint, applyTransition] {
        const auto *item = m_cutTransitionList->currentItem();
        applyTransition->setVisible(bool(m_applyCutTransition));
        applyTransition->setEnabled(item && !item->isHidden());
        if (!item || item->isHidden()) {
            timingHint->setText(i18n("No matches"));
            return;
        }
        const int frames = std::max(2, qRound(m_cutDuration->value() * pCore->getCurrentFps()));
        timingHint->setText(i18n("%1 frames · 1–5 s", frames));
    };
    connect(m_cutTransitionList, &QListWidget::currentRowChanged, this, updateTiming);
    connect(m_cutDuration, &QDoubleSpinBox::valueChanged, this, updateTiming);
    m_cutPreview = new QMovie(this);
    connect(m_cutPreview, &QMovie::frameChanged, this, [this]() {
        if (m_previewItem) {
            m_previewItem->setIcon(QIcon(m_cutPreview->currentPixmap()));
        }
    });
    m_cameraPreview.setInterval(16);
    connect(&m_cameraPreview, &QTimer::timeout, this, [this] {
        if (m_previewItem) {
            const auto preset = ClipTools::Preset(m_previewItem->data(CameraPreset).toInt());
            const int duration = qRound(m_cutDuration->value() * 1000);
            const auto elapsed = m_cameraClock.elapsed() % (duration + 300);
            const auto image = ClipTools::cameraPreview(preset, double(elapsed - 150) / duration);
            m_previewItem->setIcon(QIcon(QPixmap::fromImage(image)));
        }
    });
    connect(m_cutTransitionList, &QListWidget::viewportEntered, this, &AssetPanel::stopCutPreview);
    connect(m_cutTransitionList, &QListWidget::itemEntered, this, [this](QListWidgetItem *item) {
        stopCutPreview();
        m_previewItem = item;
        const QString file = item->data(PreviewFile).toString();
        if (item->data(CameraPreset).isValid()) {
            m_cameraClock.start();
            m_cameraPreview.start();
        } else if (!file.isEmpty()) {
            m_cutPreview->setFileName(file);
            m_cutPreview->start();
        }
    });
    lay->addWidget(m_cutTransitions);

    m_emptyState = new QWidget(m_container);
    m_emptyState->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *emptyLayout = new QVBoxLayout(m_emptyState);
    emptyLayout->setContentsMargins(10, 8, 10, 8);
    emptyLayout->setSpacing(8);
    m_emptyStateIcon = new QLabel(m_emptyState);
    m_emptyStateIcon->setAlignment(Qt::AlignCenter);
    m_emptyStateHint = new QLabel(m_emptyState);
    m_emptyStateHint->setAlignment(Qt::AlignCenter);
    m_emptyStateHint->setWordWrap(true);
    m_emptyStateHint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    emptyLayout->addStretch();
    emptyLayout->addWidget(m_emptyStateIcon);
    emptyLayout->addWidget(m_emptyStateHint);
    emptyLayout->addStretch();
    content->addWidget(m_emptyState, 0, 0);
    const auto styleEmptyState = [this]() {
        auto colors = palette();
        const QColor surface = m_container->palette().window().color();
        const QColor text = ColorContrast::readableTextColor(surface, colors.placeholderText().color());
        colors.setColor(QPalette::WindowText, text);
        m_emptyStateHint->setPalette(colors);

        const QIcon icon(QStringLiteral(":/pics/effect-stack-empty.svg"));
        QImage image = icon.pixmap(QSize(40, 40), devicePixelRatioF()).toImage();
        const QColor tint = ColorContrast::readableTextColor(surface, colors.highlight().color());
        KIconEffect::toMonochrome(image, tint, tint, 1);
        m_emptyStateIcon->setPixmap(QPixmap::fromImage(std::move(image)));
    };
    styleEmptyState();
    connect(pCore.get(), &Core::updatePalette, this, styleEmptyState);

    connect(m_cutTransitionSearch, &QLineEdit::textChanged, this, &AssetPanel::filterCutTransitions);
    connect(m_cutCategories, &QTabBar::currentChanged, this, &AssetPanel::filterCutTransitions);
    connect(applyTransition, &QPushButton::clicked, this, &AssetPanel::applyCutTransition);
    connect(m_cutTransitionList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        if (!item || !m_applyCutTransition) return;
        stopCutPreview();
        bool accepted = false;
        const auto seconds = QInputDialog::getDouble(this, i18n("Transition Duration"), i18n("%1 — duration in seconds (1–5)", item->text()),
                                                     m_cutDuration->value(), ClipTools::MinTransitionSeconds, ClipTools::MaxTransitionSeconds,
                                                     2, &accepted, Qt::WindowFlags(), .05);
        if (accepted && m_applyCutTransition && m_cutTransitionList->currentItem() == item) {
            m_cutDuration->setValue(seconds);
            applyCutTransition();
        }
    });
    connect(m_cutTransitionSearch, &QLineEdit::returnPressed, this, &AssetPanel::applyCutTransition);
    m_sc = new QScrollArea;
    m_sc->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_sc->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_sc->setFrameStyle(QFrame::NoFrame);
    m_sc->setSizePolicy(QSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred));
    m_container->setSizePolicy(QSizePolicy(QSizePolicy::Expanding, QSizePolicy::MinimumExpanding));
    m_sc->setWidgetResizable(true);

    m_lay->addWidget(m_sc);
    m_transformActions = new QWidget(this);
    m_transformActions->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto *transformButtons = new QHBoxLayout(m_transformActions);
    transformButtons->setContentsMargins(5, 3, 5, 5);
    auto *applyTransform = new QPushButton(i18n("Apply (Ctrl+Enter)"), m_transformActions);
    auto *cancelTransform = new QPushButton(i18n("Cancel (Esc)"), m_transformActions);
    applyTransform->setToolTip(i18n("Keep the Transform and close the handles (Enter or Ctrl+Enter)"));
    cancelTransform->setToolTip(i18n("Restore the previous Transform (Esc)"));
    transformButtons->addStretch();
    transformButtons->addWidget(applyTransform);
    transformButtons->addWidget(cancelTransform);
    connect(applyTransform, &QPushButton::clicked, this, [this] { finishTransform(false); });
    connect(cancelTransform, &QPushButton::clicked, this, [this] { finishTransform(true); });
    m_transformActions->hide();
    m_lay->addWidget(m_transformActions);
    m_infoMessage = new KMessageWidget(this);
    m_lay->addWidget(m_infoMessage);
    m_infoMessage->hide();
    m_sc->setWidget(m_container);
    m_transitionWidget->setVisible(false);
    m_mixWidget->setVisible(false);
    m_effectStackWidget->setVisible(false);
    m_maskManager->setVisible(false);
    m_cutTransitions->setVisible(false);
    updateEmptyState();
    connect(this, &AssetPanel::slotSwitchCollapseAll, m_effectStackWidget, &EffectStackView::slotSwitchCollapseAll);
    connect(m_effectStackWidget, &EffectStackView::checkScrollBar, this, &AssetPanel::slotCheckWheelEventFilter);
    connect(m_effectStackWidget, &EffectStackView::scrollView, this, &AssetPanel::scrollTo);
    connect(m_effectStackWidget, &EffectStackView::checkDragScrolling, this, &AssetPanel::checkDragScroll);
    connect(m_effectStackWidget, &EffectStackView::seekToPos, this, &AssetPanel::seekToPos);
    connect(m_effectStackWidget, &EffectStackView::reloadEffect, this, &AssetPanel::reloadEffect);
    connect(m_effectStackWidget, &EffectStackView::abortSam, m_maskManager, &MaskManager::abortPreviewByMonitor);
    connect(m_effectStackWidget, &EffectStackView::effectsCountChanged, this, [&]() {
        if (m_effectStackWidget->isEmpty()) {
            m_splitButton->setActive(false);
        }
        m_splitButton->setEnabled(!m_effectStackWidget->isEmpty());
        updateEmptyState();
    });
    connect(m_maskManager, &MaskManager::progressUpdate, m_effectStackWidget, &EffectStackView::updateSamProgress);
    connect(m_transitionWidget, &TransitionStackView::seekToTransPos, this, &AssetPanel::seekToPos);
    connect(m_mixWidget, &MixStackView::seekToTransPos, this, &AssetPanel::seekToPos);
    connect(m_effectStackWidget, &EffectStackView::updateEnabledState, this,
            [this]() { m_enableStackButton->setActive(m_effectStackWidget->isStackEnabled()); });

    connect(this, &AssetPanel::slotSaveStack, m_effectStackWidget, &EffectStackView::slotSaveStack);
    m_dragScrollTimer.setSingleShot(true);
    m_dragScrollTimer.setInterval(200);
    connect(&m_dragScrollTimer, &QTimer::timeout, this, &AssetPanel::checkDragScroll);
}

AssetPanel::~AssetPanel() = default;

void AssetPanel::setTransformEditor(const std::shared_ptr<EffectItemModel> &effect, const QVariantList &inserted)
{
    if (!effect || effect->getAssetId() != ClipTools::TransformId || effect->getOwnerId().type != KdenliveObjectType::TimelineClip ||
        !effect->isAssetEnabled()) {
        if (m_transform) {
            qApp->removeEventFilter(this);
            m_transformActions->hide();
            m_transform.reset();
        }
        return;
    }
    if (m_transform && m_transform->effect() == effect && inserted.isEmpty()) return;
    m_transform = std::make_unique<ClipTools::TransformEdit>(effect, inserted);
    m_transformActions->show();
    qApp->installEventFilter(this);
}

void AssetPanel::finishTransform(bool cancel)
{
    if (!m_transform) return;
    auto *timeline = pCore->window()->getCurrentTimeline();
    const auto effect = m_transform->effect();
    const auto owner = effect->getOwnerId();
    if (!timeline || timeline->model()->uuid() != owner.uuid || !timeline->model()->isClip(owner.itemId) || !effect->isActive()) {
        setTransformEditor(nullptr);
        return;
    }
    // Focus out commits pending numeric input before accepting or reverting.
    timeline->focusTimeline();
    if (!m_transform || m_transform->effect() != effect) return;
    auto edit = std::move(m_transform);
    qApp->removeEventFilter(this);
    m_transformActions->hide();
    timeline->model()->getClipEffectStack(owner.itemId)->setActiveEffect(-1);
    pCore->getMonitor(effect->monitorId)->slotShowEffectScene(SceneType::MonitorSceneDefault);
    if (cancel) {
        edit->cancel();
        pCore->monitorManager()->refreshTimelineAfterEffect(pCore->getMonitorPosition());
    }
    pCore->window()->showActionStatus(cancel ? i18n("Transform canceled") : i18n("Transform applied"), OperationCompletedMessage, 1800);
}

bool AssetPanel::handleTransformKey(QEvent *event)
{
    const auto *key = static_cast<QKeyEvent *>(event);
    const auto modifiers = key->modifiers() & ~Qt::KeypadModifier;
    const bool cancel = modifiers == Qt::NoModifier && key->key() == Qt::Key_Escape;
    const bool apply = (modifiers == Qt::NoModifier || modifiers == Qt::ControlModifier) &&
                       (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter);
    if ((!apply && !cancel) || QApplication::activeModalWidget() || QApplication::activePopupWidget() || pCore->isMediaCapturing() ||
        pCore->isMediaMonitoring()) return false;
    const auto &effect = m_transform->effect();
    if (!effect->isActive() || !effect->isAssetEnabled() || effect->getOwnerId() != m_effectStackWidget->stackOwner()) return false;
    // The preview may keep keyboard focus on the timeline. Leave other
    // panels (in particular bin search, notes and subtitles) alone.
    auto *focus = QApplication::focusWidget();
    auto *timeline = pCore->window()->getCurrentTimeline();
    auto *monitor = pCore->monitorManager()->timelineMonitor();
    auto inside = [focus](QWidget *widget) { return widget && (widget == focus || widget->isAncestorOf(focus)); };
    if (!inside(m_effectStackWidget) && !inside(m_transformActions) && !inside(timeline) && !inside(monitor) && focus != pCore->window()) return false;
    if (!inside(m_effectStackWidget) && !inside(m_transformActions) &&
        (!monitor || !monitor->effectSceneDisplayed(SceneType::MonitorSceneRotatedGeometry))) return false;
    event->accept();
    if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) {
        if (apply && modifiers == Qt::NoModifier && inside(m_transformActions)) {
            if (auto *button = qobject_cast<QPushButton *>(focus)) {
                button->click();
                return true;
            }
        }
        finishTransform(cancel);
    }
    return true;
}

bool AssetPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (m_transform) {
        if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
            return handleTransformKey(event);
        }
        return false;
    }
    if ((event->type() == QEvent::Leave || event->type() == QEvent::Hide) && watched == m_cutTransitionList->viewport()) {
        stopCutPreview();
    }
    // Reserve these keys only in the picker. In the rest of the window
    // Ctrl+Enter opens Render and Alt+D edits the selected clip's duration.
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        const auto mods = key->modifiers() & ~Qt::KeypadModifier;
        const bool apply = mods == Qt::ControlModifier && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter);
        const bool cancel = mods == Qt::NoModifier && key->key() == Qt::Key_Escape;
        const bool duration = mods == Qt::AltModifier && key->key() == Qt::Key_D;
        const bool find = key->matches(QKeySequence::Find);
        if (apply || cancel || duration || find) {
            event->accept();
            if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) {
                if (apply) {
                    m_cutDuration->interpretText();
                    applyCutTransition();
                } else if (cancel) {
                    closeCutTransitions();
                } else if (duration) {
                    m_cutDuration->setFocus();
                    m_cutDuration->selectAll();
                } else {
                    m_cutTransitionSearch->setFocus();
                    m_cutTransitionSearch->selectAll();
                }
            }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void AssetPanel::applyCutTransition()
{
    const auto *item = m_cutTransitionList->currentItem();
    if (!item || item->isHidden() || !m_applyCutTransition) return;
    const QString outgoing = item->data(OutgoingId).toString();
    const QString incoming = item->data(IncomingId).toString();
    const double seconds = m_cutDuration->value();
    auto apply = std::exchange(m_applyCutTransition, {});
    apply(outgoing, incoming, std::max(2, qRound(seconds * pCore->getCurrentFps())));
}

void AssetPanel::stopCutPreview()
{
    m_cameraPreview.stop();
    m_cutPreview->stop();
    if (auto *item = std::exchange(m_previewItem, nullptr)) {
        item->setIcon(item->data(Poster).value<QIcon>());
    }
}

void AssetPanel::closeCutTransitions()
{
    const auto origin = m_cutOrigin;
    clear();
    auto *timeline = pCore->window()->getCurrentTimeline();
    if (timeline && timeline->model()->uuid() == origin.uuid && timeline->model()->isClip(origin.itemId)) {
        timeline->controller()->showAsset(origin.itemId);
    }
    pCore->window()->focusTimeline();
}

void AssetPanel::filterCutTransitions()
{
    stopCutPreview();
    const auto text = m_cutTransitionSearch->text().trimmed();
    const int category = m_cutCategories->currentIndex();
    int first = -1;
    for (int i = 0; i < m_cutTransitionList->count(); ++i) {
        auto *item = m_cutTransitionList->item(i);
        const auto preset = ClipTools::Preset(item->data(CameraPreset).toInt());
        const bool rotate = preset == ClipTools::Preset::RollLeft || preset == ClipTools::Preset::RollRight;
        const bool matches = category == AllMoves || (category == Pan && ClipTools::isCamera(preset) && !rotate) ||
                             (category == Rotate && (rotate || item->text().contains(QLatin1String("spin"), Qt::CaseInsensitive) ||
                                                     item->text().contains(QLatin1String("rotat"), Qt::CaseInsensitive))) ||
                             (category == Zoom && item->text().contains(QLatin1String("zoom"), Qt::CaseInsensitive));
        item->setHidden(!matches || !item->text().contains(text, Qt::CaseInsensitive));
        if (first < 0 && !item->isHidden()) first = i;
    }
    m_cutTransitionList->setCurrentRow(first);
    m_cutTransitionList->scrollToTop();
}

void AssetPanel::showCutTransitions(std::function<void(const QString &, const QString &, int)> apply, const QString &cutTime)
{
    m_cutOrigin = m_effectStackWidget->stackOwner();
    clear();
    m_applyCutTransition = std::move(apply);
    m_cutTransitionList->clear();
    m_cutTransitionSearch->clear();
    m_cutCategories->setCurrentIndex(AllMoves);
    m_cutHint->setVisible(!m_applyCutTransition);
    QPixmap noPreview(144, 81);
    noPreview.fill(palette().alternateBase().color());
    {
        QPainter painter(&noPreview);
        painter.setPen(palette().text().color());
        painter.drawText(noPreview.rect(), Qt::AlignCenter, i18n("No preview"));
    }
    const auto transitions = EffectsRepository::get()->cutTransitions();
    for (const auto &transition : transitions) {
        auto *item = new QListWidgetItem(transition.name, m_cutTransitionList);
        item->setData(OutgoingId, transition.outgoingId);
        item->setData(IncomingId, transition.incomingId);
        QPixmap poster;
        if (ClipTools::isCamera(ClipTools::Preset(transition.camera))) {
            item->setData(CameraPreset, transition.camera);
            poster = QPixmap::fromImage(ClipTools::cameraPreview(ClipTools::Preset(transition.camera), .395));
        } else {
            const QString preview = QStandardPaths::locate(QStandardPaths::AppDataLocation,
                QStringLiteral("transitions/previews/native/%1.gif").arg(transition.outgoingId));
            item->setData(PreviewFile, preview);
            if (!preview.isEmpty() && !QPixmapCache::find(preview, &poster)) {
                QMovie firstFrame(preview);
                if (firstFrame.jumpToFrame(0)) {
                    poster = firstFrame.currentPixmap();
                    QPixmapCache::insert(preview, poster);
                }
            }
        }
        item->setIcon(QIcon(poster.isNull() ? noPreview : poster));
        item->setData(Poster, item->icon());
        // Keep the playing preview and its caption visible. Only truncated
        // names need a tooltip.
        if (m_cutTransitionList->fontMetrics().horizontalAdvance(transition.name) > m_cutTransitionList->iconSize().width()) {
            item->setToolTip(transition.name);
        }
    }
    m_cutTransitionList->setCurrentRow(0);
    m_assetTitle->setText(cutTime.isEmpty() ? i18n("Transitions") : i18n("Transition at %1", cutTime));
    m_titleAction->setVisible(true);
    m_cutTransitions->setVisible(true);
    updateEmptyState();
    m_cutTransitionSearch->setFocus();
}

void AssetPanel::showTransition(int tid, const std::shared_ptr<AssetParameterModel> &transitionModel)
{
    Q_UNUSED(tid)
    ObjectId id = transitionModel->getOwnerId();
    if (m_transitionWidget->stackOwner() == id) {
        // already on this effect stack, do nothing
        return;
    }
    clear();
    m_switchCompoButton->setCurrentIndex(m_switchCompoButton->findData(transitionModel->getAssetId()));
    m_switchAction->setVisible(true);
    m_transitionWidget->setVisible(true);
    m_compositionHelpLink->setVisible(true);
    m_timelineButton->setVisible(true);
    QSize s = pCore->getCompositionSizeOnTrack(id);
    m_transitionWidget->setModel(transitionModel, s, true);
    updateEmptyState();
}

void AssetPanel::showMix(int cid, const std::shared_ptr<AssetParameterModel> &transitionModel, bool refreshOnly)
{
    if (cid == -1) {
        clear();
        return;
    }
    ObjectId id(KdenliveObjectType::TimelineMix, cid, transitionModel->getOwnerId().uuid);
    if (refreshOnly) {
        if (m_mixWidget->stackOwner() != id) {
            // item not currently displayed, ignore
            return;
        }
    } else {
        if (m_mixWidget->stackOwner() == id) {
            // already on this effect stack, do nothing
            return;
        }
    }
    clear();
    // There is only 1 audio composition, so hide switch combobox
    m_switchAction->setVisible(transitionModel->getAssetId() != QLatin1String("mix"));
    m_mixWidget->setVisible(true);
    m_switchCompoButton->setCurrentIndex(m_switchCompoButton->findData(transitionModel->getAssetId()));
    m_mixWidget->setModel(transitionModel, QSize(), true);
    updateEmptyState();
}

void AssetPanel::showEffectStack(const QString &itemName, const std::shared_ptr<EffectStackModel> &effectsModel, QSize frameSize, bool showKeyframes)
{
    if ((m_effectStackWidget->isVisible() && m_effectStackWidget->isLocked()) || m_maskManager->isLocked()) {
        return;
    }
    if (effectsModel == nullptr) {
        // Item is not ready
        clear();
        return;
    }
    ObjectId id = effectsModel->getOwnerId();
    if (m_effectStackWidget->stackOwner() == id) {
        // already on this effect stack, do nothing
        // Disable split effect in case clip was moved
        if (id.type == KdenliveObjectType::TimelineClip && m_splitButton->isActive()) {
            m_splitButton->setActive(false);
            processSplitEffect(false);
        }
        return;
    }
    clear();
    QString title;
    bool showSplit = false;
    bool enableKeyframes = false;
    switch (id.type) {
    case KdenliveObjectType::TimelineClip:
        title = i18n("%1 effects", itemName);
        showSplit = true;
        enableKeyframes = true;
        break;
    case KdenliveObjectType::TimelineComposition:
        title = i18n("%1 parameters", itemName);
        enableKeyframes = true;
        break;
    case KdenliveObjectType::TimelineTrack:
        title = i18n("Track %1 effects", itemName);
        // TODO: track keyframes
        // enableKeyframes = true;
        break;
    case KdenliveObjectType::BinClip:
        title = i18n("Bin %1 effects", itemName);
        showSplit = true;
        break;
    default:
        title = itemName;
        break;
    }
    m_assetTitle->setText(title);
    m_titleAction->setVisible(true);
    m_applyEffectGroups->menuAction()->setVisible(true);
    m_splitButton->setVisible(showSplit);
    m_saveEffectStack->setVisible(true);
    auto avStack = pCore->assetHasAV(id);
    // Only show on item with video
    m_showMaskPanel->setVisible(avStack.second);
    m_enableStackButton->setVisible(id.type != KdenliveObjectType::TimelineComposition);
    m_enableStackButton->setActive(effectsModel->isStackEnabled());
    if (showSplit) {
        m_splitButton->setEnabled(effectsModel->rowCount() > 0);
    }
    m_timelineButton->setVisible(enableKeyframes);
    m_timelineButton->setActive(showKeyframes);
    m_effectStackWidget->setModel(effectsModel, frameSize);
    m_maskManager->setOwner(id);
    if (m_showMaskPanel->isChecked()) {
        m_maskManager->setVisible(true);
    } else {
        m_effectStackWidget->setVisible(true);
    }
    updateEmptyState();
}

void AssetPanel::clearAssetPanel(int itemId)
{
    if ((m_effectStackWidget->isVisible() && m_effectStackWidget->isLocked()) || m_maskManager->isLocked()) {
        return;
    }
    if (itemId == -1) {
        // reset panel
        clear();
        return;
    }
    ObjectId id = m_effectStackWidget->stackOwner();
    if (id.type == KdenliveObjectType::TimelineClip && id.itemId == itemId) {
        clear();
        return;
    }
    id = m_transitionWidget->stackOwner();
    if (id.type == KdenliveObjectType::TimelineComposition && id.itemId == itemId) {
        clear();
        return;
    }
    id = m_mixWidget->stackOwner();
    if (id.type == KdenliveObjectType::TimelineMix && id.itemId == itemId) {
        clear();
    }
}

void AssetPanel::clear()
{
    if ((m_effectStackWidget->isVisible() && m_effectStackWidget->isLocked()) || m_maskManager->isLocked()) {
        return;
    }
    setTransformEditor(nullptr);
    if (m_splitButton->isActive()) {
        m_splitButton->setActive(false);
        processSplitEffect(false);
    }
    m_titleAction->setVisible(false);
    m_clipActions->hide();
    m_switchAction->setVisible(false);
    m_transitionWidget->setVisible(false);
    m_transitionWidget->unsetModel();
    m_mixWidget->setVisible(false);
    m_mixWidget->unsetModel();
    m_maskManager->setVisible(false);
    m_cutTransitions->setVisible(false);
    stopCutPreview();
    m_applyCutTransition = {};
    m_effectStackWidget->setVisible(false);
    m_splitButton->setVisible(false);
    m_saveEffectStack->setVisible(false);
    m_showMaskPanel->setVisible(false);
    m_compositionHelpLink->setVisible(false);
    m_timelineButton->setVisible(false);
    m_enableStackButton->setVisible(false);
    m_applyEffectGroups->menuAction()->setVisible(false);
    m_effectStackWidget->unsetModel();
    m_maskManager->setOwner(ObjectId(KdenliveObjectType::NoItem, {}));
    m_assetTitle->clear();
    updateEmptyState();
}

void AssetPanel::updateEmptyState()
{
    const bool showStack = !m_effectStackWidget->isHidden();
    const auto owner = m_effectStackWidget->stackOwner();
    const bool clip = showStack && owner.type == KdenliveObjectType::TimelineClip;
    m_clipActions->setVisible(clip);
    m_addTransition->setVisible(clip && pCore->assetHasAV(owner).second);
    const bool showPlaceholder = m_transitionWidget->isHidden() && m_mixWidget->isHidden() && m_maskManager->isHidden() && m_cutTransitions->isHidden()
        && (!showStack || !m_effectStackWidget->hasVisibleControls());

    if (showPlaceholder) {
        m_emptyStateHint->setText(clip ? i18n("Use + Effect to add an effect or animation.") :
                                  showStack ? i18n("Choose an effect to add it here.") : i18n("Select a clip, track, or composition."));
        m_emptyState->raise();
    }
    m_emptyState->setVisible(showPlaceholder);
}

void AssetPanel::processSplitEffect(bool enable)
{
    KdenliveObjectType id = m_effectStackWidget->stackOwner().type;
    if (id == KdenliveObjectType::TimelineClip) {
        Q_EMIT doSplitEffect(enable);
    } else if (id == KdenliveObjectType::BinClip) {
        Q_EMIT doSplitBinEffect(enable);
    }
}

void AssetPanel::showKeyframes(bool enable)
{
    if (m_effectStackWidget->isVisible()) {
        pCore->showClipKeyframes(m_effectStackWidget->stackOwner(), enable);
    } else if (m_transitionWidget->isVisible()) {
        pCore->showClipKeyframes(m_transitionWidget->stackOwner(), enable);
    }
}

ObjectId AssetPanel::effectStackOwner()
{
    if (m_effectStackWidget->isVisible()) {
        return m_effectStackWidget->stackOwner();
    }
    if (m_transitionWidget->isVisible()) {
        return m_transitionWidget->stackOwner();
    }
    if (m_mixWidget->isVisible()) {
        return m_mixWidget->stackOwner();
    }
    return ObjectId();
}

bool AssetPanel::addEffect(const QString &effectId)
{
    if (!m_effectStackWidget->isVisible()) {
        return false;
    }
    return m_effectStackWidget->addEffect(effectId);
}

void AssetPanel::enableStack(bool enable)
{
    if (!m_effectStackWidget->isVisible()) {
        return;
    }
    m_effectStackWidget->enableStack(enable);
}

void AssetPanel::deleteCurrentEffect()
{
    if (m_effectStackWidget->isVisible()) {
        Q_EMIT m_effectStackWidget->removeCurrentEffect();
    }
}

void AssetPanel::collapseCurrentEffect()
{
    if (m_effectStackWidget->isVisible()) {
        m_effectStackWidget->switchCollapsed();
    }
}

void AssetPanel::scrollTo(QRect rect)
{
    // Ensure the scrollview widget adapted its height to the effectstackview height change
    m_sc->widget()->adjustSize();
    if (rect.y() < m_sc->verticalScrollBar()->value()) {
        m_sc->ensureVisible(0, rect.y(), 0, 0);
    } else {
        m_sc->ensureVisible(0, rect.y() + qMin(m_sc->height(), rect.height()), 0, 0);
    }
}

void AssetPanel::checkDragScroll()
{
    if (m_effectStackWidget->dragPos.isNull()) {
        return;
    }
    int dragYPos = m_effectStackWidget->dragPos.y();
    int mousePos = m_effectStackWidget->mapTo(m_sc, m_effectStackWidget->dragPos).y();
    int viewPos = m_sc->verticalScrollBar()->value();
    if (viewPos > 0 && mousePos < 15) {
        m_sc->verticalScrollBar()->setValue(qMax(0, viewPos - m_sc->verticalScrollBar()->singleStep()));
        viewPos -= m_sc->verticalScrollBar()->value();
        m_effectStackWidget->dragPos.setY(dragYPos - viewPos);
        m_dragScrollTimer.start();
    } else if (m_sc->height() - mousePos < 15) {
        m_sc->verticalScrollBar()->setValue(viewPos + m_sc->verticalScrollBar()->singleStep());
        viewPos -= m_sc->verticalScrollBar()->value();
        m_effectStackWidget->dragPos.setY(dragYPos - viewPos);
        m_dragScrollTimer.start();
    }
}

void AssetPanel::slotCheckWheelEventFilter()
{
    // If the effect stack widget has no scrollbar, we will not filter the
    // mouse wheel events, so that user can easily adjust effect params
    bool blockWheel = false;
    if (m_sc->verticalScrollBar() && m_sc->verticalScrollBar()->isVisible()) {
        // widget has scroll bar,
        blockWheel = true;
    }
    Q_EMIT m_effectStackWidget->blockWheelEvent(blockWheel);
}

void AssetPanel::assetPanelWarning(const QString &service, const QString &message, const QString &log)
{
    QString finalMessage;
    if (!service.isEmpty() && EffectsRepository::get()->exists(service)) {
        QString effectName = EffectsRepository::get()->getName(service);
        if (!effectName.isEmpty()) {
            finalMessage = QStringLiteral("<b>") + effectName + QStringLiteral("</b><br />");
        }
    }
    m_infoMessage->clearActions();
    if (!log.isEmpty()) {
        QAction *showLog = new QAction(i18n("Show log"), m_infoMessage);
        m_infoMessage->addAction(showLog);
        connect(showLog, &QAction::triggered, showLog, [log]() { KMessageBox::detailedError(QApplication::activeWindow(), i18n("Detailed log"), log); });
    }
    finalMessage.append(message);
    m_infoMessage->setText(finalMessage);
    m_infoMessage->setWordWrap(message.length() > 35);
    m_infoMessage->setCloseButtonVisible(true);
    m_infoMessage->setMessageType(KMessageWidget::Warning);
    m_infoMessage->animatedShow();
}

void AssetPanel::slotAddRemoveKeyframe()
{
    if (m_effectStackWidget->isVisible()) {
        m_effectStackWidget->addRemoveKeyframe();
    } else if (m_transitionWidget->isVisible()) {
        Q_EMIT m_transitionWidget->addRemoveKeyframe();
    } else if (m_mixWidget->isVisible()) {
        Q_EMIT m_mixWidget->addRemoveKeyframe();
    }
}

void AssetPanel::slotNextKeyframe()
{
    if (m_effectStackWidget->isVisible()) {
        m_effectStackWidget->slotGoToKeyframe(true);
    } else if (m_transitionWidget->isVisible()) {
        Q_EMIT m_transitionWidget->nextKeyframe();
    } else if (m_mixWidget->isVisible()) {
        Q_EMIT m_mixWidget->nextKeyframe();
    }
}

void AssetPanel::slotPreviousKeyframe()
{
    if (m_effectStackWidget->isVisible()) {
        m_effectStackWidget->slotGoToKeyframe(false);
    } else if (m_transitionWidget->isVisible()) {
        Q_EMIT m_transitionWidget->previousKeyframe();
    } else if (m_mixWidget->isVisible()) {
        Q_EMIT m_mixWidget->previousKeyframe();
    }
}

void AssetPanel::updateAssetPosition(int itemId, const QUuid uuid)
{
    if (m_effectStackWidget->isVisible()) {
        ObjectId id(KdenliveObjectType::TimelineClip, itemId, uuid);
        if (m_effectStackWidget->stackOwner() == id) {
            Q_EMIT pCore->getMonitor(Kdenlive::ProjectMonitor)->seekPosition(pCore->getMonitorPosition());
        }
    } else if (m_transitionWidget->isVisible()) {
        ObjectId id(KdenliveObjectType::TimelineComposition, itemId, uuid);
        if (m_transitionWidget->stackOwner() == id) {
            Q_EMIT pCore->getMonitor(Kdenlive::ProjectMonitor)->seekPosition(pCore->getMonitorPosition());
        }
    }
}

void AssetPanel::sendStandardCommand(int command)
{
    if (m_effectStackWidget->isVisible()) {
        m_effectStackWidget->sendStandardCommand(command);
    } else if (m_transitionWidget->isVisible()) {
        Q_EMIT m_transitionWidget->sendStandardCommand(command);
    }
}

void AssetPanel::slotShowMaskPanel()
{
    if (m_showMaskPanel->isChecked()) {
        m_effectStackWidget->setVisible(false);
        m_mixWidget->setVisible(false);
        m_transitionWidget->setVisible(false);
        m_maskManager->setVisible(true);
    } else {
        m_effectStackWidget->setVisible(true);
        m_mixWidget->setVisible(false);
        m_transitionWidget->setVisible(false);
        m_maskManager->setVisible(false);
    }
    updateEmptyState();
}

bool AssetPanel::hasRunningTask() const
{
    if (m_maskManager->jobRunning()) {
        if (KMessageBox::questionTwoActions(QApplication::activeWindow(), i18n("You have a mask job running. Abort the task ?"), {},
                                            KGuiItem(i18nc("@action:button", "Abort Mask Task")), KStandardGuiItem::cancel()) != KMessageBox::PrimaryAction) {
            return true;
        }
        // Abort mask mode
        m_maskManager->abortPreviewByMonitor();
    }
    return false;
}

bool AssetPanel::launchObjectMask()
{
    return m_maskManager->launchSimpleSam();
}
