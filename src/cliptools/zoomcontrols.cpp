/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "clipeditor.h"
#include "objecttracker.h"
#include "preview.h"
#include "timeline2/view/timelinewidget.h"

#include <KLocalizedString>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QProgressDialog>
#include <QPromise>
#include <QPushButton>
#include <QSlider>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace ClipTools {
void ClipEditor::buildZoom(QVBoxLayout *panel)
{
    const QString help = i18n("Click a subject or draw a box around it. Move to another frame and click again to guide the zoom, or use Track forward.");
    m_hint->setText(help);
    auto redraw = [this] { refresh(); };
    auto *zoom = addSlider(panel, i18n("Magnification"), m_zoom.percent, 100, 1000, 10, 100, QStringLiteral("×"), redraw);
    auto *in = addSlider(panel, i18n("Zoom in"), m_zoom.inMs, 0, 10000, 50, 1000, i18n(" s"), redraw);
    auto *out = addSlider(panel, i18n("Zoom out"), m_zoom.outMs, 0, 10000, 50, 1000, i18n(" s"), redraw);
    in->setSpecialValueText(i18n("Instant"));
    out->setSpecialValueText(i18n("Off"));
    panel->addSpacing(8);
    auto *range = new QLabel;
    panel->addWidget(range);
    auto *rangeRow = new QHBoxLayout;
    auto *first = new QPushButton(i18n("Start here"));
    auto *last = new QPushButton(i18n("End here"));
    auto *whole = new QPushButton(i18n("Whole clip"));
    rangeRow->addWidget(first);
    rangeRow->addWidget(last);
    rangeRow->addWidget(whole);
    panel->addLayout(rangeRow);
    auto *preview = new QPushButton(QIcon::fromTheme(QStringLiteral("media-playback-start")), i18n("Preview zoom"));
    panel->addWidget(preview);

    auto *line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    panel->addWidget(line);
    auto *status = new QLabel;
    panel->addWidget(status);
    auto *keys = new QHBoxLayout;
    auto *previous = new QToolButton;
    auto *next = new QToolButton;
    previous->setIcon(QIcon::fromTheme(QStringLiteral("media-skip-backward")));
    next->setIcon(QIcon::fromTheme(QStringLiteral("media-skip-forward")));
    auto *remove = new QPushButton(i18n("Remove"));
    auto *clear = new QPushButton(i18n("Clear"));
    previous->setToolTip(i18n("Previous focus point"));
    next->setToolTip(i18n("Next focus point"));
    previous->setAccessibleName(previous->toolTip());
    next->setAccessibleName(next->toolTip());
    remove->setToolTip(i18n("Remove the focus point at this frame"));
    clear->setToolTip(i18n("Clear all focus points"));
    keys->addWidget(previous);
    keys->addWidget(next);
    keys->addWidget(remove);
    keys->addWidget(clear);
    panel->addLayout(keys);
    auto *track = new QPushButton(QIcon::fromTheme(QStringLiteral("find-location")), i18n("Track forward"));
    track->setToolTip(i18n("Follow the boxed subject from this frame to the end of the zoom. Replaces focus points along the tracked section."));
    panel->addWidget(track);
    panel->addStretch();
    auto begin = [this] { return std::max(m_in, m_zoom.first); };
    auto end = [this] { return m_zoom.last < 0 ? m_in + m_length - 1 : std::min(m_in + m_length - 1, m_zoom.last); };
    m_zoomControls = [=, this] {
        const int frame = m_in + m_seek->value();
        if (begin() > end()) {
            range->setText(i18n("Outside this cut. Choose Whole clip to reset."));
        } else {
            range->setText(i18n("Range   %1 – %2", timecode(begin() - m_in), timecode(end() - m_in)));
        }
        first->setEnabled(frame < end());
        last->setEnabled(frame > begin());
        preview->setEnabled(begin() <= end());
        const auto &path = m_zoom.path;
        auto prior = path.lowerBound(frame);
        auto after = path.upperBound(frame);
        previous->setEnabled(prior != path.begin() && std::prev(prior).key() >= m_in);
        next->setEnabled(after != path.end() && after.key() < m_in + m_length);
        remove->setEnabled(m_zoom.path.contains(frame));
        clear->setEnabled(!m_zoom.path.isEmpty());
        track->setEnabled(!m_box.isEmpty() && frame < end() && frame >= begin());
        status->setText(i18np("%1 focus point", "%1 focus points", m_zoom.path.size()));
        if (!m_box.isEmpty()) {
            m_box.moveCenter(focusAt(m_zoom.path, frame));
        }
    };
    auto change = [this] {
        stop();
        updateZoom();
        refresh();
    };
    connect(first, &QPushButton::clicked, this, [this, change] { m_zoom.first = m_in + m_seek->value(); change(); });
    connect(last, &QPushButton::clicked, this, [this, change] { m_zoom.last = m_in + m_seek->value(); change(); });
    connect(whole, &QPushButton::clicked, this, [this, change] { m_zoom.first = m_zoom.last = -1; change(); });
    connect(preview, &QPushButton::clicked, this, [this, begin, end] { play(begin() - m_in, end() - m_in); });
    connect(previous, &QToolButton::clicked, this, [this] {
        auto it = std::as_const(m_zoom.path).lowerBound(m_in + m_seek->value());
        if (it != m_zoom.path.cbegin()) {
            m_view->setCurrentIndex(1);
            m_seek->setValue(std::prev(it).key() - m_in);
        }
    });
    connect(next, &QToolButton::clicked, this, [this] {
        auto it = std::as_const(m_zoom.path).upperBound(m_in + m_seek->value());
        if (it != m_zoom.path.cend()) {
            m_view->setCurrentIndex(1);
            m_seek->setValue(it.key() - m_in);
        }
    });
    connect(remove, &QPushButton::clicked, this, [this, change] {
        m_zoom.path.remove(m_in + m_seek->value());
        if (m_zoom.path.isEmpty()) m_box = {};
        m_view->setCurrentIndex(1);
        change();
    });
    connect(clear, &QPushButton::clicked, this, [this, change, help] {
        m_zoom.path.clear();
        m_box = {};
        m_hint->setText(help);
        m_view->setCurrentIndex(1);
        change();
    });
    m_preview->targeted = [this, change](QRectF target) {
        if (m_shown != m_seek->value()) return;
        m_box = target;
        m_zoom.path[m_in + m_shown] = target.center();
        m_hint->setText(i18n("The white frame shows the final crop. Add more focus points, track the subject, or preview the zoom."));
        change();
    };
    connect(track, &QPushButton::clicked, this, &ClipEditor::trackForward);
    m_reset = [=, this] {
        m_zoom = {};
        m_box = {};
        zoom->setValue(m_zoom.percent / 100.);
        in->setValue(m_zoom.inMs / 1000.);
        out->setValue(m_zoom.outMs / 1000.);
        m_view->setCurrentIndex(1);
        m_hint->setText(help);
        change();
    };
    updateZoom();
}

