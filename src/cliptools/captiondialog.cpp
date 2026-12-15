/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "cliptool.h"
#include "bin/clipcreator.hpp"
#include "bin/model/subtitlemodel.hpp"
#include "captionplan.h"
#include "core.h"
#include "mainwindow.h"
#include "monitor/monitormanager.h"
#include "preview.h"
#include "timeline2/view/timelinewidget.h"

#include <KLocalizedString>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStyle>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <mlt++/Mlt.h>

namespace ClipTools {
namespace {
QSize scriptSize(const std::shared_ptr<SubtitleModel> &model)
{
    if (model) {
        const auto &info = model->scriptInfo();
        const auto x = info.find(QStringLiteral("PlayResX")), y = info.find(QStringLiteral("PlayResY"));
        if (x != info.end() && y != info.end()) {
            const QSize res(x->second.toInt(), y->second.toInt());
            if (!res.isEmpty() && res.width() <= 65536 && res.height() <= 65536) {
                return res;
            }
        }
    }
    return pCore->getCurrentFrameDisplaySize();
}

SubtitleStyle baseStyle(const std::shared_ptr<SubtitleModel> &model, const QString &name)
{
    if (model && model->getAllSubtitleStyles().count(name)) {
        return model->getSubtitleStyle(name);
    }
    SubtitleStyle style;
    const int height = pCore->getCurrentFrameDisplaySize().height();
    style.setFontSize(height / 18);
    style.setMarginV(height / 27);
    return style;
}

// Use the same ASS renderer as the timeline. No live project filter or producer is
// touched, and a still from the selected clip makes caption contrast easy to judge.
class CaptionPreview final : public QWidget
{
public:
    CaptionPreview(TimelineWidget *timeline, int clipId)
        : m_profile(mlt_profile_clone(pCore->getProjectProfile().get_profile()))
        , m_size(previewSize(pCore->getCurrentFrameDisplaySize(), 640))
        , m_fps(pCore->getCurrentFps())
    {
        m_profile.set_width(m_size.width());
        m_profile.set_height(m_size.height());
        m_profile.set_sample_aspect(1, 1);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_view, 1);
        m_view->setAccessibleName(i18n("Caption preview"));
        auto *transport = new QHBoxLayout;
        layout->addLayout(transport);
        m_button->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-start")));
        m_button->setToolTip(i18n("Play or pause caption preview"));
        m_button->setAccessibleName(m_button->toolTip());
        m_seek->setAccessibleName(i18n("Caption preview position"));
        transport->addWidget(m_button);
        transport->addWidget(m_seek, 1);
        transport->addWidget(m_time);

        m_clock.setInterval(qRound(1000. / std::clamp(m_fps, 1., 30.)));
        connect(&m_clock, &QTimer::timeout, this, [this] {
            m_seek->setValue(std::min(m_seek->maximum(), m_first + int(m_elapsed.elapsed() * m_fps / 1000.)));
            if (m_seek->value() == m_seek->maximum()) {
                pause();
            }
        });
        connect(m_seek, &QSlider::sliderPressed, this, &CaptionPreview::pause);
        connect(m_seek, &QSlider::valueChanged, this, &CaptionPreview::showFrame);
        connect(m_button, &QToolButton::clicked, this, [this] {
            if (m_clock.isActive()) {
                pause();
            } else {
                if (m_seek->value() == m_seek->maximum()) {
                    m_seek->setValue(0);
                }
                play();
            }
        });

        const auto model = timeline->model();
        if (m_dir.isValid() && model->isClip(clipId) && !model->isAudioTrack(model->getClipTrackId(clipId))) {
            const auto source = previewSource(model, clipId, {});
            int offset = pCore->getMonitorPosition() - model->getClipPosition(clipId);
            const int length = model->getClipPlaytime(clipId);
            if (offset <= 0 || offset >= length) {
                offset = length / 2;
            }
            const auto frame = frameAt(source, offset, m_size);
            if (!frame.isNull()) {
                QImage still(m_size, QImage::Format_RGB32);
                still.fill(QColor(33, 38, 48));
                QPainter painter(&still);
                painter.drawImage(0, 0, frame);
                painter.end();
                const QString path = m_dir.filePath(QStringLiteral("background.png"));
                if (still.save(path)) {
                    m_background = path;
                }
            }
        }
    }

