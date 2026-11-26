/*
    SPDX-FileCopyrightText: 2025 Jean-Baptiste Mardelle <jb@kdenlive.org>

SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "kddocksetup.h"
#include "core.h"
#include "kdenlivesettings.h"
#include "utils/colorcontrast.h"

#include <KAcceleratorManager>

#include <kddockwidgets/core/DockRegistry.h>
#include <kddockwidgets/core/FloatingWindow.h>
#include <kddockwidgets/core/indicators/SegmentedDropIndicatorOverlay.h>
#include <kddockwidgets/qtwidgets/views/DockWidget.h>
#include <kddockwidgets/qtwidgets/views/FloatingWindow.h>
#include <kddockwidgets/qtwidgets/views/SegmentedDropIndicatorOverlay.h>

#include <QActionEvent>
#include <QApplication>
#include <QCoreApplication>
#include <QHoverEvent>
#include <QMouseEvent>
#include <QToolButton>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLayout>
#include <QMenu>
#include <QPainter>
#include <QProxyStyle>
#include <QScopedValueRollback>
#include <QScreen>
#include <QStyleFactory>
#include <QTabBar>
#include <QTimer>
#include <QWindow>

#include <utility>

namespace {
class MenuHoverIndicator : public QWidget
{
public:
    explicit MenuHoverIndicator(QMenuBar *bar)
        : QWidget(bar)
        , m_bar(bar)
        , m_overflow(bar->findChild<QToolButton *>(QStringLiteral("qt_menubar_ext_button"), Qt::FindDirectChildrenOnly))
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(m_bar->rect());
        m_bar->setAttribute(Qt::WA_Hover);
        m_bar->setMouseTracking(true);
        m_bar->installEventFilter(this);
        if (m_overflow) {
            m_overflow->installEventFilter(this);
        }
        show();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_bar) {
            switch (event->type()) {
            case QEvent::HoverEnter:
            case QEvent::HoverMove:
                updateHover(static_cast<QHoverEvent *>(event)->position().toPoint());
                break;
            case QEvent::MouseMove:
                updateHover(static_cast<QMouseEvent *>(event)->position().toPoint());
                break;
            case QEvent::HoverLeave:
            case QEvent::Leave:
            case QEvent::Hide:
            case QEvent::ActionChanged:
            case QEvent::ActionRemoved:
            case QEvent::ActionAdded:
                clearHover();
                break;
            case QEvent::Resize:
                setGeometry(m_bar->rect());
                clearHover();
                break;
            case QEvent::StyleChange:
                clearHover();
                // QMenuBar applies the style's tracking preference in its own changeEvent.
                QTimer::singleShot(0, this, [this]() { m_bar->setMouseTracking(true); });
                break;
            default:
                break;
            }
        } else if (event->type() == QEvent::Enter && watched == m_overflow) {
            clearHover();
        }
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent *) override
    {
        if (m_hoverRect.isEmpty()) {
            return;
        }
        QPainter painter(this);
        QColor color = palette().highlight().color();
        painter.fillRect(m_hoverRect.left(), m_hoverRect.bottom() - 1, m_hoverRect.width(), 2, color);
        color.setAlpha(42);
        painter.fillRect(m_hoverRect.adjusted(0, 0, 0, -2), color);
    }

private:
    void clearHover()
    {
        m_hovered.clear();
        const QRect oldRect = std::exchange(m_hoverRect, QRect());
        if (!oldRect.isEmpty()) {
            update(oldRect);
        }
    }

    void updateHover(const QPoint &position)
    {
        if (m_overflow && m_overflow->isVisible() && m_overflow->geometry().contains(position)) {
            clearHover();
            return;
        }
        QAction *action = m_bar->actionAt(position);
        if (action == m_hovered) {
            return;
        }
        if (!action || !action->isEnabled()) {
            clearHover();
            return;
        }
        // The indicator stays mapped. Showing or hiding a child under the
        // pointer makes KDE recompute accelerators for the window.
        m_hovered = action;
        const QRect oldRect = m_hoverRect;
        m_hoverRect = m_bar->actionGeometry(action).adjusted(1, 0, -1, 0);
        update(QRegion(oldRect) | m_hoverRect);
    }

    QMenuBar *const m_bar;
    QPointer<QToolButton> m_overflow;
    QPointer<QAction> m_hovered;
    QRect m_hoverRect;
};
}

DockMenuBar::DockMenuBar(QMenuBar *source, QWidget *dockWindow, QWidget *window)
    : QObject(window)
    , m_source(source)
    , m_dockWindow(dockWindow)
    , m_window(window)
{
    source->setNativeMenuBar(false);
    new MenuHoverIndicator(source);
    qApp->installEventFilter(this);
    updateDock();
}

void DockMenuBar::attachMenu(QAction *action)
{
    if (QMenu *menu = action->menu()) {
        // The XMLGUI menu bar remains the action container and visibility setting,
        // but only this dock menu bar handles keyboard navigation. Keep popups
        // owned by the window so disabling the source does not disable its menus.
        if (menu->parentWidget() == m_source) {
            const bool explicitlyDisabled = menu->testAttribute(Qt::WA_ForceDisabled);
            menu->setParent(m_window, menu->windowFlags());
            menu->setEnabled(!explicitlyDisabled);
        }
    }
}

void DockMenuBar::scheduleUpdate()
{
    if (m_inUpdate || m_updatePending) {
        return;
    }
    m_updatePending = true;
    QTimer::singleShot(0, this, [this]() {
        m_updatePending = false;
        updateDock();
    });
}

void DockMenuBar::updateDock()
{
    const QScopedValueRollback updating(m_inUpdate, true);
    if (!m_bar) {
        // Layout restoration deletes dock contents. Recreate the presentation
        // while XMLGUI keeps the shared actions and menus owned by the window.
        m_bar = new QMenuBar(m_window);
        m_bar->setObjectName(QStringLiteral("dockMenuBar"));
        m_bar->setNativeMenuBar(false);
        // The source already supplies the mnemonics for these same actions.
        KAcceleratorManager::setNoAccel(m_bar);
        new MenuHoverIndicator(m_bar);
        // The dock width determines which menus fit; QMenuBar provides overflow.
        m_bar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        m_bar->addActions(m_source->actions());
    }
    KDDockWidgets::QtWidgets::Group *host = nullptr;
    QPoint hostPosition;
    for (auto group : m_dockWindow->findChildren<KDDockWidgets::QtWidgets::Group *>()) {
        if (!group->isVisible() || !group->group()->isInMainWindow()) {
            continue;
        }
        bool previewOrTimeline = false;
        for (auto dock : group->group()->dockWidgets()) {
            const QString name = dock->uniqueName();
            if (name == QLatin1String("clipmonitor") || name == QLatin1String("projectmonitor") || name == QLatin1String("timeline")) {
                previewOrTimeline = true;
                break;
            }
        }
        if (previewOrTimeline) {
            continue;
        }
        const QPoint position = group->QWidget::mapTo(m_dockWindow, QPoint(0, 0));
        if (!host || position.x() < hostPosition.x() || (position.x() == hostPosition.x() && position.y() < hostPosition.y())) {
            host = group;
            hostPosition = position;
        }
    }

    if (host != m_host || (host && m_bar->parentWidget() != host)) {
        if (m_host && m_host->layout()) {
            m_host->layout()->setMenuBar(nullptr);
        }
        disconnect(m_hostDestroyed);
        m_bar->setParent(m_window);
        m_host = host;
        if (host) {
            host->layout()->setMenuBar(m_bar);
            m_hostDestroyed = connect(host, &QObject::destroyed, this, &DockMenuBar::scheduleUpdate);
        }
    }

    if (host) {
        for (auto action : m_bar->actions()) {
            attachMenu(action);
        }
        if (m_source->maximumHeight() != 0) {
            m_source->setFixedHeight(0);
        }
        m_source->setEnabled(false);
        const bool wantVisible = !m_source->isHidden();
        if (m_bar->isVisible() != wantVisible) {
            m_bar->setVisible(wantVisible);
        }
    } else {
        // Monitors and the timeline are not menu hosts. Keep the window menu.
        m_source->setMinimumHeight(0);
        m_source->setMaximumHeight(QWIDGETSIZE_MAX);
        m_source->setEnabled(true);
        if (!m_bar->isHidden()) {
            m_bar->hide();
        }
    }
}

bool DockMenuBar::eventFilter(QObject *object, QEvent *event)
{
    if (m_inUpdate || object == m_bar) {
        return QObject::eventFilter(object, event);
    }
    if (object == m_source) {
        if (event->type() == QEvent::ActionAdded) {
            auto actionEvent = static_cast<QActionEvent *>(event);
            if (m_bar) {
                m_bar->insertAction(actionEvent->before(), actionEvent->action());
            }
            attachMenu(actionEvent->action());
        } else if (event->type() == QEvent::ActionRemoved) {
            if (m_bar) {
                m_bar->removeAction(static_cast<QActionEvent *>(event)->action());
            }
        } else if (event->type() == QEvent::Show || event->type() == QEvent::Hide) {
            if (m_bar) {
                m_bar->setVisible(m_host && !m_source->isHidden());
            }
        }
    }
    switch (event->type()) {
    case QEvent::Resize:
        if (object == m_dockWindow) {
            scheduleUpdate();
        }
        break;
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::Move:
        if (auto group = qobject_cast<KDDockWidgets::QtWidgets::Group *>(object); group && (group == m_host || m_dockWindow->isAncestorOf(group))) {
            scheduleUpdate();
        }
        break;
    case QEvent::ParentChange:
        if (auto group = qobject_cast<KDDockWidgets::QtWidgets::Group *>(object); group && (group == m_host || m_dockWindow->isAncestorOf(group))) {
            scheduleUpdate();
        } else if (auto dock = qobject_cast<KDDockWidgets::QtWidgets::DockWidget *>(object); dock && m_dockWindow->isAncestorOf(dock)) {
            scheduleUpdate();
        }
        break;
    default:
        break;
    }
    return QObject::eventFilter(object, event);
}

namespace {
constexpr auto hiddenWithMainWindow = "kdenliveHiddenWithMainWindow";
constexpr auto floatingPositionOnExpose = "kdenliveFloatingPositionOnExpose";

void keepTitleBarOnScreen(KDDockWidgets::Core::FloatingWindow *dockWindow, QWidget *window, QWidget *mainWindow)
{
    if (!window->isVisible() || window->isMaximized() || window->isMinimized() || QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        return;
    }
    const QRect titleBar = dockWindow->dragRect();
    if (!titleBar.isValid()) {
        return;
    }
    // A sliver of the window's contents is insufficient for moving it.
    for (const QScreen *screen : QGuiApplication::screens()) {
        const QRect reachable = screen->availableGeometry().intersected(titleBar);
        if (reachable.height() == titleBar.height() && reachable.width() >= qMin(80, titleBar.width())) {
            return;
        }
    }
    const QScreen *screen = QGuiApplication::screenAt(titleBar.center());
    if (!screen) {
        screen = mainWindow->screen();
    }
    if (screen) {
        const QRect available = screen->availableGeometry();
        const QPoint reachable(qBound(available.left(), titleBar.left(), qMax(available.left(), available.right() - titleBar.width() + 1)),
                               qBound(available.top(), titleBar.top(), qMax(available.top(), available.bottom() - titleBar.height() + 1)));
        window->move(window->pos() + reachable - titleBar.topLeft());
    }
}
}

FloatingDockWindows::FloatingDockWindows(QWidget *mainWindow)
    : QObject(mainWindow)
    , m_mainWindow(mainWindow)
{
    qApp->installEventFilter(this);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, &FloatingDockWindows::scheduleUpdate);
    connect(qApp, &QGuiApplication::screenRemoved, this, &FloatingDockWindows::scheduleUpdate);
    connect(qApp, &QCoreApplication::aboutToQuit, this, &FloatingDockWindows::hideForShutdown);
    scheduleUpdate();
}

void FloatingDockWindows::hideForShutdown()
{
    if (m_shuttingDown) {
        return;
    }
    m_shuttingDown = true;
    for (auto *dockWindow : KDDockWidgets::DockRegistry::self()->floatingWindows(/*includeBeingDeleted=*/true)) {
        KDDockWidgets::QtCommon::View_qt::asQWidget(dockWindow)->hide();
    }
}