void ClipEditor::updateZoom()
{
    if (m_zoomControls) {
        m_zoomControls();
        m_seek->update();
    }
}

void ClipEditor::trackForward()
{
    if (m_tracking.isRunning() || m_box.isEmpty() || m_shown != m_seek->value()) return;
    stop();
    const int start = m_shown;
    const int end = m_zoom.last < 0 ? m_length - 1 : std::min(m_length - 1, m_zoom.last - m_in);
    if (end <= start) return;
    auto source = previewSource(m_timeline->model(), m_clipId, m_previewBoundary);
    if (!source) {
        m_hint->setText(i18n("Cannot read the selected clip."));
        return;
    }
    m_cancel = std::make_shared<std::atomic_bool>(false);
    auto *progress = new QProgressDialog(i18n("Tracking the selected subject…"), i18n("Cancel"), 0, end - start, this);
    progress->setWindowModality(Qt::WindowModal);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    progress->setMinimumDuration(0);
    progress->setValue(0);
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
    m_panel->setEnabled(false);
    connect(progress, &QProgressDialog::canceled, this, [cancel = m_cancel] { cancel->store(true); });
    connect(&m_tracking, &QFutureWatcher<TrackResult>::progressValueChanged, progress, &QProgressDialog::setValue);
    connect(&m_tracking, &QFutureWatcher<TrackResult>::finished, this, [this, progress, start] {
        progress->hide();
        progress->deleteLater();
        m_buttons->button(QDialogButtonBox::Ok)->setEnabled(true);
        m_panel->setEnabled(true);
        if (m_cancel->load()) {
            m_hint->setText(i18n("Tracking canceled. Your focus points are unchanged."));
            return;
        }
        const auto result = m_tracking.result();
        m_hint->setText(result.message);
        if (result.path.size() < 2) return;
        // Only replace the tracked interval. Earlier points and any manual
        // corrections after tracking was lost remain intact.
        const int last = result.path.lastKey();
        auto it = m_zoom.path.lowerBound(m_in + start);
        while (it != m_zoom.path.end() && it.key() <= m_in + last) it = m_zoom.path.erase(it);
        for (auto point = result.path.cbegin(); point != result.path.cend(); ++point) {
            m_zoom.path.insert(m_in + point.key(), point.value());
        }
        m_view->setCurrentIndex(1);
        m_seek->setValue(last);
        updateZoom();
        refresh();
    }, Qt::SingleShotConnection);
    const auto size = previewSize(m_size, 480);
    m_tracking.setFuture(QtConcurrent::run([source, start, end, size, box = m_box, cancel = m_cancel](QPromise<TrackResult> &promise) {
        promise.setProgressRange(0, end - start);
        TrackResult result;
        ObjectTracker tracker;
        if (!tracker.start(frameAt(source, start, size), box)) {
            result.message = i18n("Choose a larger box with a visible edge or some detail inside.");
            promise.addResult(result);
            return;
        }
        QVector<QPointF> points{box.center()};
        for (int i = start + 1; i <= end; ++i) {
            if (cancel->load()) return;
            if (!tracker.advance(frameAt(source, i, size))) break;
            points.append(tracker.center());
            promise.setProgressValue(i - start);
        }
        if (cancel->load()) return;
        const int last = int(points.size()) - 1;
        // Suppress single-pixel jitter without shifting the start and end.
        for (int i = 0; i <= last; ++i) {
            const QPointF point = i == 0 || i == last ? points[i] : (points[i - 1] + 2 * points[i] + points[i + 1]) / 4.;
            result.path.insert(start + i, point);
        }
        result.message = last + start == end ? i18n("Tracking complete. Preview the zoom and adjust any point by clicking the subject.")
                                            : i18n("Tracking stopped when the subject was lost. Draw a new box to continue from here.");
        promise.addResult(result);
    }));
}
} // namespace ClipTools
