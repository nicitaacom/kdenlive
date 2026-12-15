/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "clipeditor.h"
#include "preview.h"

#include <KLocalizedString>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace ClipTools {
namespace {
QIcon swatch(const QColor &color)
{
    QPixmap pixmap(28, 20);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QColor(127, 127, 127));
    painter.setBrush(color);
    painter.drawRoundedRect(1, 1, 26, 18, 4, 4);
    return QIcon(pixmap);
}
} // namespace

void ClipEditor::buildScreen(QVBoxLayout *panel)
{
    const QString help = i18n("Transparent areas show the track below. Switch to Matte to check edges. White stays visible and black is removed.");
    m_hint->setText(help);
    panel->addWidget(new QLabel(i18n("Screen color")));
    auto *colorRow = new QHBoxLayout;
    auto *color = new QPushButton;
    color->setAccessibleName(i18n("Choose screen color"));
    auto *picker = new QPushButton(QIcon::fromTheme(QStringLiteral("color-picker")), i18n("Pick from clip"));
    picker->setCheckable(true);
    colorRow->addWidget(color, 1);
    colorRow->addWidget(picker, 1);
    panel->addLayout(colorRow);
    auto *samples = new QHBoxLayout;
    auto *green = new QPushButton(swatch(Qt::green), i18n("Green"));
    auto *blue = new QPushButton(swatch(Qt::blue), i18n("Blue"));
    auto *automatic = new QPushButton(i18n("Auto"));
    automatic->setToolTip(i18n("Sample the most common screen color around the frame edges"));
    samples->addWidget(green);
    samples->addWidget(blue);
    samples->addWidget(automatic);
    panel->addLayout(samples);
    panel->addSpacing(8);

    auto showColor = [this, color] {
        color->setText(m_key.color.name().toUpper());
        color->setIcon(swatch(m_key.color));
    };
    showColor();
    connect(picker, &QPushButton::toggled, this, [this, help](bool on) {
        stop();
        m_picking = on;
        m_view->setEnabled(!on);
        m_play->setEnabled(!on);
        m_hint->setText(on ? i18n("Click the background in the original frame to sample its color. Click Pick from clip again to cancel.") : help);
        refresh();
    });
    auto choose = [this, picker, showColor, help](QColor c) {
        if (!c.isValid()) return;
        m_key.color = c;
        picker->setChecked(false);
        showColor();
        if (m_view->currentIndex() == 1) m_view->setCurrentIndex(0);
        m_hint->setText(help);
        refresh();
    };
    m_preview->sampled = [this, choose](QPointF p) { choose(sampleColor(m_frame, p)); };
    connect(color, &QPushButton::clicked, this, [this, choose] {
        stop();
        choose(QColorDialog::getColor(m_key.color, this, i18n("Screen color")));
    });
    connect(green, &QPushButton::clicked, this, [choose] { choose(Qt::green); });
    connect(blue, &QPushButton::clicked, this, [choose] { choose(Qt::blue); });
    connect(automatic, &QPushButton::clicked, this, [this, choose] {
        const QColor estimate = estimateScreen(m_frame);
        if (!estimate.isValid()) {
            m_hint->setText(i18n("No consistent screen color found at the edges. Use Pick from clip."));
        } else {
            choose(estimate);
        }
    });
    auto update = [this] {
        if (m_view->currentIndex() == 1) m_view->setCurrentIndex(0);
        refresh();
    };
    auto *tolerance = addSlider(panel, i18n("Tolerance"), m_key.tolerance, 0, 100, 1, 1, QStringLiteral("%"), update);
    auto *softness = addSlider(panel, i18n("Edge softness"), m_key.softness, 0, 100, 1, 1, QStringLiteral("%"), update);
    auto *spill = addSlider(panel, i18n("Spill suppression"), m_key.spill, 0, 100, 1, 1, QStringLiteral("%"), update);
    auto *shrink = addSlider(panel, i18n("Edge cleanup"), m_key.shrink, 0, 100, 1, 1, QStringLiteral("%"), update);
    tolerance->setToolTip(i18n("Increase to remove more shades of the background color"));
    softness->setToolTip(i18n("Feather the transition between the subject and the background"));
    spill->setToolTip(i18n("Reduce green or blue light reflected onto the subject"));
    shrink->setToolTip(i18n("Shrink the matte slightly to remove an outline around the subject"));
    panel->addSpacing(8);
    auto *backgroundRow = new QHBoxLayout;
    backgroundRow->addWidget(new QLabel(i18n("Preview background")));
    auto *backdrop = new QComboBox;
    backdrop->addItem(i18n("Checkerboard"), QColor());
    backdrop->addItem(i18n("Black"), QColor(Qt::black));
    backdrop->addItem(i18n("White"), QColor(Qt::white));
    backdrop->setToolTip(i18n("Only affects this preview"));
    connect(backdrop, &QComboBox::currentIndexChanged, this, [this, backdrop] { m_preview->setBackdrop(backdrop->currentData().value<QColor>()); });
    backgroundRow->addWidget(backdrop, 1);
    panel->addLayout(backgroundRow);
    panel->addStretch();
    m_reset = [=, this] {
        m_key = {};
        choose(m_key.color);
        tolerance->setValue(m_key.tolerance);
        softness->setValue(m_key.softness);
        spill->setValue(m_key.spill);
        shrink->setValue(m_key.shrink);
        backdrop->setCurrentIndex(0);
        m_view->setCurrentIndex(0);
    };
}
} // namespace ClipTools