    bool setCaption(SubtitleEvent event, const SubtitleStyle &base, QSize resolution, int length)
    {
        pause();
        m_source.reset();
        if (!m_dir.isValid()) {
            return false;
        }
        QFile file(m_dir.filePath(QStringLiteral("preview.ass")));
        if (!file.open(QFile::WriteOnly | QFile::Truncate)) {
            return false;
        }
        event.setStyleName(QStringLiteral("Default"));
        event.setEndTime(GenTime(length, m_fps));
        QTextStream stream(&file);
        stream << "[Script Info]\nScriptType: v4.00+\nPlayResX: " << resolution.width() << "\nPlayResY: " << resolution.height()
               << "\nScaledBorderAndShadow: yes\nWrapStyle: 0\n\n[V4+ Styles]\n"
                  "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, "
                  "ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
               << base.toString(QStringLiteral("Default")) << "\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
               << event.toString(0, GenTime()).replace(u'\n', QStringLiteral("\\N")) << Qt::endl;
        file.close();

        if (!m_background.isEmpty()) {
            m_source = ClipCreator::createImageProducer(m_profile, m_background);
        }
        if (!m_source || !m_source->is_valid()) {
            m_source = std::make_shared<Mlt::Producer>(m_profile, nullptr, "color:#212630");
        }
        Mlt::Filter overlay(m_profile, "avfilter.subtitles");
        if (!m_source->is_valid() || !overlay.is_valid()) {
            return false;
        }
        m_source->set("length", length);
        m_source->set_in_and_out(0, length - 1);
        overlay.set("av.filename", file.fileName().toUtf8().constData());
        overlay.set("av.alpha", 1);
        if (m_source->attach(overlay) != 0) {
            return false;
        }
        {
            const QSignalBlocker blocker(m_seek);
            m_seek->setRange(0, length - 1);
            m_seek->setValue(0);
        }
        if (!showFrame()) {
            return false;
        }
        if (event.captionStyle().motion != CaptionStyle::None) {
            play();
        }
        return true;
    }

private:
    void play()
    {
        m_first = m_seek->value();
        m_elapsed.restart();
        m_clock.start();
        m_button->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-pause")));
    }

    void pause()
    {
        m_clock.stop();
        m_button->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-start")));
    }

    bool showFrame()
    {
        const auto frame = frameAt(m_source, m_seek->value(), m_size);
        if (frame.isNull()) {
            pause();
            return false;
        }
        m_view->setImage(frame);
        m_time->setText(i18n("%1 / %2 s", QString::number(m_seek->value() / m_fps, 'f', 2), QString::number((m_seek->maximum() + 1) / m_fps, 'f', 2)));
        return true;
    }