bool FloatingDockWindows::eventFilter(QObject *object, QEvent *event)
{
    if (object == m_mainWindow && (event->type() == QEvent::Show || event->type() == QEvent::Hide || event->type() == QEvent::WindowStateChange)) {
        scheduleUpdate();
    } else if (event->type() == QEvent::Show && qobject_cast<KDDockWidgets::QtWidgets::FloatingWindow *>(object)) {
        scheduleUpdate();
    } else if (event->type() == QEvent::Expose) {
        auto *window = qobject_cast<QWindow *>(object);
        if (window && window->isExposed()) {
            const QVariant position = window->property(floatingPositionOnExpose);
            if (position.isValid()) {
                window->setProperty(floatingPositionOnExpose, QVariant());
                if (!m_shuttingDown && window->framePosition() != position.toPoint()) {
                    window->setFramePosition(position.toPoint());
                    scheduleUpdate();
                }
            }
        }
    }
    return QObject::eventFilter(object, event);
}

void FloatingDockWindows::scheduleUpdate()
{
    if (m_shuttingDown || m_updatePending) {
        return;
    }
    m_updatePending = true;
    QTimer::singleShot(0, this, [this]() {
        m_updatePending = false;
        updateVisibility();
    });
}

void FloatingDockWindows::updateVisibility()
{
    if (m_shuttingDown) {
        return;
    }
    const bool visible = m_mainWindow->isVisible() && !m_mainWindow->isMinimized() && qApp->applicationState() == Qt::ApplicationActive;
    for (auto *dockWindow : KDDockWidgets::DockRegistry::self()->floatingWindows()) {
        QWidget *window = KDDockWidgets::QtCommon::View_qt::asQWidget(dockWindow);
        if (!visible) {
            if (!window->isHidden()) {
                window->setProperty(hiddenWithMainWindow, window->pos());
                if (QWindow *handle = window->windowHandle()) {
                    handle->setProperty(floatingPositionOnExpose, QVariant());
                }
                window->hide();
            }
            continue;
        }
        const QVariant position = window->property(hiddenWithMainWindow);
        if (position.isValid()) {
            const bool showWithoutActivating = window->testAttribute(Qt::WA_ShowWithoutActivating);
            window->setProperty(hiddenWithMainWindow, QVariant());
            // On X11 the window manager can reposition a window when it is mapped.
            // Restore its position once the mapped window receives its first expose.
            if (QGuiApplication::platformName() == QLatin1String("xcb") && !window->isMinimized() && !window->isMaximized()) {
                if (QWindow *handle = window->windowHandle()) {
                    handle->setProperty(floatingPositionOnExpose, position);
                }
            }
            window->setAttribute(Qt::WA_ShowWithoutActivating);
            window->show();
            window->setAttribute(Qt::WA_ShowWithoutActivating, showWithoutActivating);
        }
        keepTitleBarOnScreen(dockWindow, window, m_mainWindow);
    }
}

