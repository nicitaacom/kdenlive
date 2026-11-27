/* SPDX-FileCopyrightText: Kdenlive contributors
   SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "commandsearch.h"
#include "assets/assetpanel.hpp"
#include "bin/bin.h"
#include "bin/projectclip.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "effects/effectsrepository.hpp"
#include "mainwindow.h"
#include "project/projectmanager.h"
#include "timeline2/view/timelinecontroller.h"
#include "timeline2/view/timelinewidget.h"

#include <KActionCollection>
#include <KLocalizedString>
#include <QAction>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <kddockwidgets/qtwidgets/views/DockWidget.h>
#include <algorithm>

CommandSearch::CommandSearch(MainWindow *window)
    : QDialog(window)
    , m_window(window)
    , m_search(new QLineEdit(this))
    , m_results(new QListWidget(this))
    , m_emptyResults(new QLabel(i18n("No matching results"), this))
{
    setWindowTitle(i18n("Search Kdenlive"));
    setWindowModality(Qt::WindowModal);
    setAttribute(Qt::WA_DeleteOnClose);
    resize(620, 460);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(8);
    m_search->setPlaceholderText(i18n("Search commands, effects, project clips and settings…"));
    m_search->setClearButtonEnabled(true);
    m_search->setAccessibleName(i18n("Search Kdenlive"));
    m_search->setStyleSheet(QStringLiteral(
        "QLineEdit { background: palette(base); border: 1px solid palette(midlight); border-radius: 5px; padding: 5px 8px; }"
        "QLineEdit:focus { border-color: palette(highlight); }"));
    layout->addWidget(m_search);
    m_results->setAccessibleName(i18n("Search results"));
    m_results->setMouseTracking(true);
    m_results->setStyleSheet(QStringLiteral(
        "QListWidget { background: palette(base); border: 1px solid palette(midlight); border-radius: 5px; }"
        "QListWidget::item { padding: 5px 8px; border-left: 2px solid transparent; }"
        "QListWidget::item:hover { background: palette(button); }"
        "QListWidget::item:selected { background: palette(alternate-base); color: palette(text); border-left-color: palette(highlight); }"));
    layout->addWidget(m_results, 1);
    m_emptyResults->setAlignment(Qt::AlignCenter);
    m_emptyResults->setAutoFillBackground(true);
    m_emptyResults->setBackgroundRole(QPalette::Base);
    m_emptyResults->setForegroundRole(QPalette::PlaceholderText);
    layout->addWidget(m_emptyResults, 1);
    auto *hint = new QLabel(i18n("Enter to open · Esc to close"), this);
    hint->setForegroundRole(QPalette::PlaceholderText);
    layout->addWidget(hint);
    for (QAction *action : window->actionCollection()->actions()) {
        if (!action || action->isSeparator() || action->menu() || action->text().isEmpty() || !action->isEnabled() ||
            action->objectName() == QLatin1String("global_search")) {
            continue;
        }
        QString label = action->text();
        label.remove(QLatin1Char('&'));
        m_entries.append({i18n("Command · %1", label), label + QLatin1Char(' ') + action->objectName(), {}, action, Entry::Command});
    }
    for (const auto &effect : EffectsRepository::get()->getNames()) {
        if (EffectsRepository::get()->getType(effect.first) != AssetListType::AssetType::Pending) {
            m_entries.append({i18n("Add effect · %1", effect.second), effect.second + QLatin1Char(' ') + effect.first, effect.first, {}, Entry::Effect});
        }
    }
    if (pCore->projectItemModel()) {
        for (const QString &id : pCore->projectItemModel()->getAllClipIds()) {
            const auto clip = pCore->projectItemModel()->getClipByBinID(id);
            if (clip) {
                const QString name = clip->clipName();
                m_entries.append({i18n("Project clip · %1", name), name, id, {}, Entry::Clip});
            }
        }
    }
    if (auto *recent = pCore->projectManager()->recentFilesAction()) {
        for (const QUrl &url : recent->urls()) {
            const QString path = url.toDisplayString(QUrl::PreferLocalFile);
            m_entries.append({i18n("Recent project · %1", url.fileName()), path, url.toString(), {}, Entry::RecentProject});
        }
    }
    const QList<QPair<QString, Kdenlive::ConfigPage>> settings = {
        {i18n("General settings"), Kdenlive::PageMisc}, {i18n("Environment settings"), Kdenlive::PageEnv},
        {i18n("Timeline settings"), Kdenlive::PageTimeline}, {i18n("Tools settings"), Kdenlive::PageTools},
        {i18n("Capture settings"), Kdenlive::PageCapture}, {i18n("Playback settings"), Kdenlive::PagePlayback},
        {i18n("Project defaults"), Kdenlive::PageProjectDefaults}, {i18n("Colors and guides settings"), Kdenlive::PageColorsGuides},
        {i18n("Speech settings"), Kdenlive::PageSpeech}};
    for (const auto &setting : settings) {
        m_entries.append({i18n("Settings · %1", setting.first), setting.first, {}, {}, Entry::Settings, int(setting.second)});
    }
    connect(m_search, &QLineEdit::textChanged, this, &CommandSearch::updateResults);
    connect(m_search, &QLineEdit::returnPressed, this, &CommandSearch::activateCurrent);
    auto *down = new QShortcut(QKeySequence(Qt::Key_Down), m_search);
    connect(down, &QShortcut::activated, this, [this]() {
        if (m_results->count()) m_results->setCurrentRow(qMin(m_results->currentRow() + 1, m_results->count() - 1));
    });
    auto *up = new QShortcut(QKeySequence(Qt::Key_Up), m_search);
    connect(up, &QShortcut::activated, this, [this]() { m_results->setCurrentRow(qMax(0, m_results->currentRow() - 1)); });
    connect(m_results, &QListWidget::itemActivated, this, [this]() { activateCurrent(); });
    updateResults({});
    m_search->setFocus();
}

void CommandSearch::updateResults(const QString &query)
{
    m_results->clear();
    const QStringList terms = query.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QVector<int> matches;
    for (qsizetype i = 0; i < m_entries.size(); ++i) {
        const Entry &entry = m_entries.at(i);
        bool matched = true;
        for (const QString &term : terms) {
            if (!entry.search.contains(term, Qt::CaseInsensitive)) {
                matched = false;
                break;
            }
        }
        if (!matched) {
            continue;
        }
        matches.append(int(i));
    }
    if (!query.trimmed().isEmpty()) {
        const QString text = query.trimmed();
        std::stable_sort(matches.begin(), matches.end(), [this, &text](int left, int right) {
            const auto rank = [&text](const Entry &entry) {
                const int prefix = entry.search.startsWith(text, Qt::CaseInsensitive) ? 0 : 2;
                const int kind = entry.kind == Entry::Command ? 1 : 0;
                return prefix + kind;
            };
            return rank(m_entries.at(left)) < rank(m_entries.at(right));
        });
    }
    for (int index : std::as_const(matches)) {
        auto *item = new QListWidgetItem(m_entries.at(index).label, m_results);
        item->setData(Qt::UserRole, index);
        if (m_results->count() == 100) break;
    }
    m_results->setVisible(!matches.isEmpty());
    m_emptyResults->setVisible(matches.isEmpty());
    if (!matches.isEmpty()) {
        m_results->setCurrentRow(0);
    }
}

void CommandSearch::activateCurrent()
{
    const auto *item = m_results->currentItem();
    if (!item) {
        return;
    }
    const Entry entry = m_entries.at(item->data(Qt::UserRole).toInt());
    MainWindow *window = m_window;
    accept();
    QTimer::singleShot(0, window, [entry, window]() {
        switch (entry.kind) {
        case Entry::Command:
            if (entry.action && entry.action->isEnabled()) entry.action->trigger();
            break;
        case Entry::Effect:
            if (auto *timeline = window->getCurrentTimeline(); timeline &&
                window->assetPanel()->effectStackOwner().type != KdenliveObjectType::BinClip && timeline->controller()->getMainSelectedClip() >= 0) {
                timeline->controller()->addEffectToClip(entry.id, timeline->controller()->getMainSelectedClip());
            } else {
                window->addEffect(entry.id);
            }
            break;
        case Entry::Clip:
            if (auto *dock = window->findChild<KDDockWidgets::QtWidgets::DockWidget *>(QStringLiteral("project_bin"))) {
                dock->open();
                dock->setAsCurrentTab();
            }
            pCore->activeBin()->selectClipById(entry.id);
            break;
        case Entry::RecentProject:
            pCore->projectManager()->openFile(QUrl(entry.id));
            break;
        case Entry::Settings:
            Q_EMIT pCore->showConfigDialog(static_cast<Kdenlive::ConfigPage>(entry.setting), 0);
            break;
        }
    });
}
