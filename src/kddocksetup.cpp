/*
    SPDX-FileCopyrightText: 2025 Jean-Baptiste Mardelle <jb@kdenlive.org>

SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "kddocksetup.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "kdenlivesettings.h"
#include "mainwindow.h"
#include "monitor/monitor.h"
#include "monitor/monitorproxy.h"
#include "timeline2/view/timelinetabs.hpp"
#include "utils/colorcontrast.h"
#include "utils/uidensitystyle.h"

#include <KAcceleratorManager>
#include <KColorUtils>
#include <KLocalizedString>

#include <kddockwidgets/core/DockRegistry.h>
#include <kddockwidgets/core/FloatingWindow.h>
#include <kddockwidgets/core/indicators/SegmentedDropIndicatorOverlay.h>
#include <kddockwidgets/qtwidgets/views/DockWidget.h>
#include <kddockwidgets/qtwidgets/views/FloatingWindow.h>
#include <kddockwidgets/qtwidgets/views/SegmentedDropIndicatorOverlay.h>

#include <QActionEvent>
#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontDatabase>
#include <QMouseEvent>
#include <QMimeData>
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

DockMenuBar::DockMenuBar(QMenuBar *source, QWidget *dockWindow, QWidget *window)
    : QObject(window)
    , m_source(source)
    , m_dockWindow(dockWindow)
    , m_window(window)
{
    source->setNativeMenuBar(false);
    styleEditorMenuBar(source);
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
        styleEditorMenuBar(m_bar);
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
        setMouseTracking(true);
        setAcceptDrops(true);
        setStyleSheet(QStringLiteral("QTabBar::tab { border: none; padding: 4px 8px; margin: 2px 1px; }"));
        parentWidget->setProperty("_breeze_force_frame", false);
        setContextMenuPolicy(Qt::CustomContextMenu);
        // The constructor of KDDockWidgets::QtWidgets::TabBar makes a QProxyStyle
        // that ends up taking ownership of the style for the entire application!
        if (QProxyStyle *proxy_style = qobject_cast<QProxyStyle *>(style())) {
            proxy_style->baseStyle()->setParent(qApp);
            proxy_style->setBaseStyle(QStyleFactory::create(qApp->style()->name()));
        }
        setPalette(qApp->palette());

        connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &position) {
            auto *group = qobject_cast<KDDockWidgets::QtWidgets::Group *>(this->parentWidget());
            QWidget *ancestor = this->parentWidget();
            while (!group && ancestor) {
                ancestor = ancestor->parentWidget();
                group = qobject_cast<KDDockWidgets::QtWidgets::Group *>(ancestor);
            }
            if (!group) {
                return;
            }

            QMenu menu(this);
            menu.setTitle(i18n("Add Tab"));
            const auto currentDocks = group->group()->dockWidgets();
            const auto dockWidgets = pCore->window()->findChildren<KDDockWidgets::QtWidgets::DockWidget *>();
            for (auto *dock : dockWidgets) {
                if (currentDocks.contains(dock->asDockWidgetController())) {
                    continue;
                }
                QAction *action = menu.addAction(dock->title());
                connect(action, &QAction::triggered, this, [group, dock]() {
                    const auto currentDocks = group->group()->dockWidgets();
                    if (!currentDocks.isEmpty()) {
                        dock->asDockWidgetController()->addDockWidgetAsTab(currentDocks.first());
                    }
                });
            }
            if (!menu.isEmpty()) {
                menu.exec(mapToGlobal(position));
            }
        });
        connect(this, &KDDockWidgets::QtWidgets::TabBar::countChanged, [&]() {
            if (!KdenliveSettings::showtitlebars()) {
                pCore->startHideBarsTimer();
            }
        });
        connect(this, &KDDockWidgets::QtWidgets::TabBar::countChanged, this, &KdenliveDockTabBar::connectPreviewTimecode, Qt::QueuedConnection);
        connect(this, &KDDockWidgets::QtWidgets::TabBar::countChanged, this, &KdenliveDockTabBar::updateTimelineTab, Qt::QueuedConnection);
        connect(pCore.get(), &Core::hideBars, this, &KdenliveDockTabBar::updateTimelineTab, Qt::QueuedConnection);
    }

protected:
    bool isDriveDropOnBin(const QMimeData *data, const QPoint &position) const
    {
        const auto *dock = tabBar()->dockWidgetAt(position);
        return dock && dock->uniqueName() == QLatin1String("project_bin") &&
               data->hasFormat(QStringLiteral("application/x-kdenlive-google-drive-file"));
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        if (event->mimeData()->hasFormat(QStringLiteral("application/x-kdenlive-google-drive-file"))) {
            event->acceptProposedAction();
            return;
        }
        KDDockWidgets::QtWidgets::TabBar::dragEnterEvent(event);
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        if (isDriveDropOnBin(event->mimeData(), event->position().toPoint())) {
            event->acceptProposedAction();
            return;
        }
        KDDockWidgets::QtWidgets::TabBar::dragMoveEvent(event);
    }

    void dropEvent(QDropEvent *event) override
    {
        if (isDriveDropOnBin(event->mimeData(), event->position().toPoint()) && pCore->projectItemModel()) {
            if (pCore->projectItemModel()->dropMimeData(event->mimeData(), Qt::CopyAction, -1, -1, QModelIndex())) {
                event->acceptProposedAction();
            }
            return;
        }
        KDDockWidgets::QtWidgets::TabBar::dropEvent(event);
    }

    QSize tabSizeHint(int index) const override
    {
        QSize size = KDDockWidgets::QtWidgets::TabBar::tabSizeHint(index);
        size.rwidth() += 22;
        if (isPreviewTab(index)) {
            size.rwidth() += previewTimecodeWidth() + 8;
        }
        return size;
    }

    QRect closeRect(int index) const
    {
        const QRect tab = tabRect(index);
        return QRect(tab.right() - 19, tab.center().y() - 8, 16, 16);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        m_doubleClickedDock.clear();
        const int index = tabAt(event->position().toPoint());
        if (event->button() == Qt::LeftButton && index >= 0 && closeRect(index).contains(event->position().toPoint())) {
            m_closeClickedDock = tabBar()->dockWidgetAt(index);
            event->accept();
            return;
        }
        if (event->button() == Qt::MiddleButton) {
            m_middleClickedDock = tabBar()->dockWidgetAt(event->position().toPoint());
            event->accept();
            return;
        }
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
        const int hovered = tabAt(event->position().toPoint());
        if (m_hoveredTab != hovered) {
            m_hoveredTab = hovered;
        }
        update();
        if (m_closeClickedDock && (event->buttons() & Qt::LeftButton)) {
            event->accept();
            return;
        }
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
        if (event->button() == Qt::LeftButton && m_closeClickedDock) {
            const auto dock = std::exchange(m_closeClickedDock, {});
            const int index = tabAt(event->position().toPoint());
            const bool closeDock = index >= 0 && closeRect(index).contains(event->position().toPoint()) && dock == tabBar()->dockWidgetAt(index);
            event->accept();
            if (closeDock) {
                dock->close();
            }
            return;
        }
        if (event->button() == Qt::MiddleButton) {
            const auto dock = std::exchange(m_middleClickedDock, {});
            const bool closeDock = dock && dock == tabBar()->dockWidgetAt(event->position().toPoint());
            event->accept();
            if (closeDock) {
                dock->close();
            }
            return;
        }
        const auto dock = std::exchange(m_doubleClickedDock, {});
        QTabBar::mouseReleaseEvent(event);
        const QPoint pos = event->position().toPoint();
        if (dock && event->button() == Qt::LeftButton && dock == tabBar()->dockWidgetAt(pos)
            && (event->globalPosition().toPoint() - m_doubleClickPos).manhattanLength() < QApplication::startDragDistance()) {
            tabBar()->onMouseDoubleClick(pos);
        }
    }

    void leaveEvent(QEvent *event) override
    {
        m_hoveredTab = -1;
        update();
        KDDockWidgets::QtWidgets::TabBar::leaveEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), palette().window());
        const int chosen = currentIndex();
        const QColor windowColor = palette().window().color();
        const QColor foreground = palette().windowText().color();
        const QColor accent = palette().highlight().color();
        const QColor raised = palette().button().color();
        const QColor divider = KColorUtils::mix(windowColor, foreground, 0.16);
        const bool bottomTabs = shape() == QTabBar::RoundedSouth || shape() == QTabBar::TriangularSouth;
        painter.fillRect(0, bottomTabs ? 0 : height() - 1, width(), 1, divider);
        for (int index = 0; index < count(); ++index) {
            const QRect tab = tabRect(index).adjusted(3, 3, -3, -2);
            QString label = tabText(index);
            const int mnemonic = label.indexOf(QLatin1Char('&'));
            if (mnemonic >= 0 && (mnemonic + 1 >= label.size() || label.at(mnemonic + 1) != QLatin1Char('&'))) {
                label.remove(mnemonic, 1);
            }
            const bool chosenTab = index == chosen;
            const bool hovered = index == m_hoveredTab;
            const QColor fill = chosenTab ? KColorUtils::mix(raised, accent, 0.12) : hovered ? KColorUtils::mix(raised, foreground, 0.06) : windowColor;
            if (chosenTab || hovered) {
                painter.setPen(chosenTab && hasFocus() ? accent : KColorUtils::mix(fill, foreground, 0.18));
                painter.setBrush(fill);
                painter.drawRoundedRect(QRectF(tab).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
            }
            if (chosenTab && tab.width() > 16) {
                painter.fillRect(tab.left() + 8, tab.bottom() - 2, tab.width() - 16, 2, accent);
            }
            painter.setPen(ColorContrast::readableTextColor(fill, foreground));
            QRect labelRect = tab.adjusted(4, 0, -22, 0);
            const int timecodeWidth = isPreviewTab(index) ? previewTimecodeWidth() : 0;
            if (timecodeWidth && labelRect.width() > timecodeWidth + 8) {
                const QRect timecodeRect = labelRect.adjusted(labelRect.width() - timecodeWidth, 0, 0, 0);
                labelRect.setRight(timecodeRect.left() - 8);
                if (m_previewProxy) {
                    const QString timecode = m_previewProxy->timecode();
                    painter.save();
                    painter.setFont(previewTimecodeFont());
                    painter.setPen(ColorContrast::readableTextColor(fill, palette().placeholderText().color()));
                    painter.drawText(timecodeRect, Qt::AlignRight | Qt::AlignVCenter | Qt::TextForceLeftToRight,
                                     painter.fontMetrics().elidedText(timecode, Qt::ElideLeft, timecodeRect.width()));
                    painter.restore();
                }
            }
            painter.drawText(labelRect, Qt::AlignCenter, fontMetrics().elidedText(label, Qt::ElideRight, labelRect.width()));
            const QRect close = closeRect(index);
            QColor closeFill = fill;
            if (hovered && close.contains(mapFromGlobal(QCursor::pos()))) {
                closeFill = KColorUtils::mix(fill, foreground, 0.12);
                painter.setBrush(closeFill);
                painter.setPen(Qt::NoPen);
                painter.drawRoundedRect(close, 3, 3);
            }
            painter.setPen(QPen(ColorContrast::readableTextColor(closeFill, foreground), 1.5));
            painter.drawLine(close.topLeft() + QPoint(5, 5), close.bottomRight() - QPoint(5, 5));
            painter.drawLine(close.topRight() + QPoint(-5, 5), close.bottomLeft() + QPoint(5, -5));
        }
    }

private:
    void updateTimelineTab()
    {
        // A lone docked timeline uses the space to the left of Sequence.
        // Keep the normal dock tabs for floating windows and shared groups.
        disconnect(m_timelineFloatingConnection);
        auto *stack = tabWidget();
        if (!stack) {
            return;
        }
        bool compact = false;
        for (int i = 0; i < count(); ++i) {
            auto *dock = tabBar()->dockWidgetAt(i);
            if (!dock || dock->uniqueName() != QLatin1String("timeline")) {
                continue;
            }
            auto *view = static_cast<KDDockWidgets::QtWidgets::DockWidget *>(KDDockWidgets::QtCommon::View_qt::asQWidget(dock));
            m_timelineFloatingConnection = connect(view, &KDDockWidgets::QtWidgets::DockWidget::isFloatingChanged, this,
                                                   &KdenliveDockTabBar::updateTimelineTab, Qt::QueuedConnection);
            if (auto *tabs = view->findChild<TimelineTabs *>()) {
                compact = count() == 1 && dock->isInMainWindow();
                tabs->setInlineTab(compact);
            }
            break;
        }
        if (compact && !stack->tabBarAutoHide()) {
            stack->setTabBarAutoHide(true);
            m_hidTimelineBar = true;
        } else if (!compact && m_hidTimelineBar) {
            stack->setTabBarAutoHide(false);
            m_hidTimelineBar = false;
        }
    }

    QMetaObject::Connection m_timelineFloatingConnection;
    bool m_hidTimelineBar{false};

    bool isPreviewTab(int index) const
    {
        const auto *dock = tabBar()->dockWidgetAt(index);
        return dock && dock->uniqueName() == QLatin1String("clipmonitor");
    }

    QFont previewTimecodeFont() const
    {
        QFont timecodeFont = font();
        timecodeFont.setFamilies(QFontDatabase::systemFont(QFontDatabase::FixedFont).families());
        return timecodeFont;
    }

    int previewTimecodeWidth() const
    {
        // Reserve a third frame digit for high frame rates and allow for pixel rounding.
        return QFontMetrics(previewTimecodeFont(), this).horizontalAdvance(QStringLiteral("00:00:00:000")) + 4;
    }

    void connectPreviewTimecode()
    {
        for (int index = 0; index < count(); ++index) {
            if (!isPreviewTab(index)) {
                continue;
            }
            auto *dock = static_cast<KDDockWidgets::QtWidgets::DockWidget *>(KDDockWidgets::QtCommon::View_qt::asQWidget(tabBar()->dockWidgetAt(index)));
            if (auto *monitor = qobject_cast<Monitor *>(dock->widget())) {
                auto *proxy = monitor->getControllerProxy();
                if (m_previewProxy != proxy) {
                    disconnect(m_previewTimecodeConnection);
                    m_previewProxy = proxy;
                    m_previewTimecodeConnection = connect(proxy, &MonitorProxy::timecodeChanged, this, [this, previewDock = QPointer(tabBar()->dockWidgetAt(index))] {
                        if (previewDock) {
                            const int tabIndex = tabBar()->indexOfDockWidget(previewDock);
                            if (tabIndex >= 0) {
                                QTabBar::update(tabRect(tabIndex));
                            }
                        }
                    });
                    QTabBar::update(tabRect(index));
                }
                return;
            }
        }
        disconnect(m_previewTimecodeConnection);
        m_previewProxy.clear();
    }

    QPointer<MonitorProxy> m_previewProxy;
    QMetaObject::Connection m_previewTimecodeConnection;
    QPointer<KDDockWidgets::Core::DockWidget> m_doubleClickedDock;
    QPointer<KDDockWidgets::Core::DockWidget> m_middleClickedDock;
    QPointer<KDDockWidgets::Core::DockWidget> m_closeClickedDock;
    QPoint m_doubleClickPos;
    int m_hoveredTab{-1};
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
        setBackgroundRole(QPalette::Button);
        setAutoFillBackground(true);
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
        QColor separatorColor = hovered ? palette().highlight().color() : palette().windowText().color();
        separatorColor.setAlpha(hovered ? 128 : 48);
        const QPen pen(separatorColor, hovered ? 2 : 1);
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