QByteArray serializeDockLayout(KDDockWidgets::RestoreOptions options)
{
    const QByteArray data = KDDockWidgets::LayoutSaver(options).serializeLayout();
    const auto windows = KDDockWidgets::Core::floatingWindowsForAffinity({});
    QJsonDocument document;
    QJsonObject layout;
    QJsonArray floats;
    for (qsizetype i = 0; i < windows.size(); ++i) {
        if (!KDDockWidgets::QtCommon::View_qt::asQWidget(windows[i])->property(hiddenWithMainWindow).isValid()) {
            continue;
        }
        if (document.isNull()) {
            document = QJsonDocument::fromJson(data);
            layout = document.object();
            floats = layout.value(QStringLiteral("floatingWindows")).toArray();
            // The registry order matches LayoutSaver's list of serialized windows.
            if (floats.size() != windows.size()) {
                return data;
            }
        }
        QJsonObject floating = floats.at(i).toObject();
        floating.insert(QStringLiteral("isVisible"), true);
        floats.replace(i, floating);
    }
    if (document.isNull()) {
        return data;
    }
    layout.insert(QStringLiteral("floatingWindows"), floats);
    return QJsonDocument(layout).toJson();
}

void startDockDragFromPanel(KDDockWidgets::QtWidgets::DockWidget *dock, const QPoint &pressPosition, const QPoint &position)
{
    auto *controller = dock->dockWidget();
    if (!controller->isTabbed()) {
        controller->startDragging();
        return;
    }
    // A tab uses its local press position as the floating window's drag offset.
    // Hand off at the tab so a press above a bottom tab bar cannot place the
    // floating window below the pointer.
    auto *group = dock->parentWidget();
    while (group && !qobject_cast<KDDockWidgets::QtWidgets::Group *>(group)) {
        group = group->parentWidget();
    }
    if (!group) {
        return;
    }
    auto *tabController = static_cast<KDDockWidgets::QtWidgets::Group *>(group)->group()->tabBar();
    auto *tabBar = KDDockWidgets::QtCommon::View_qt::asQWidget(tabController);
    const QPoint tabPosition = tabController->rectForTab(controller->tabIndex()).center();
    QMouseEvent press(QEvent::MouseButtonPress, tabPosition, pressPosition, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(tabBar, &press);
    QMouseEvent move(QEvent::MouseMove, tabBar->mapFromGlobal(position), position, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(tabBar, &move);
}

class KdenliveDockTabBar : public KDDockWidgets::QtWidgets::TabBar
{
public:
    explicit KdenliveDockTabBar(KDDockWidgets::Core::TabBar *controller, KDDockWidgets::Core::View *parent = nullptr)
        : KDDockWidgets::QtWidgets::TabBar(controller, KDDockWidgets::QtCommon::View_qt::asQWidget(parent))
    {
        auto parentWidget = KDDockWidgets::QtCommon::View_qt::asQWidget(parent);
        setProperty("_breeze_force_frame", false);
        setDocumentMode(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setExpanding(false);
        setStyleSheet(QStringLiteral("QTabBar::tab { border: none; padding: 4px 12px; margin: 2px 1px; }"));
        parentWidget->setProperty("_breeze_force_frame", false);
        setContextMenuPolicy(Qt::CustomContextMenu);
        // The constructor of KDDockWidgets::QtWidgets::TabBar makes a QProxyStyle
        // that ends up taking ownership of the style for the entire application!
        if (QProxyStyle *proxy_style = qobject_cast<QProxyStyle *>(style())) {
            proxy_style->baseStyle()->setParent(qApp);
            proxy_style->setBaseStyle(QStyleFactory::create(qApp->style()->name()));
        }
        setPalette(qApp->palette());

        connect(this, &QWidget::customContextMenuRequested, []() { Q_EMIT pCore.get()->switchTitleBars(); });
        connect(this, &KDDockWidgets::QtWidgets::TabBar::countChanged, [&]() {
            if (!KdenliveSettings::showtitlebars()) {
                pCore->startHideBarsTimer();
            }
        });
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        m_doubleClickedDock.clear();
        KDDockWidgets::QtWidgets::TabBar::mousePressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        auto *dock = tabBar()->dockWidgetAt(event->position().toPoint());
        if (event->button() == Qt::LeftButton && event->buttons() == Qt::LeftButton && dock
            && !dock->options().testFlag(KDDockWidgets::DockWidgetOption_NotDockable)) {
            // Wait for movement before handing the held second click to docking.
            m_doubleClickedDock = dock;
            m_doubleClickPos = event->globalPosition().toPoint();
            event->accept();
            return;
        }
        KDDockWidgets::QtWidgets::TabBar::mouseDoubleClickEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() != Qt::LeftButton) {
            m_doubleClickedDock.clear();
        } else if (m_doubleClickedDock && (event->globalPosition().toPoint() - m_doubleClickPos).manhattanLength() >= QApplication::startDragDistance()) {
            const auto dock = std::exchange(m_doubleClickedDock, {});
            dock->startDragging(true);
            event->accept();
            return;
        }
        KDDockWidgets::QtWidgets::TabBar::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        const auto dock = std::exchange(m_doubleClickedDock, {});
        QTabBar::mouseReleaseEvent(event);
        const QPoint pos = event->position().toPoint();
        if (dock && event->button() == Qt::LeftButton && dock == tabBar()->dockWidgetAt(pos)
            && (event->globalPosition().toPoint() - m_doubleClickPos).manhattanLength() < QApplication::startDragDistance()) {
            tabBar()->onMouseDoubleClick(pos);
        }
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), palette().window());
        const int chosen = currentIndex();
        const QColor windowColor = palette().window().color();
        for (int index = 0; index < count(); ++index) {
            const QRect tab = tabRect(index).adjusted(3, 3, -3, -2);
            QString label = tabText(index);
            const int mnemonic = label.indexOf(QLatin1Char('&'));
            if (mnemonic >= 0 && (mnemonic + 1 >= label.size() || label.at(mnemonic + 1) != QLatin1Char('&'))) {
                label.remove(mnemonic, 1);
            }
            const bool chosenTab = index == chosen;
            QColor fill = windowColor;
            if (chosenTab) {
                fill = windowColor.lighter(145);
                painter.setPen(Qt::NoPen);
                painter.setBrush(fill);
                painter.drawRoundedRect(tab, 5, 5);
                painter.setPen(Qt::NoPen);
                painter.setBrush(palette().highlight().color());
                painter.drawRoundedRect(QRect(tab.left() + 8, tab.bottom() - 2, qMax(8, tab.width() - 16), 2), 1, 1);
            }
            painter.setPen(ColorContrast::readableTextColor(fill, chosenTab ? palette().highlightedText().color() : palette().windowText().color()));
            painter.drawText(tab, Qt::AlignCenter, label);
        }
    }

private:
    QPointer<KDDockWidgets::Core::DockWidget> m_doubleClickedDock;
    QPoint m_doubleClickPos;
};