    QTemporaryDir m_dir;
    Mlt::Profile m_profile;
    QSize m_size;
    double m_fps;
    QString m_background;
    std::shared_ptr<Mlt::Producer> m_source;
    Preview *m_view{new Preview};
    QToolButton *m_button{new QToolButton};
    QSlider *m_seek{new PreviewSlider};
    QLabel *m_time{new QLabel};
    QTimer m_clock;
    QElapsedTimer m_elapsed;
    int m_first{0};
};
class CaptionDialog final : public QDialog
{
public:
    CaptionDialog(TimelineWidget *timeline, int clipId, const QList<int> &ids)
        : QDialog(timeline->window())
        , m_timeline(timeline)
        , m_model(timeline->model()->getSubtitleModel())
        , m_ids(ids)
        , m_edit(!ids.isEmpty())
        , m_layer(m_edit ? m_model->getLayerForId(ids.first()) : m_model ? m_model->activeSubLayer() : 0)
        , m_resolution(scriptSize(m_model))
        , m_fps(pCore->getCurrentFps())
        , m_position(std::max(0, pCore->getMonitorPosition()))
    {
        setWindowTitle(m_edit ? i18n("Edit and Animate Captions") : i18n("Add Captions"));
        setObjectName(QStringLiteral("caption_editor"));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 12, 16, 12);
        layout->setSpacing(12);
        auto *columns = new QHBoxLayout;
        columns->setSpacing(16);
        layout->addLayout(columns, 1);
        auto *left = new QVBoxLayout;
        columns->addLayout(left, 1);
        auto *cueRow = new QHBoxLayout;
        cueRow->addWidget(new QLabel(i18n("Preview")));
        m_cue->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_cue->setAccessibleName(i18n("Preview caption"));
        cueRow->addWidget(m_cue, 1);
        left->addLayout(cueRow);
        const auto model = timeline->model();
        const bool fitClip = model->isClip(clipId);
        if (!fitClip) {
            clipId = timeline->controller()->getMainSelectedClip();
        }
        if (model->isClip(clipId)) {
            m_clipStart = model->getClipPosition(clipId);
            m_clipEnd = m_clipStart + model->getClipPlaytime(clipId);
        }
        if (m_edit) {
            for (int id : m_ids) {
                const auto event = existing(id);
                const auto range = m_model->getInOut(id);
                m_cues.append({event.text(), range.first, range.second});
            }
        }
        int background = clipId;
        if (!model->isClip(background) || model->isAudioTrack(model->getClipTrackId(background))) {
            const int pos = m_edit ? m_cues.first().start : fitClip ? m_clipStart : m_position;
            for (int i = model->getTracksCount() - 1; i >= 0; --i) {
                const int track = model->getTrackIndexFromPosition(i);
                if (!model->isAudioTrack(track)) {
                    background = model->getClipByPosition(track, pos);
                    if (background >= 0) {
                        break;
                    }
                }
            }
        }
        m_preview = new CaptionPreview(timeline, background);
        left->addWidget(m_preview, 2);
        auto *textLabel = new QLabel(m_ids.size() > 1 ? i18n("Selected captions") : i18n("Caption text"));
        textLabel->setBuddy(m_text);
        left->addWidget(textLabel);
        m_text->setObjectName(QStringLiteral("captionText"));
        m_text->installEventFilter(this);
        m_text->setPlaceholderText(i18n("Type a caption or paste several lines here…"));
        m_text->setMinimumHeight(fontMetrics().height() * 4);
        m_text->setTabChangesFocus(true);
        if (m_edit) {
            QStringList lines;
            for (const auto &cue : std::as_const(m_cues)) {
                lines.append(cue.text);
            }
            m_text->setPlainText(lines.join(u'\n'));
            m_text->setReadOnly(m_ids.size() > 1);
        }
        left->addWidget(m_text, 1);

