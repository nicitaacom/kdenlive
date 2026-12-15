/*
    SPDX-FileCopyrightText: Kdenlive contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#pragma once

#include <QWidget>
#include <QPointer>
#include <functional>
#include <memory>

class QAudioOutput;
class QLabel;
class QLineEdit;
class QMediaPlayer;
class QNetworkAccessManager;
class QNetworkReply;
class QProgressBar;
class QShowEvent;
class QTemporaryDir;
class QToolButton;
class QTreeWidget;
class QUrl;
class QVideoWidget;

/** Browse publicly shared Google Drive folders without downloading their contents. */
class GoogleDriveBrowser : public QWidget
{
    Q_OBJECT
public:
    explicit GoogleDriveBrowser(QWidget *parent = nullptr);
    ~GoogleDriveBrowser() override;
    /** Returns the pending transfer, or nullptr for a cached file or immediate error. */
    static QNetworkReply *downloadFile(const QString &id, const QString &name, QObject *context, std::function<void(const QUrl &)> finished);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void openFolder(const QString &id, bool addToHistory = true);
    void previewFile(const QString &id, const QString &name);
    QNetworkAccessManager *m_network;
    QNetworkReply *m_pending{nullptr};
    QTreeWidget *m_files;
    QLineEdit *m_address;
    QLabel *m_status;
    QWidget *m_previewPanel;
    QLabel *m_previewName;
    QLabel *m_previewStatus;
    QProgressBar *m_previewProgress;
    QToolButton *m_playButton;
    QToolButton *m_stopButton;
    QMediaPlayer *m_player;
    QVideoWidget *m_video;
    QPointer<QNetworkReply> m_previewRequest;
    std::unique_ptr<QTemporaryDir> m_previewDirectory;
    QStringList m_history;
    int m_historyIndex{-1};
    bool m_loaded{false};
};