class KdenliveDockGroup : public KDDockWidgets::QtWidgets::Group
{
public:
    explicit KdenliveDockGroup(KDDockWidgets::Core::Group *controller, KDDockWidgets::Core::View *parent = nullptr)
        : KDDockWidgets::QtWidgets::Group(controller, KDDockWidgets::QtCommon::View_qt::asQWidget(parent))
    {
    }
};

class KdenliveDockStack : public KDDockWidgets::QtWidgets::Stack
{
public:
    explicit KdenliveDockStack(KDDockWidgets::Core::Stack *controller, KDDockWidgets::Core::View *parent = nullptr)
        : KDDockWidgets::QtWidgets::Stack(controller, KDDockWidgets::QtCommon::View_qt::asQWidget(parent))
    {
    }
    void paintEvent(QPaintEvent *) override {}
};

class KdenliveDockTitleBar : public KDDockWidgets::QtWidgets::TitleBar
{
public:
    explicit KdenliveDockTitleBar(KDDockWidgets::Core::TitleBar *controller, KDDockWidgets::Core::View *parent = nullptr)
        : KDDockWidgets::QtWidgets::TitleBar(controller, parent)
        , m_controller(controller)
        , m_windowTitleBar(parent && parent->is(KDDockWidgets::Core::ViewType::FloatingWindow))
    {
        connect(pCore.get(), &Core::hideBars, this, [this](bool hide) {
            const auto *group = m_controller->group();
            if (group && group->isInMainWindow()) {
                setVisible(!hide);
            }
        });
    }