        auto *scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *settings = new QWidget;
        auto *panel = new QVBoxLayout(settings);
        panel->setContentsMargins(2, 0, 8, 0);
        panel->setSpacing(12);
        auto heading = [panel](const QString &text) {
            auto *label = new QLabel(text);
            auto font = label->font();
            font.setBold(true);
            label->setFont(font);
            panel->addWidget(label);
        };
        auto form = [panel] {
            auto *rows = new QFormLayout;
            rows->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            panel->addLayout(rows);
            return rows;
        };
        if (m_edit) {
            heading(i18n("Apply appearance to"));
            m_scope = new QComboBox;
            m_scope->addItem(i18np("This caption", "%1 selected captions", m_ids.size()));
            if (std::all_of(ids.cbegin(), ids.cend(), [this](int id) { return m_model->getLayerForId(id) == m_layer; })) {
                m_scope->addItem(i18n("All captions on this layer"));
            }
            m_scope->setAccessibleName(i18n("Apply appearance to"));
            panel->addWidget(m_scope);
            auto *note = new QLabel(i18n("Timing stays the same. You can trim each caption on the timeline."));
            note->setWordWrap(true);
            panel->addWidget(note);
        } else {
            heading(i18n("Text and timing"));
            auto *timing = form();
            m_split = new QComboBox;
            m_split->addItems({i18n("One per line"), i18n("Short phrases"), i18n("One caption")});
            m_split->setToolTip(i18n("Short phrases split at sentence breaks or after about six words. One caption keeps line breaks."));
            timing->addRow(i18n("Split text"), m_split);
            m_range = new QComboBox;
            m_range->addItem(i18n("From playhead"), Playhead);
            if (m_clipEnd > m_clipStart) {
                m_range->addItem(i18n("Fit selected clip"), Clip);
                if (fitClip) {
                    m_range->setCurrentIndex(1);
                }
            }
            if (timeline->controller()->zoneOut() > timeline->controller()->zoneIn()) {
                m_range->addItem(i18n("Fit timeline zone"), Zone);
            }
            timing->addRow(i18n("Timing"), m_range);
            m_seconds = new QDoubleSpinBox;
            m_seconds->setRange(0.1, 600.);
            m_seconds->setSingleStep(0.25);
            m_seconds->setValue(2.5);
            m_seconds->setSuffix(i18n(" s"));
            timing->addRow(i18n("Per caption"), m_seconds);
            auto *note = new QLabel(i18n("Fitting gives longer lines more time. You can trim each caption on the timeline."));
            note->setWordWrap(true);
            panel->addWidget(note);
        }
        heading(i18n("Appearance"));
        auto *style = form();
        m_look->addItems({i18n("Subtitle style"), i18n("Outlined white"), i18n("Outlined yellow"), i18n("Drop shadow")});
        style->addRow(i18n("Look"), m_look);
        m_align->addItem(i18n("Subtitle style"), 0);
        m_align->addItem(i18n("Bottom"), 2);
        m_align->addItem(i18n("Center"), 5);
        m_align->addItem(i18n("Top"), 8);
        style->addRow(i18n("Position"), m_align);
        m_size->setRange(0, 30);
        m_size->setSpecialValueText(i18n("Subtitle style"));
        m_size->setSuffix(i18n("% of height"));
        style->addRow(i18n("Size"), m_size);
        heading(i18n("Entrance animation"));
        auto *motion = form();
        m_motion->setObjectName(QStringLiteral("captionMotion"));
        m_motion->addItems({i18n("None"), i18n("Fade in"), i18n("Pop"), i18n("Rise"), i18n("Slide in"), i18n("Word by word"), i18n("Typewriter")});
        motion->addRow(i18n("Animation"), m_motion);
        m_speed->setRange(0., 60.);
        m_speed->setSingleStep(.1);
        m_speed->setSpecialValueText(i18n("Automatic"));
        m_speed->setSuffix(i18n(" s"));
        m_speed->setDecimals(2);
        m_speed->setToolTip(i18n("Automatic spreads words and letters over the caption, and keeps other entrances short."));
        motion->addRow(i18n("Duration"), m_speed);
        auto *original = new QPushButton(i18n("Use subtitle style without animation"));
        connect(original, &QPushButton::clicked, this, [this] { loadStyle({}); });
        panel->addWidget(original);
        panel->addStretch();
        scroll->setWidget(settings);
        scroll->setFixedWidth(std::max(355, panel->minimumSize().width() + this->style()->pixelMetric(QStyle::PM_ScrollBarExtent)));
        columns->addWidget(scroll);
        m_status->setWordWrap(true);
        m_status->setMinimumHeight(fontMetrics().height() * 2);
        layout->addWidget(m_status);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        m_apply = buttons->button(QDialogButtonBox::Ok);
        m_apply->setEnabled(m_edit);
        m_apply->setText(m_edit ? i18nc("@action:button", "Apply  (Ctrl+Enter)") : i18nc("@action:button", "Add Captions  (Ctrl+Enter)"));
        m_apply->setDefault(true);
        m_apply->setToolTip(i18n("Apply (Ctrl+Enter)"));
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &CaptionDialog::apply);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

