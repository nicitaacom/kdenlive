/*
    SPDX-FileCopyrightText: Kdenlive contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "uidensitystyle.h"

#include "colorcontrast.h"

#include <KColorUtils>
#include <QAction>
#include <QApplication>
#include <QLayout>
#include <QMenu>
#include <QPainter>
#include <QTabBar>
#include <QStyleOptionMenuItem>
#include <QStyleOptionTab>
#include <QWidget>

namespace {
constexpr auto menuRowDividersProperty = "kdenliveMenuRowDividers";
}

UiDensityStyle::UiDensityStyle(const QString &baseStyle, Density density)
    : QProxyStyle(baseStyle)
    , m_density(density)
{
}

void UiDensityStyle::setDensity(Density density)
{
    if (m_density == density) {
        return;
    }
    m_density = density;
    if (auto *app = qobject_cast<QApplication *>(QApplication::instance())) {
        // Style metrics are queried by layouts on demand. Invalidate existing
        // widget geometry so a runtime density change takes effect immediately.
        const auto widgets = app->allWidgets();
        for (QWidget *widget : widgets) {
            widget->updateGeometry();
            if (QLayout *layout = widget->layout()) {
                layout->invalidate();
                layout->activate();
            }
            widget->update();
        }
    }
}

int UiDensityStyle::density() const
{
    return m_density;
}

int UiDensityStyle::pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const
{
    const int base = QProxyStyle::pixelMetric(metric, option, widget);
    const int padding = m_density == Default ? 8 : (m_density == Compact ? 4 : 2);
    const int gap = m_density == Default ? 4 : (m_density == Compact ? 2 : 0);
    switch (metric) {
    case PM_ButtonMargin:
        return padding;
    case PM_ToolBarItemSpacing:
    case PM_MenuBarItemSpacing:
        return gap;
    case PM_ToolBarItemMargin:
        return m_density == Default ? 4 : (m_density == Compact ? 2 : 0);
    default:
        return base;
    }
}

QSize UiDensityStyle::sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &contentsSize, const QWidget *widget) const
{
    QSize size = QProxyStyle::sizeFromContents(type, option, contentsSize, widget);
    if (type == CT_PushButton || type == CT_ToolButton) {
        const int extra = m_density == Default ? 2 : (m_density == Compact ? 0 : -2);
        size += QSize(extra, extra);
    }
    return size.expandedTo(QSize(1, 1));
}

void UiDensityStyle::drawControl(ControlElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const
{
    if (element == CE_TabBarTabShape && option) {
        QProxyStyle::drawControl(element, option, painter, widget);
        const auto *tabOption = qstyleoption_cast<const QStyleOptionTab *>(option);
        if (!tabOption || (tabOption->shape != QTabBar::RoundedNorth && tabOption->shape != QTabBar::TriangularNorth)) {
            return;
        }
        painter->save();
        painter->setPen(QPen(option->palette.midlight().color(), 1));
        painter->drawLine(option->rect.right(), option->rect.top(), option->rect.right(), option->rect.bottom());
        if (option->state & State_Selected) {
            painter->setPen(QPen(option->palette.color(QPalette::Highlight), 2));
            painter->drawLine(option->rect.left(), option->rect.top(), option->rect.right(), option->rect.top());
        }
        painter->restore();
        return;
    }
    if (element == CE_TabBarTabLabel && option && (option->state & State_Selected)) {
        auto *tabOption = static_cast<const QStyleOptionTab *>(option);
        QStyleOptionTab adjusted(*tabOption);
        // Selected tabs use HighlightedText in the base style. That role may
        // be intended for a bright selection fill, while Kdenlive's tab style
        // keeps the tab surface dark and only draws a colored accent. Resolve
        // the text against the actual tab surface instead of blindly reusing
        // HighlightedText (which can become black on black in custom themes).
        const QColor tabBackground = adjusted.palette.color(QPalette::Window);
        const QColor tabText = ColorContrast::readableTextColor(tabBackground, adjusted.palette.color(QPalette::WindowText));
        adjusted.palette.setColor(QPalette::WindowText, tabText);
        adjusted.palette.setColor(QPalette::ButtonText, tabText);
        adjusted.palette.setColor(QPalette::HighlightedText, tabText);
        QProxyStyle::drawControl(element, &adjusted, painter, widget);
        return;
    }
    if (element == CE_MenuItem && widget && widget->property(menuRowDividersProperty).toBool()) {
        const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
        if (item && (item->menuItemType == QStyleOptionMenuItem::Normal || item->menuItemType == QStyleOptionMenuItem::DefaultItem
                     || item->menuItemType == QStyleOptionMenuItem::SubMenu)) {
            const bool selected = item->state.testFlag(State_Enabled) && item->state.testFlag(State_Selected);
            const QColor background = item->palette.window().color();
            const QColor foreground = item->palette.windowText().color();
            QColor divider = KColorUtils::mix(background, foreground, 0.15);
            if (selected) {
                const QColor accent = item->palette.highlight().color();
                const QColor surface = KColorUtils::mix(background, accent, 0.17);
                painter->fillRect(item->rect, surface);
                QStyleOptionMenuItem contents(*item);
                // The copied option contains the base fields only.
                contents.version = QStyleOptionMenuItem::Version;
                contents.state &= ~(State_Selected | State_MouseOver);
                contents.palette.setColor(QPalette::Window, surface);
                contents.palette.setColor(QPalette::Base, surface);
                contents.palette.setColor(QPalette::Button, surface);
                const QColor text = ColorContrast::readableTextColor(surface, foreground);
                contents.palette.setColor(QPalette::WindowText, text);
                contents.palette.setColor(QPalette::Text, text);
                contents.palette.setColor(QPalette::ButtonText, text);
                QProxyStyle::drawControl(element, &contents, painter, widget);
                divider = KColorUtils::mix(surface, accent, 0.6);
            } else {
                QProxyStyle::drawControl(element, item, painter, widget);
            }
            painter->fillRect(item->rect.left(), item->rect.bottom(), item->rect.width(), 1, divider);
            return;
        }
    }
    QProxyStyle::drawControl(element, option, painter, widget);
}

void applyUiDensity(int density)
{
    auto *app = qobject_cast<QApplication *>(QApplication::instance());
    if (!app) {
        return;
    }
    density = qBound(int(UiDensityStyle::Default), density, int(UiDensityStyle::Minimalist));
    if (auto *style = dynamic_cast<UiDensityStyle *>(app->style())) {
        style->setDensity(static_cast<UiDensityStyle::Density>(density));
        return;
    }

    const QString baseStyle = app->style()->objectName();
    app->setStyle(new UiDensityStyle(baseStyle, static_cast<UiDensityStyle::Density>(density)));
}

void addMenuRowDividers(QMenu *menu)
{
    if (menu->property(menuRowDividersProperty).toBool()) {
        return;
    }
    menu->setProperty(menuRowDividersProperty, true);
    for (const QAction *action : menu->actions()) {
        if (QMenu *submenu = action->menu()) {
            addMenuRowDividers(submenu);
        }
    }
}
