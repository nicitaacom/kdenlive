/*
    SPDX-FileCopyrightText: 2025 Kdenlive contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "styledspinbox.hpp"

#include "colorcontrast.h"
#include <QApplication>
#include <QPalette>

namespace {
void applyValuePalette(QWidget *widget, bool neutral)
{
    const QPalette palette = widget->parentWidget() ? widget->parentWidget()->palette() : QApplication::palette(widget);
    QPalette adjustment = palette;
    if (widget->isEnabled() && !neutral) {
        for (const auto group : {QPalette::Active, QPalette::Inactive}) {
            adjustment.setColor(group, QPalette::Text,
                                ColorContrast::readableTextColor(palette.color(group, QPalette::Base), palette.color(group, QPalette::Highlight)));
        }
    }
    widget->setPalette(adjustment);
}
}

StyledDoubleSpinBox::StyledDoubleSpinBox(double neutral, QWidget *parent)
    : QDoubleSpinBox(parent)
    , m_neutral(neutral)
{
    connect(this, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &StyledDoubleSpinBox::updateStyle);
}

void StyledDoubleSpinBox::setNeutralPosition(double neutral)
{
    m_neutral = neutral;
    updateStyle(value());
}

void StyledDoubleSpinBox::updateStyle(double value)
{
    applyValuePalette(this, qFuzzyCompare(value, m_neutral));
}

bool StyledDoubleSpinBox::event(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange || event->type() == QEvent::PaletteChange) {
        updateStyle(value());
    }
    return QDoubleSpinBox::event(event);
}

StyledSpinBox::StyledSpinBox(int neutral, QWidget *parent)
    : QSpinBox(parent)
    , m_neutral(neutral)
{
    connect(this, QOverload<int>::of(&QSpinBox::valueChanged), this, &StyledSpinBox::updateStyle);
}

void StyledSpinBox::setNeutralPosition(int neutral)
{
    m_neutral = neutral;
    updateStyle(value());
}

void StyledSpinBox::updateStyle(int value)
{
    applyValuePalette(this, value == m_neutral);
}

bool StyledSpinBox::event(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange || event->type() == QEvent::PaletteChange) {
        updateStyle(value());
    }
    return QSpinBox::event(event);
}