    void setVisible(bool visible) override
    {
        // Saved floating windows can carry an older setting which hides their drag handle when tabbed.
        const bool clientTitleBar = !KDDockWidgets::Config::self().flags().testFlag(KDDockWidgets::Config::Flag_NativeTitleBar)
            || QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
        const auto *group = m_controller->group();
        const bool requestedTitleBar = group && group->isInMainWindow() && KdenliveSettings::showtitlebars();
        KDDockWidgets::QtWidgets::TitleBar::setVisible(visible || requestedTitleBar || (m_windowTitleBar && clientTitleBar));
    }

private:
    KDDockWidgets::Core::TitleBar *const m_controller;
    const bool m_windowTitleBar;
};

class KdenliveDockSeparator : public KDDockWidgets::QtWidgets::Separator
{
public:
    explicit KdenliveDockSeparator(KDDockWidgets::Core::Separator *controller, KDDockWidgets::Core::View *parent)
        : KDDockWidgets::QtWidgets::Separator(controller, parent)
        , m_controller(controller)
    {
    }

    ~KdenliveDockSeparator() override;

    void enterEvent(KDDockWidgets::Qt5Qt6Compat::QEnterEvent *event) override
    {
        hovered = true;
        KDDockWidgets::QtWidgets::Separator::enterEvent(event);
        update();
    }