        CaptionStyle initial;
        if (m_edit) {
            initial = existing(m_ids.first()).captionStyle();
        } else {
            initial.motion = CaptionStyle::Words;
            initial.look = CaptionStyle::Outline;
            initial.sizePercent = 7;
            initial.alignment = 2;
        }
        loadStyle(initial);
        m_debounce.setSingleShot(true);
        m_debounce.setInterval(160);
        connect(&m_debounce, &QTimer::timeout, this, &CaptionDialog::updatePreview);
        connect(m_cue, &QComboBox::activated, this, &CaptionDialog::updatePreview);
        connect(m_text, &QPlainTextEdit::textChanged, this, &CaptionDialog::changed);
        for (auto *combo : {m_split, m_range, m_look, m_align, m_motion, m_scope}) {
            if (combo) {
                connect(combo, &QComboBox::currentIndexChanged, this, &CaptionDialog::changed);
            }
        }
        if (m_seconds) {
            connect(m_seconds, &QDoubleSpinBox::valueChanged, this, &CaptionDialog::changed);
        }
        connect(m_size, &QSpinBox::valueChanged, this, &CaptionDialog::changed);
        connect(m_speed, &QDoubleSpinBox::valueChanged, this, &CaptionDialog::changed);
        resize(QSize(1010, 660).boundedTo(screen()->availableGeometry().size() - QSize(40, 70)));
        m_text->setFocus();
        changed();
    }

private:
    enum Timing { Playhead, Clip, Zone };

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // Keep the main window's Render shortcut out of the caption text box.
        if (watched == m_text && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
            const auto *key = static_cast<QKeyEvent *>(event);
            if (key->modifiers().testFlag(Qt::ControlModifier) && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                event->accept();
                if (event->type() == QEvent::KeyPress) {
                    apply();
                }
                return true;
            }
        }
        return QDialog::eventFilter(watched, event);
    }

    SubtitleEvent existing(int id) const
    {
        return m_model->getSubtitle(m_model->getLayerForId(id), m_model->getStartPosForId(id));
    }

    void loadStyle(const CaptionStyle &style)
    {
        m_motion->setCurrentIndex(int(style.motion));
        m_speed->setValue(style.durationMs / 1000.);
        m_look->setCurrentIndex(int(style.look));
        m_align->setCurrentIndex(m_align->findData(style.alignment));
        m_size->setValue(style.sizePercent);
    }

    CaptionStyle appearance() const
    {
        CaptionStyle style;
        style.motion = CaptionStyle::Motion(m_motion->currentIndex());
        style.look = CaptionStyle::Look(m_look->currentIndex());
        style.alignment = m_align->currentData().toInt();
        style.sizePercent = m_size->value();
        style.durationMs = style.motion == CaptionStyle::None ? 0 : qRound(1000 * m_speed->value());
        style.resolution = m_resolution;
        return style;
    }
