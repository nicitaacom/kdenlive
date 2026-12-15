/*
    SPDX-FileCopyrightText: Kdenlive contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "googledrivebrowser.h"
#include "core.h"

#include <KLocalizedString>
#include <QAudioOutput>
#include <QDir>
#include <QDrag>
#include <QFileInfo>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMimeDatabase>
#include <QMediaPlayer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProgressBar>
#include <QRegularExpression>
#include <QSaveFile>
#include <QShortcut>
#include <QShowEvent>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextDocumentFragment>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QVideoWidget>

namespace {
const QString rootId = QStringLiteral("1muFaal5eOys2br3i_oQ60eHxsclZXxxo");
const QString driveMime = QStringLiteral("application/x-kdenlive-google-drive-file");
bool validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9_-]{10,200}$"));
    return pattern.match(id).hasMatch();
}

class DriveTree : public QTreeWidget
{
public:
    using QTreeWidget::QTreeWidget;
protected:
    void startDrag(Qt::DropActions) override
    {
        auto *item = currentItem();
        if (!item || item->data(0, Qt::UserRole + 1).toBool()) {
            return;
        }
        QJsonObject file{{QStringLiteral("id"), item->data(0, Qt::UserRole).toString()}, {QStringLiteral("name"), item->text(0)}};
        auto *mime = new QMimeData;
        mime->setData(driveMime, QJsonDocument(file).toJson(QJsonDocument::Compact));
        auto *drag = new QDrag(this);
        drag->setMimeData(mime);
        drag->exec(Qt::CopyAction);
    }
};
}

GoogleDriveBrowser::GoogleDriveBrowser(QWidget *parent)
    : QWidget(parent)
    , m_network(new QNetworkAccessManager(this))
    , m_files(new DriveTree(this))
    , m_address(new QLineEdit(this))
    , m_status(new QLabel(this))
    , m_previewPanel(new QWidget(this))
    , m_previewName(new QLabel(m_previewPanel))
    , m_previewStatus(new QLabel(m_previewPanel))
    , m_previewProgress(new QProgressBar(m_previewPanel))
    , m_playButton(new QToolButton(m_previewPanel))
    , m_stopButton(new QToolButton(m_previewPanel))
    , m_player(new QMediaPlayer(this))
    , m_video(new QVideoWidget(m_previewPanel))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    auto *navigation = new QHBoxLayout;
    auto *back = new QToolButton(this);
    back->setIcon(QIcon::fromTheme(QStringLiteral("go-previous")));
    back->setToolTip(i18n("Back"));
    auto *reload = new QToolButton(this);
    reload->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
    reload->setToolTip(i18n("Reload folder"));
    m_address->setPlaceholderText(i18n("Google Drive folder link"));
    navigation->addWidget(back);
    navigation->addWidget(m_address, 1);
    navigation->addWidget(reload);
    layout->addLayout(navigation);
    auto *search = new QLineEdit(this);
    search->setPlaceholderText(i18n("Search this folder"));
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    m_files->setHeaderLabels({i18n("Name"), i18n("Type")});
    m_files->header()->setStretchLastSection(false);
    m_files->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_files->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_files->setRootIsDecorated(false);
    m_files->setAlternatingRowColors(true);
    m_files->setDragEnabled(true);
    m_files->setSelectionMode(QAbstractItemView::SingleSelection);
    m_files->setToolTip(i18n("Click an audio or video file to preview it. Drag a file to the Project Bin or timeline."));
    layout->addWidget(m_files, 1);
    auto *previewLayout = new QVBoxLayout(m_previewPanel);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    m_previewName->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_previewName->setStyleSheet(QStringLiteral("font-weight: 600"));
    m_previewStatus->setWordWrap(true);
    m_previewProgress->setTextVisible(false);
    m_previewProgress->setFixedHeight(8);
    m_previewProgress->hide();
    previewLayout->addWidget(m_previewName);
    previewLayout->addWidget(m_previewStatus);
    previewLayout->addWidget(m_previewProgress);
    m_video->setMinimumHeight(120);
    m_video->setMaximumHeight(220);
    previewLayout->addWidget(m_video);
    auto *controls = new QHBoxLayout;
    m_playButton->setToolTip(i18n("Play or pause preview"));
    m_playButton->setEnabled(false);
    m_stopButton->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-stop")));
    m_stopButton->setToolTip(i18n("Stop preview"));
    m_stopButton->setEnabled(false);
    controls->addWidget(m_playButton);
    controls->addWidget(m_stopButton);
    controls->addStretch(1);
    previewLayout->addLayout(controls);
    layout->addWidget(m_previewPanel);
    m_previewPanel->hide();
    m_player->setAudioOutput(new QAudioOutput(m_player));
    m_player->setVideoOutput(m_video);
    connect(m_playButton, &QToolButton::clicked, this, [this]() {
        if (m_player->playbackState() == QMediaPlayer::PlayingState) {
            m_player->pause();
        } else {
            m_player->play();
        }
    });
    connect(m_stopButton, &QToolButton::clicked, m_player, &QMediaPlayer::stop);
    connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState state) {
        m_playButton->setIcon(QIcon::fromTheme(state == QMediaPlayer::PlayingState ? QStringLiteral("media-playback-pause")
                                                                                 : QStringLiteral("media-playback-start")));
    });
    connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &error) {
        m_previewStatus->setText(i18n("Could not play preview: %1", error));
        m_playButton->setEnabled(false);
        m_stopButton->setEnabled(false);
    });
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    connect(search, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int i = 0; i < m_files->topLevelItemCount(); ++i) {
            auto *item = m_files->topLevelItem(i);
            item->setHidden(!item->text(0).contains(text, Qt::CaseInsensitive));
        }
    });
    auto *find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, search, qOverload<>(&QLineEdit::setFocus));
    connect(back, &QToolButton::clicked, this, [this]() {
        if (m_historyIndex > 0) {
            openFolder(m_history.at(--m_historyIndex), false);
        }
    });
    connect(reload, &QToolButton::clicked, this, [this]() {
        if (m_historyIndex >= 0) {
            openFolder(m_history.at(m_historyIndex), false);
        }
    });
    connect(m_address, &QLineEdit::returnPressed, this, [this]() {
        const QUrl url(m_address->text().trimmed());
        if (url.scheme() != QLatin1String("https") || url.host() != QLatin1String("drive.google.com") ||
            !url.path().startsWith(QLatin1String("/drive/folders/"))) {
            m_status->setText(i18n("Enter a public Google Drive folder link."));
            return;
        }
        openFolder(url.path().section(QLatin1Char('/'), 3, 3));
    });
    connect(m_files, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item) {
        if (item && item->data(0, Qt::UserRole + 1).toBool()) {
            openFolder(item->data(0, Qt::UserRole).toString());
        } else if (item) {
            previewFile(item->data(0, Qt::UserRole).toString(), item->text(0));
        }
    });
}

GoogleDriveBrowser::~GoogleDriveBrowser()
{
    if (m_previewRequest) {
        m_previewRequest->disconnect(this);
        m_previewRequest->abort();
    }
    m_player->stop();
    m_player->setSource(QUrl());
}

void GoogleDriveBrowser::previewFile(const QString &id, const QString &name)
{
    if (m_previewRequest) {
        QNetworkReply *previous = m_previewRequest;
        m_previewRequest = nullptr;
        previous->abort();
    }
    m_player->stop();
    const QString fileName = QFileInfo(name).fileName();
    const QString mime = QMimeDatabase().mimeTypeForFile(fileName, QMimeDatabase::MatchExtension).name();
    const bool video = mime.startsWith(QLatin1String("video/"));
    if (!validId(id) || fileName.isEmpty() || fileName == QLatin1String(".") || fileName == QLatin1String("..") ||
        (!video && !mime.startsWith(QLatin1String("audio/")))) {
        m_previewPanel->hide();
        m_status->setText(i18n("Preview is available for audio and video files."));
        return;
    }
    m_previewPanel->show();
    m_previewName->setText(fileName);
    m_previewStatus->setText(i18n("Preparing preview…"));
    m_previewProgress->setRange(0, 0);
    m_previewProgress->show();
    m_playButton->setEnabled(false);
    m_stopButton->setEnabled(false);
    m_video->setVisible(video);
    if (!m_previewDirectory) {
        m_previewDirectory = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/kdenlive-drive-preview-XXXXXX"));
    }
    if (!m_previewDirectory->isValid()) {
        m_previewProgress->hide();
        m_previewStatus->setText(i18n("Could not create a temporary preview folder."));
        m_status->setText(i18n("Could not create a temporary preview folder."));
        return;
    }
    const QString path = m_previewDirectory->filePath(id + QLatin1Char('-') + fileName);
    auto play = [this, path, fileName]() {
        m_previewPanel->show();
        m_player->setSource(QUrl::fromLocalFile(path));
        m_player->play();
        m_previewProgress->hide();
        m_previewStatus->setText(i18n("Preview ready"));
        m_playButton->setEnabled(true);
        m_stopButton->setEnabled(true);
        m_status->setText(i18n("Previewing %1", fileName));
    };
    if (QFileInfo::exists(path)) {
        play();
        return;
    }
    QUrl url(QStringLiteral("https://drive.usercontent.google.com/download"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("id"), id);
    query.addQueryItem(QStringLiteral("export"), QStringLiteral("download"));
    query.addQueryItem(QStringLiteral("confirm"), QStringLiteral("t"));
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto *reply = m_network->get(request);
    m_previewRequest = reply;
    auto *file = new QSaveFile(path, reply);
    if (!file->open(QIODevice::WriteOnly)) {
        m_previewRequest = nullptr;
        reply->abort();
        reply->deleteLater();
        m_previewProgress->hide();
        m_previewStatus->setText(i18n("Could not save the temporary preview."));
        m_status->setText(i18n("Could not save the temporary preview."));
        return;
    }
    m_previewStatus->setText(i18n("Loading preview…"));
    m_status->setText(i18n("Loading preview of %1…", fileName));
    connect(reply, &QNetworkReply::downloadProgress, this, [this, reply](qint64 received, qint64 total) {
        if (m_previewRequest != reply) {
            return;
        }
        if (total > 0) {
            m_previewProgress->setRange(0, 1000);
            m_previewProgress->setValue(static_cast<int>((received * 1000) / total));
        } else {
            m_previewProgress->setRange(0, 0);
        }
    });
    connect(reply, &QNetworkReply::readyRead, this, [reply, file]() { file->write(reply->readAll()); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, fileName, play]() {
        if (m_previewRequest != reply) {
            file->cancelWriting();
            reply->deleteLater();
            return;
        }
        m_previewRequest = nullptr;
        file->write(reply->readAll());
        const QString type = reply->header(QNetworkRequest::ContentTypeHeader).toString();
        if (reply->error() != QNetworkReply::NoError || type.startsWith(QLatin1String("text/html"), Qt::CaseInsensitive) ||
            file->error() != QFileDevice::NoError || !file->commit()) {
            file->cancelWriting();
            m_previewProgress->hide();
            m_previewStatus->setText(i18n("Could not load this preview. Check that the file is shared publicly."));
            m_status->setText(i18n("Could not download a preview of %1.", fileName));
        } else {
            play();
        }
        reply->deleteLater();
    });
}

void GoogleDriveBrowser::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_loaded) {
        m_loaded = true;
        openFolder(rootId);
    }
}

void GoogleDriveBrowser::openFolder(const QString &id, bool addToHistory)
{
    if (!validId(id)) {
        m_status->setText(i18n("Invalid folder link."));
        return;
    }
    if (m_pending) {
        m_pending->abort();
    }
    if (addToHistory) {
        while (m_history.size() > m_historyIndex + 1) {
            m_history.removeLast();
        }
        m_history.append(id);
        m_historyIndex = m_history.size() - 1;
    }
    const QUrl url(QStringLiteral("https://drive.google.com/drive/folders/") + id);
    m_address->setText(url.toString());
    m_files->clear();
    m_status->setText(i18n("Loading folder…"));
    QNetworkRequest request(url);
    request.setRawHeader("Accept-Language", "en-US,en;q=0.9");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    m_pending = m_network->get(request);
    QNetworkReply *reply = m_pending;
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (m_pending != reply) {
            reply->deleteLater();
            return;
        }
        m_pending = nullptr;
        if (reply->error() != QNetworkReply::NoError) {
            m_status->setText(i18n("Could not load this folder: %1", reply->errorString()));
            reply->deleteLater();
            return;
        }
        const QString html = QString::fromUtf8(reply->readAll());
        reply->deleteLater();
        // Public Drive pages expose their currently listed rows in server-rendered HTML.
        // Keep this parser bounded to rows and fail visibly if Google changes the format.
        static const QRegularExpression rows(QStringLiteral("<tr\\b[^>]*data-id=\"([A-Za-z0-9_-]+)\"[^>]*>(.*?)</tr>"),
                                              QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression namePattern(QStringLiteral("<strong\\b[^>]*class=\"DNoYtb\"[^>]*>(.*?)</strong>"),
                                                     QRegularExpression::DotMatchesEverythingOption);
        static const QRegularExpression tooltipPattern(QStringLiteral("data-tooltip=\"([^\"]*)\""));
        auto matches = rows.globalMatch(html);
        int count = 0;
        while (matches.hasNext()) {
            const auto match = matches.next();
            const QString body = match.captured(2);
            const auto nameMatch = namePattern.match(body);
            const auto tipMatch = tooltipPattern.match(body);
            if (!nameMatch.hasMatch() || !tipMatch.hasMatch()) {
                continue;
            }
            const QString name = QTextDocumentFragment::fromHtml(nameMatch.captured(1)).toPlainText();
            const bool folder = tipMatch.captured(1).endsWith(QLatin1String("folder"), Qt::CaseInsensitive);
            const QString mime = folder ? QString() : QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension).name();
            const bool audio = mime.startsWith(QLatin1String("audio/"));
            const bool video = mime.startsWith(QLatin1String("video/"));
            const QString type = folder ? i18n("Folder") : audio ? i18n("Audio") : video ? i18n("Video") : i18n("File");
            auto *item = new QTreeWidgetItem(m_files, {name, type});
            const QString icon = folder ? QStringLiteral("folder")
                                        : audio ? QStringLiteral("audio-x-generic")
                                                : video ? QStringLiteral("video-x-generic") : QStringLiteral("unknown");
            item->setIcon(0, QIcon::fromTheme(icon));
            item->setData(0, Qt::UserRole, match.captured(1));
            item->setData(0, Qt::UserRole + 1, folder);
            if (folder) {
                item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
            }
            ++count;
        }
        m_status->setText(count ? i18np("%1 item. Click a folder to open it or an audio/video file to preview it; drag a file to Project Bin or timeline.",
                                        "%1 items. Click a folder to open it or an audio/video file to preview it; drag a file to Project Bin or timeline.", count)
                                : i18n("No items found. The folder may be empty, inaccessible, or use an unsupported Drive page format."));
    });
}

QNetworkReply *GoogleDriveBrowser::downloadFile(const QString &id, const QString &name, QObject *context, std::function<void(const QUrl &)> finished)
{
    if (!validId(id)) {
        return nullptr;
    }
    const QString fileName = QFileInfo(name).fileName();
    if (fileName.isEmpty() || fileName == QLatin1String(".") || fileName == QLatin1String("..")) {
        return nullptr;
    }
    const QString directory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/drive-downloads/") + id;
    if (!QDir().mkpath(directory)) {
        pCore->displayMessage(i18n("Could not create the Drive download folder."), ErrorMessage);
        return nullptr;
    }
    const QString path = directory + QLatin1Char('/') + fileName;
    if (QFileInfo(path).size() > 0) {
        finished(QUrl::fromLocalFile(path));
        return nullptr;
    }
    auto *file = new QSaveFile(path, context);
    if (!file->open(QIODevice::WriteOnly)) {
        pCore->displayMessage(i18n("Could not save %1.", fileName), ErrorMessage);
        file->deleteLater();
        return nullptr;
    }
    auto *network = new QNetworkAccessManager(context);
    QUrl url(QStringLiteral("https://drive.usercontent.google.com/download"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("id"), id);
    query.addQueryItem(QStringLiteral("export"), QStringLiteral("download"));
    query.addQueryItem(QStringLiteral("confirm"), QStringLiteral("t"));
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    QNetworkReply *reply = network->get(request);
    pCore->displayMessage(i18n("Downloading %1…", fileName), InformationMessage);
    connect(reply, &QNetworkReply::readyRead, context, [reply, file]() { file->write(reply->readAll()); });
    connect(reply, &QNetworkReply::finished, context, [reply, file, network, fileName, path, finished = std::move(finished)]() {
        file->write(reply->readAll());
        const QString type = reply->header(QNetworkRequest::ContentTypeHeader).toString();
        if (reply->error() != QNetworkReply::NoError || type.startsWith(QLatin1String("text/html"), Qt::CaseInsensitive) || file->error() != QFileDevice::NoError || !file->commit()) {
            file->cancelWriting();
            pCore->displayMessage(i18n("Could not download %1 from Google Drive.", fileName), ErrorMessage);
        } else {
            pCore->displayMessage(i18n("Downloaded %1.", fileName), InformationMessage);
            finished(QUrl::fromLocalFile(path));
        }
        file->deleteLater();
        network->deleteLater();
    });
    return reply;
}
