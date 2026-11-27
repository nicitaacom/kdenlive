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
#include <QMenuBar>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOptionMenuItem>
#include <QStyleOptionTab>
#include <QStyleOptionToolBar>
#include <QTabBar>
#include <QWidget>

namespace {
constexpr auto menuBarProperty = "kdenliveEditorMenuBar";
constexpr auto menuRowDividersProperty = "kdenliveMenuRowDividers";

bool isEditorMenuBar(const QWidget *widget)
{
    return widget && widget->property(menuBarProperty).toBool();
}

void drawBarSurface(const QStyleOption &option, QPainter *painter, Qt::Edge edge = Qt::BottomEdge)
{
    const QRect rect = option.rect;
    const QColor background = option.palette.button().color();
    const QColor divider = KColorUtils::mix(background, option.palette.buttonText().color(), 0.15);
    painter->fillRect(rect, background);
    switch (edge) {
    case Qt::TopEdge:
    case Qt::BottomEdge:
        painter->fillRect(rect.left(), edge == Qt::TopEdge ? rect.top() : rect.bottom(), rect.width(), 1, divider);
        break;
    case Qt::LeftEdge:
    case Qt::RightEdge:
        painter->fillRect(edge == Qt::LeftEdge ? rect.left() : rect.right(), rect.top(), 1, rect.height(), divider);
        break;
    }
}

QColor drawMenuBarInteraction(const QStyleOption &option, bool selected, QPainter *painter)
{
    const QColor background = option.palette.button().color();
    const bool pressed = option.state.testFlag(QStyle::State_Sunken);
    if (!option.state.testFlag(QStyle::State_Enabled) || (!selected && !pressed)) {
        return background;
    }

    const QColor accent = option.palette.highlight().color();
    const QColor surface = KColorUtils::mix(background, accent, pressed ? 0.23 : 0.14);
    const QRect highlight = option.rect.adjusted(1, 1, -1, -1);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(surface);
    painter->drawRoundedRect(highlight, 4, 4);
    if (highlight.width() > 8) {
        painter->fillRect(highlight.left() + 4, highlight.bottom(), highlight.width() - 8, 1, KColorUtils::mix(surface, accent, pressed ? 0.8 : 0.55));
    }
    painter->restore();
    return surface;
}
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

int UiDensityStyle::styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *returnData) const
{
    if (hint == SH_MenuBar_MouseTracking && isEditorMenuBar(widget)) {
        return true;
    }
    return QProxyStyle::styleHint(hint, option, widget, returnData);
}

QSize UiDensityStyle::sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &contentsSize, const QWidget *widget) const
{
    QSize size = QProxyStyle::sizeFromContents(type, option, contentsSize, widget);
    if (type == CT_PushButton || type == CT_ToolButton) {
        const int extra = m_density == Default ? 2 : (m_density == Compact ? 0 : -2);
        size += QSize(extra, extra);
    }
    if (type == CT_MenuItem && (!widget || !widget->property(menuRowDividersProperty).toBool())) {
        const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
        if (item && item->menuItemType != QStyleOptionMenuItem::Separator) {
            size.rheight() += m_density == Default ? 4 : 2;
            size.rwidth() += 8;
        }
    }
    return size.expandedTo(QSize(1, 1));
}

void UiDensityStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const
{
    if (element == PE_PanelMenu && option) {
        painter->save();
        painter->fillRect(option->rect, option->palette.window());
        painter->setPen(QPen(option->palette.midlight().color(), 1));
        painter->drawRect(option->rect.adjusted(0, 0, -1, -1));
        painter->restore();
        return;
    }
    if (element == PE_PanelMenuBar && option && isEditorMenuBar(widget)) {
        drawBarSurface(*option, painter);
        return;
    }
    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

void UiDensityStyle::drawControl(ControlElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const
{
    if (element == CE_ToolBar) {
        if (const auto *toolbar = qstyleoption_cast<const QStyleOptionToolBar *>(option)) {
            Qt::Edge edge = Qt::BottomEdge;
            switch (toolbar->toolBarArea) {
            case Qt::BottomToolBarArea:
                edge = Qt::TopEdge;
                break;
            case Qt::LeftToolBarArea:
                edge = Qt::RightEdge;
                break;
            case Qt::RightToolBarArea:
                edge = Qt::LeftEdge;
                break;
            default:
                break;
            }
            drawBarSurface(*toolbar, painter, edge);
            return;
        }
    }
    if (element == CE_MenuBarEmptyArea && option && isEditorMenuBar(widget)) {
        drawBarSurface(*option, painter);
        return;
    }
    if (element == CE_MenuBarItem && isEditorMenuBar(widget)) {
        if (const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option)) {
            if (item->rect.bottom() == item->menuRect.bottom()) {
                drawBarSurface(*item, painter);
            } else {
                painter->fillRect(item->rect, item->palette.button());
            }
            const QColor surface = drawMenuBarInteraction(*item, item->state.testFlag(State_Selected), painter);
            const bool enabled = item->state.testFlag(State_Enabled);
            if (!item->icon.isNull()) {
                const int extent = pixelMetric(PM_SmallIconSize, item, widget);
                const QPixmap icon = item->icon.pixmap(QSize(extent, extent), painter->device()->devicePixelRatio(), enabled ? QIcon::Normal : QIcon::Disabled);
                drawItemPixmap(painter, item->rect, Qt::AlignCenter, icon);
            } else {
                QPalette palette = item->palette;
                if (enabled) {
                    palette.setColor(QPalette::ButtonText, ColorContrast::readableTextColor(surface, palette.buttonText().color()));
                }
                int flags = Qt::AlignCenter | Qt::TextShowMnemonic | Qt::TextSingleLine;
                if (!styleHint(SH_UnderlineShortcut, item, widget)) {
                    flags |= Qt::TextHideMnemonic;
                }
                drawItemText(painter, item->rect, flags, palette, enabled, item->text, QPalette::ButtonText);
            }
            return;
        }
    }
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

void UiDensityStyle::drawComplexControl(ComplexControl control, const QStyleOptionComplex *option, QPainter *painter, const QWidget *widget) const
{
    if (control == CC_ToolButton && option && widget && widget->objectName() == QLatin1String("qt_menubar_ext_button")
        && isEditorMenuBar(widget->parentWidget())) {
        // The native overflow button can retain its construction-time palette independently of its menu bar.
        QStyleOption appearance(*option);
        appearance.palette = widget->parentWidget()->palette();
        appearance.palette.setCurrentColorGroup(option->palette.currentColorGroup());
        drawBarSurface(appearance, painter);
        const QColor surface = drawMenuBarInteraction(appearance, appearance.state.testFlag(State_MouseOver), painter);
        const QColor glyph = ColorContrast::readableTextColor(surface, appearance.palette.buttonText().color());
        const QPointF center = QRectF(option->rect).center();
        const qreal direction = option->direction == Qt::RightToLeft ? -1.0 : 1.0;
        QPainterPath arrow;
        arrow.moveTo(center + QPointF(-2 * direction, -4));
        arrow.lineTo(center + QPointF(2 * direction, 0));
        arrow.lineTo(center + QPointF(-2 * direction, 4));
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(glyph, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPath(arrow);
        painter->restore();
        return;
    }
    QProxyStyle::drawComplexControl(control, option, painter, widget);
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

void styleEditorMenuBar(QMenuBar *menuBar)
{
    menuBar->setProperty(menuBarProperty, true);
    menuBar->setMouseTracking(true);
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