void changed()
    {
        m_speed->setEnabled(m_motion->currentIndex() != CaptionStyle::None);
        if (!m_edit) {
            m_seconds->setEnabled(m_range->currentData().toInt() == Playhead);
        }
        m_debounce.start();
    }

    bool plan()
    {
        if (m_edit) {
            if (m_ids.size() == 1) {
                m_cues.first().text = m_text->toPlainText();
            }
        } else {
            const QStringList lines = splitCaptions(m_text->toPlainText(), CaptionSplit(m_split->currentIndex()));
            int start = m_position, end = 0, perCaption = 0;
            switch (m_range->currentData().toInt()) {
            case Clip:
                start = m_clipStart;
                end = m_clipEnd;
                break;
            case Zone:
                start = m_timeline->controller()->zoneIn();
                end = m_timeline->controller()->zoneOut();
                break;
            default:
                perCaption = std::max(1, qRound(m_seconds->value() * m_fps));
                break;
            }
            m_cues = timeCaptions(lines, start, end, perCaption, m_fps);
        }
        if (m_text->toPlainText().trimmed().isEmpty()) {
            m_status->setText(i18n("Enter text to add a caption. Ctrl+Enter applies your changes."));
            return false;
        }
        if (m_cues.isEmpty()) {
            m_status->setText(i18n("There are more captions than frames. Choose a longer range or use fewer captions."));
            return false;
        }
        const int start = m_cues.first().start;
        const int end = m_cues.last().end;
        const auto tc = [this](int frame) { return m_timeline->controller()->timecode(frame); };
        if (!m_edit && m_model && !m_model->getItemsInRange(m_layer, start, end - 1).empty()) {
            m_status->setText(i18n("A caption already occupies part of %1 – %2. Choose a different range or move the existing caption.", tc(start), tc(end)));
            return false;
        }
        QString message = i18np("%1 caption", "%1 captions", m_cues.size()) + QStringLiteral("    ") + tc(start) + QStringLiteral(" – ") + tc(end);
        if (m_edit && m_scope->currentIndex() == 1) {
            message = i18n("All captions on this layer will use the selected appearance. Each keeps its own text and timing.");
        }
        if (m_model && m_model->isDisabled()) {
            message += QStringLiteral("    ") + i18n("Subtitles are disabled on this timeline.");
        } else if (!m_edit && std::any_of(m_cues.cbegin(), m_cues.cend(), [this](const Cue &cue) { return cue.end - cue.start < m_fps * .35; })) {
            message += QStringLiteral("    ") + i18n("Some captions are very short. Consider a longer range.");
        }
        m_status->setText(message);
        return true;
    }

    SubtitleEvent eventFor(int index) const
    {
        const auto &cue = m_cues.at(index);
        const auto name = m_model ? m_model->getLayerDefaultStyle(m_layer) : QStringLiteral("Default");
        SubtitleEvent event = m_edit ? existing(m_ids.at(index)) : SubtitleEvent(true, GenTime(cue.end, m_fps), name, {}, 0, 0, 0, {}, {});
        event.setText(cue.text);
        event.setCaptionStyle(appearance());
        return event;
    }

    void updatePreview()
    {
        m_debounce.stop();
        m_apply->setEnabled(plan());
        int index = std::max(0, m_cue->currentIndex());
        m_cue->clear();
        for (const auto &cue : std::as_const(m_cues)) {
            m_cue->addItem(QStringLiteral("%1   %2").arg(m_timeline->controller()->timecode(cue.start), cue.text.simplified().left(60)));
        }
        if (m_cues.isEmpty() || m_cues.first().text.trimmed().isEmpty()) {
            m_cue->addItem(i18n("Example"));
            m_cue->setEnabled(false);
            SubtitleEvent example(true, GenTime(2.5), QStringLiteral("Default"), {}, 0, 0, 0, {}, i18n("Your caption appears here"));
            example.setCaptionStyle(appearance());
            m_preview->setCaption(example, baseStyle(m_model, example.styleName()), m_resolution, qRound(m_fps * 2.5));
            return;
        }
        index = std::min(index, int(m_cues.size()) - 1);
        m_cue->setCurrentIndex(index);
        m_cue->setEnabled(m_cues.size() > 1);
        const auto event = eventFor(index);
        const auto &cue = m_cues.at(index);
        if (!m_preview->setCaption(event, baseStyle(m_model, event.styleName()), m_resolution, cue.end - cue.start)) {
            m_status->setText(i18n("Caption preview unavailable. Check the subtitles filter in your MLT installation."));
        }
    }

    void apply()
    {
        m_debounce.stop();
        if (!plan()) {
            m_apply->setEnabled(false);
            return;
        }
        pCore->window()->showSubtitleTrack();
        m_model = m_timeline->model()->getSubtitleModel();
        if (!m_model || m_model->isLocked()) {
            m_status->setText(i18n("Unlock the subtitle track before editing captions."));
            return;
        }
        bool saved;
        if (m_edit) {
            QMap<int, SubtitleEvent> changes;
            if (m_scope->currentIndex() == 1) {
                const auto subtitles = m_model->getAllSubtitles();
                const auto style = appearance();
                for (const auto &[start, event] : subtitles) {
                    if (start.first != m_layer || !event.isDialogue() || event.text().trimmed().isEmpty()) {
                        continue;
                    }
                    auto updated = event;
                    updated.setCaptionStyle(style);
                    changes.insert(m_model->getIdForStartPos(start.first, start.second), updated);
                }
            }
            for (int i = 0; i < m_ids.size(); ++i) {
                changes.insert(m_ids.at(i), eventFor(i));
            }
            saved = m_model->editCaptions(changes);
        } else {
            QList<std::pair<GenTime, SubtitleEvent>> captions;
            for (int i = 0; i < m_cues.size(); ++i) {
                captions.append({GenTime(m_cues.at(i).start, m_fps), eventFor(i)});
            }
            saved = m_model->addCaptions(m_layer, captions);
        }
        if (!saved) {
            m_status->setText(i18n("Could not apply captions. Check the selected range and subtitle layer."));
            return;
        }
        accept();
    }

    TimelineWidget *m_timeline;
    std::shared_ptr<SubtitleModel> m_model;
    QList<int> m_ids;
    const bool m_edit;
    const int m_layer;
    const QSize m_resolution;
    const double m_fps;
    const int m_position;
    int m_clipStart{-1};
    int m_clipEnd{-1};
    QList<Cue> m_cues;
    QTimer m_debounce;
    CaptionPreview *m_preview;
    QPlainTextEdit *m_text{new QPlainTextEdit};
    QComboBox *m_cue{new QComboBox};
    QComboBox *m_split{nullptr};
    QComboBox *m_range{nullptr};
    QComboBox *m_scope{nullptr};
    QDoubleSpinBox *m_seconds{nullptr};
    QComboBox *m_look{new QComboBox};
    QComboBox *m_align{new QComboBox};
    QSpinBox *m_size{new QSpinBox};
    QComboBox *m_motion{new QComboBox};
    QDoubleSpinBox *m_speed{new QDoubleSpinBox};
    QLabel *m_status{new QLabel};
    QPushButton *m_apply;
};