    void leaveEvent(QEvent *event) override
    {
        hovered = false;
        KDDockWidgets::QtWidgets::Separator::leaveEvent(event);
        update();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        QColor separatorColor = hovered ? palette().highlight().color() : palette().midlight().color();
        if (hovered) {
            separatorColor.setAlpha(128);
        }
        QPen pen(separatorColor);
        pen.setWidth(2);
        if (m_controller->isVertical()) {
            // Vertical rect
            p.fillRect(QWidget::rect(), palette().window());
            p.setPen(pen);
            p.drawLine(QWidget::rect().x(), QWidget::rect().y() + QWidget::rect().height() / 2, QWidget::rect().right(),
                       QWidget::rect().y() + QWidget::rect().height() / 2);
        } else {
            // Horizontal rect
            p.fillRect(QWidget::rect(), palette().window());
            p.setPen(pen);
            p.drawLine(QWidget::rect().x() + QWidget::rect().width() / 2, QWidget::rect().top(), QWidget::rect().x() + QWidget::rect().width() / 2,
                       QWidget::rect().bottom());
        }
    }

private:
    KDDockWidgets::Core::Separator *const m_controller;
    bool hovered{false};
};

KdenliveDockSeparator::~KdenliveDockSeparator() = default;

class KdenliveDropIndicator : public KDDockWidgets::QtWidgets::SegmentedDropIndicatorOverlay
{
public:
    explicit KdenliveDropIndicator(KDDockWidgets::Core::SegmentedDropIndicatorOverlay *controller, KDDockWidgets::Core::View *parent)
        : KDDockWidgets::QtWidgets::SegmentedDropIndicatorOverlay(controller, KDDockWidgets::QtCommon::View_qt::asQWidget(parent))
        , m_controller(controller)
    {
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor outline = palette().highlight().color();
        outline.setAlpha(190);
        painter.setPen(QPen(outline, 2));
        const auto &segments = m_controller->segments();
        for (const auto &[location, segment] : segments) {
            Q_UNUSED(location)
            QColor fill = palette().highlight().color();
            fill.setAlpha(segment.containsPoint(m_controller->hoveredPt(), Qt::OddEvenFill) ? 150 : 45);
            painter.setBrush(fill);
            painter.drawPolygon(segment);
        }
    }

private:
    KDDockWidgets::Core::SegmentedDropIndicatorOverlay *const m_controller;
};

