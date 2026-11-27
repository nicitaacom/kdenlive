/* SPDX-FileCopyrightText: Kdenlive contributors
   SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#pragma once

#include <QDialog>
#include <QPointer>

class QAction;
class QLabel;
class QLineEdit;
class QListWidget;
class MainWindow;

class CommandSearch : public QDialog
{
    Q_OBJECT
public:
    explicit CommandSearch(MainWindow *window);

private:
    struct Entry {
        QString label;
        QString search;
        QString id;
        QPointer<QAction> action;
        enum Kind { Command, Effect, Clip, RecentProject, Settings } kind;
        int setting{-1};
    };
    void updateResults(const QString &query);
    void activateCurrent();
    MainWindow *m_window;
    QLineEdit *m_search;
    QListWidget *m_results;
    QLabel *m_emptyResults;
    QVector<Entry> m_entries;
};
