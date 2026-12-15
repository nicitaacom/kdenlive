/* SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL */
#include "catch.hpp"
#include "statusbarmessagelabel.h"

#include <QCoreApplication>
#include <QProgressBar>
#include <algorithm>

TEST_CASE("Action confirmations update immediately and leave other status messages intact", "[StatusBar]")
{
    StatusBarMessageLabel bar(nullptr);
    const auto visible = [&bar](const QString &text) {
        const auto labels = bar.findChildren<QLabel *>();
        return std::any_of(labels.begin(), labels.end(), [&](const QLabel *label) { return !label->isHidden() && label->text() == text; });
    };
    const auto first = QStringLiteral("Pasted image on V2");
    const auto last = QStringLiteral("Pasted image on V6");
    const auto saving = QStringLiteral("Saving…");
    const auto saved = QStringLiteral("Saved");

    SECTION("A new action replaces the previous confirmation and its timer")
    {
        bar.showImmediateMessage(first, OperationCompletedMessage, 2000);
        REQUIRE(visible(first));
        bar.showImmediateMessage(last, OperationCompletedMessage, 0);
        CHECK_FALSE(visible(first));
        REQUIRE(visible(last));
        bar.showImmediateMessage(saving, ProcessingJobMessage);
        QCoreApplication::processEvents();
        CHECK_FALSE(visible(last));
        REQUIRE(visible(saving));
        bar.showImmediateMessage(saved, OperationCompletedMessage, 0);
        CHECK_FALSE(visible(saving));
        REQUIRE(visible(saved));
        QCoreApplication::processEvents();
        CHECK_FALSE(visible(saved));
        CHECK_FALSE(visible(first));
        CHECK_FALSE(visible(last));
    }

    SECTION("A queued error remains visible while saving")
    {
        const auto error = QStringLiteral("Could not import a clip");
        bar.setMessage(error, ErrorMessage);
        bar.showImmediateMessage(saving, ProcessingJobMessage);
        QCoreApplication::processEvents();
        REQUIRE(visible(error));
        REQUIRE(visible(saving));
        bar.showImmediateMessage(saved, OperationCompletedMessage, 0);
        QCoreApplication::processEvents();
        CHECK_FALSE(visible(saved));
        CHECK(visible(error));
    }

    SECTION("Pasting during a background job keeps its progress bar")
    {
        const auto job = QStringLiteral("Loading clips");
        bar.setProgressMessage(job, ProcessingJobMessage, 37, true);
        QCoreApplication::processEvents();
        const auto *progress = bar.findChild<QProgressBar *>();
        REQUIRE(progress);
        REQUIRE_FALSE(progress->isHidden());
        bar.showImmediateMessage(first, OperationCompletedMessage, 2000);
        CHECK(visible(job));
        CHECK(visible(first));
        CHECK_FALSE(progress->isHidden());
        CHECK(progress->value() == 37);
    }
}