KDDockWidgets::Core::View *CustomWidgetFactory::createTitleBar(KDDockWidgets::Core::TitleBar *controller, KDDockWidgets::Core::View *parent) const
{
    return new KdenliveDockTitleBar(controller, parent);
}

KDDockWidgets::Core::View *CustomWidgetFactory::createGroup(KDDockWidgets::Core::Group *controller, KDDockWidgets::Core::View *parent) const
{
    return new KdenliveDockGroup(controller, parent);
}

KDDockWidgets::Core::View *CustomWidgetFactory::createStack(KDDockWidgets::Core::Stack *controller, KDDockWidgets::Core::View *parent) const
{
    return new KdenliveDockStack(controller, parent);
}

KDDockWidgets::Core::View *CustomWidgetFactory::createSeparator(KDDockWidgets::Core::Separator *controller, KDDockWidgets::Core::View *parent) const
{
    return new KdenliveDockSeparator(controller, parent);
}

KDDockWidgets::Core::View *CustomWidgetFactory::createTabBar(KDDockWidgets::Core::TabBar *controller, KDDockWidgets::Core::View *parent) const
{
    return new KdenliveDockTabBar(controller, parent);
}

KDDockWidgets::Core::View *CustomWidgetFactory::createSegmentedDropIndicatorOverlayView(KDDockWidgets::Core::SegmentedDropIndicatorOverlay *controller,
                                                                                       KDDockWidgets::Core::View *parent) const
{
    return new KdenliveDropIndicator(controller, parent);
}