bool canEdit(TimelineWidget *timeline)
{
    if (!timeline || !timeline->model()) {
        return false;
    }
    const auto model = timeline->model()->getSubtitleModel();
    if (model && model->isLocked()) {
        pCore->displayMessage(i18n("Unlock the subtitle track before editing captions."), InformationMessage, 3500);
        return false;
    }
    return true;
}
} // namespace

void openCaptions(TimelineWidget *timeline, int clipId)
{
    if (!canEdit(timeline)) {
        return;
    }
    pCore->monitorManager()->pauseActiveMonitor();
    CaptionDialog dialog(timeline, clipId, {});
    dialog.exec();
}

void editCaptions(TimelineWidget *timeline)
{
    if (!canEdit(timeline)) {
        return;
    }
    const auto model = timeline->model()->getSubtitleModel();
    QList<int> ids;
    if (model) {
        for (int id : timeline->model()->getCurrentSelection()) {
            if (model->hasSubtitle(id) && model->getIsDialogue(id)) {
                ids.append(id);
            }
        }
        if (ids.isEmpty()) {
            const int id = model->getSubtitleIdAtPosition(model->activeSubLayer(), pCore->getMonitorPosition());
            if (id >= 0 && model->getIsDialogue(id)) {
                ids.append(id);
            }
        }
    }
    if (ids.isEmpty()) {
        pCore->displayMessage(i18n("Select a caption on the timeline or move the playhead over one."), InformationMessage, 3500);
        return;
    }
    std::sort(ids.begin(), ids.end(), [model](int a, int b) { return model->getStartPosForId(a) < model->getStartPosForId(b); });
    pCore->monitorManager()->pauseActiveMonitor();
    CaptionDialog dialog(timeline, -1, ids);
    dialog.exec();
}
} // namespace ClipTools
