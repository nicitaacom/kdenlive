/*
    SPDX-FileCopyrightText: 2022 Jean-Baptiste Mardelle <jb@kdenlive.org>
    SPDX-FileCopyrightText: 2022 Eric Jiang
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/
#include "catch.hpp"
#include "test_utils.hpp"
// test specific headers
#include "core.h"
#include "cliptools/captionplan.h"
#include "definitions.h"
#include "doc/docundostack.hpp"
#include "doc/kdenlivedoc.h"
#include <QTemporaryDir>
#include <qjsonarray.h>

using namespace fakeit;

TEST_CASE("Caption splitting and timing", "[Subtitles][Captions]")
{
    using namespace ClipTools;
    const auto text = QStringLiteral("  First line.  Second sentence\n\nThree ");
    const auto lines = splitCaptions(text, CaptionSplit::Lines);
    REQUIRE(lines == QStringList({QStringLiteral("First line.  Second sentence"), QStringLiteral("Three")}));
    REQUIRE(splitCaptions(text, CaptionSplit::Phrases).size() == 3);
    REQUIRE(splitCaptions(text, CaptionSplit::Single) == QStringList({text.trimmed()}));
    REQUIRE(splitCaptions(QStringLiteral("  \n\n "), CaptionSplit::Single).isEmpty());
    const auto cues = timeCaptions(lines, 89, 217, 0, 29.97);
    REQUIRE(cues.size() == 2);
    CHECK(cues.first().start == 89);
    CHECK(cues.first().end == cues.last().start);
    CHECK(cues.last().end == 217);
    CHECK(cues.first().end - cues.first().start > cues.last().end - cues.last().start);
    CHECK(timeCaptions(lines, 89, 90, 0, 25).isEmpty());
    CHECK(timeCaptions(lines, 89, 91, 0, 25).last().start == 90);
    CHECK(timeCaptions(lines, 19, 0, 50, 25).last().end == 119);
}

TEST_CASE("Caption effects round trip without polluting the text", "[Subtitles][Captions]")
{
    using ClipTools::CaptionStyle;
    const QString words = QStringLiteral("Here,  {\\i1}we{\\i0} go!\nGrüße, e\u0301, 👩‍💻");
    SubtitleEvent event(true, GenTime(3), QStringLiteral("Default"), QStringLiteral("Speaker"), 1, 2, 3, QString(), words);
    const auto original = event.toString(0, GenTime(1));
    CHECK(original.endsWith(words));
    CHECK_FALSE(original.contains(QStringLiteral("KdenliveCaption")));
    for (int i = CaptionStyle::None; i <= CaptionStyle::Typewriter; ++i) {
        CaptionStyle style;
        style.motion = CaptionStyle::Motion(i);
        style.look = CaptionStyle::Gold;
        style.alignment = 5;
        style.sizePercent = 7;
        style.durationMs = 550;
        style.resolution = QSize(1080, 1920);
        event.setCaptionStyle(style);
        const auto dialogue = event.toString(2, GenTime(1));
        REQUIRE(dialogue.contains(QStringLiteral("KdenliveCaption")));
        CHECK(dialogue.contains(QStringLiteral("e\u0301")));
        CHECK(dialogue.contains(QStringLiteral("👩‍💻")));
        std::pair<int, GenTime> start;
        const SubtitleEvent read(dialogue, 25, 1., &start);
        REQUIRE(read == event);
        CHECK(start.first == 2);
        CHECK(start.second == GenTime(1));
        CHECK(read.text() == words);
        CHECK(read.toString(2, GenTime(1)) == dialogue);
        auto shortCue = style.toAss(words, 40);
        CHECK_FALSE(shortCue.contains(QStringLiteral("{KdReveal}")));
        CHECK_FALSE(shortCue.contains(QStringLiteral("\\fad(")));
        CHECK(CaptionStyle::fromAss(shortCue) == style);
        CHECK(shortCue == words);
    }
    event.setCaptionStyle({});
    CHECK(event.toString(0, GenTime(1)) == original);
    QString unknown = QStringLiteral("{KdenliveCaption:2:1:0:2:0:0:1920:1080}{\\an2}original");
    const auto untouched = unknown;
    CHECK(CaptionStyle::fromAss(unknown).isDefault());
    CHECK(unknown == untouched);
}

TEST_CASE("Read subtitle file", "[Subtitles]")
{
    // Create timeline
    auto binModel = pCore->projectItemModel();
    binModel->clean();
    std::shared_ptr<DocUndoStack> undoStack = std::make_shared<DocUndoStack>(nullptr);

    // Here we do some trickery to enable testing.
    // We mock the project class so that the undoStack function returns our undoStack
    pCore->setCurrentProfile(QStringLiteral("dv_pal"));
    KdenliveDoc document(undoStack);
    pCore->projectManager()->testSetDocument(&document);
    QDateTime documentDate = QDateTime::currentDateTime();
    KdenliveTests::updateTimeline(false, QString(), QString(), documentDate, 0);
    auto timeline = document.getTimeline(document.uuid());
    pCore->projectManager()->testSetActiveTimeline(timeline);
    KdenliveTests::resetNextId();
    QDir dir = QDir::temp();

    QString documentId = QString::number(QDateTime::currentMSecsSinceEpoch());
    document.setDocumentProperty(QStringLiteral("documentid"), documentId);

    // Initialize subtitle model
    std::shared_ptr<SubtitleModel> subtitleModel = timeline->createSubtitleModel();

    SECTION("Animated captions are one undoable edit and export as plain SRT")
    {
        using ClipTools::CaptionStyle;
        CaptionStyle style;
        style.motion = CaptionStyle::Words;
        style.look = CaptionStyle::Outline;
        SubtitleEvent first(true, GenTime(2), QStringLiteral("Default"), {}, 0, 0, 0, {}, QStringLiteral("Hello, world"));
        first.setCaptionStyle(style);
        auto second = first;
        second.setEndTime(GenTime(5));
        second.setText(QStringLiteral("Second line"));
        const QList<std::pair<GenTime, SubtitleEvent>> captions{{GenTime(0), first}, {GenTime(2), second}};
        const int before = undoStack->index();
        REQUIRE(subtitleModel->addCaptions(0, captions));
        REQUIRE(undoStack->index() == before + 1);
        REQUIRE(subtitleModel->rowCount() == 2);
        CHECK_FALSE(subtitleModel->addCaptions(0, captions));
        CHECK_FALSE(subtitleModel->addCaptions(0, {{GenTime(1), first}}));
        CHECK(undoStack->index() == before + 1);
        undoStack->undo();
        REQUIRE(subtitleModel->rowCount() == 0);
        undoStack->redo();
        REQUIRE(subtitleModel->rowCount() == 2);
        REQUIRE(subtitleModel->getSubtitle(0, GenTime(2)) == second);
        const int id = subtitleModel->getIdForStartPos(0, GenTime());
        auto edited = first;
        style.motion = CaptionStyle::Typewriter;
        edited.setCaptionStyle(style);
        edited.setText(QStringLiteral("Edited text"));
        REQUIRE(subtitleModel->editCaptions({{id, edited}}));
        REQUIRE(subtitleModel->getSubtitle(0, GenTime()) == edited);
        undoStack->undo();
        REQUIRE(subtitleModel->getSubtitle(0, GenTime()) == first);
        undoStack->redo();
        REQUIRE(subtitleModel->getSubtitle(0, GenTime()) == edited);
        REQUIRE(subtitleModel->editSubtitle(id, QStringLiteral("A regular edit")));
        CHECK(subtitleModel->getSubtitle(0, GenTime()).captionStyle() == style);
        QTemporaryDir output;
        REQUIRE(output.isValid());
        QFile srt(output.filePath(QStringLiteral("plain.srt")));
        REQUIRE(subtitleModel->saveSubtitleData(subtitleModel->toJson(), srt.fileName()) == 2);
        REQUIRE(srt.open(QFile::ReadOnly));
        const auto text = srt.readAll();
        CHECK(text.contains("A regular edit"));
        CHECK(text.contains("Second line"));
        CHECK_FALSE(text.contains('{'));
        QFile section(output.filePath(QStringLiteral("section.srt")));
        subtitleModel->subtitleFileFromZone(50, 74, section.fileName());
        REQUIRE(section.open(QFile::ReadOnly));
        CHECK(section.readAll() == QByteArray("1\n00:00:00,000 --> 00:00:01,000\nSecond line\n\n"));
        const auto ass = output.filePath(QStringLiteral("styled.ass"));
        REQUIRE(subtitleModel->saveSubtitleData(subtitleModel->toJson(), ass) == 2);
        subtitleModel->removeAllSubtitles();
        subtitleModel->importSubtitle(ass);
        REQUIRE(subtitleModel->rowCount() == 2);
        CHECK(subtitleModel->getSubtitle(0, GenTime()).captionStyle() == style);
        CHECK(subtitleModel->getSubtitle(0, GenTime(2)) == second);
        subtitleModel->removeAllSubtitles();
    }

    SECTION("Load a subtitle file")
    {
        QString subtitleFile = sourcesPath + "/dataset/01.srt";
        bool ok;
        QByteArray guessedEncoding = SubtitleModel::guessFileEncoding(subtitleFile, &ok);
        CHECK(guessedEncoding == "UTF-8");
        subtitleModel->importSubtitle(subtitleFile, 0, false, 30.00, 30.00, guessedEncoding);
        // Ensure the 3 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 3);
        QList<std::pair<std::pair<int, GenTime>, SubtitleEvent>> allSubs = subtitleModel->getAllSubtitles();
        QList<GenTime> sTime;
        QList<GenTime> controleTime;
        controleTime << GenTime(140, 25) << GenTime(265, 25) << GenTime(503, 25) << GenTime(628, 25) << GenTime(628, 25) << GenTime(875, 25);
        QStringList subtitlesText;
        QStringList control = {QStringLiteral("J'hésite à vérifier"), QStringLiteral("Ce test de sous-titres"), QStringLiteral("!! Quand même !!")};
        for (const auto &s : std::as_const(allSubs)) {
            subtitlesText << s.second.text();
            sTime << s.first.second;
            sTime << s.second.endTime();
        }
        // Ensure the texts are read correctly
        REQUIRE(subtitlesText == control);
        // Ensure timing is correct
        REQUIRE(sTime == controleTime);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    // TODO: qt6 fix
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    SECTION("Load a non-UTF-8 subtitle")
    {
        QString subtitleFile = sourcesPath + "/dataset/01-iso-8859-1.srt";
        bool ok;
        QByteArray guessedEncoding = SubtitleModel::guessFileEncoding(subtitleFile, &ok);
        qDebug() << "Guessed encoding: " << guessedEncoding;
        subtitleModel->importSubtitle(subtitleFile, 0, false, 30.00, 30.00, guessedEncoding);
        // Ensure the 3 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 3);
        QList<std::pair<std::pair<int, GenTime>, SubtitleEvent>> allSubs = subtitleModel->getAllSubtitles();
        QStringList subtitlesText;
        QStringList control = {QStringLiteral("J'hésite à vérifier"), QStringLiteral("Ce test de sous-titres"), QStringLiteral("!! Quand même !!")};
        for (const auto &s : std::as_const(allSubs)) {
            subtitlesText << s.second.text();
        }
        // Ensure that non-ASCII characters are read correctly
        CHECK(subtitlesText == control);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }
#endif

    SECTION("Load ASS file with commas")
    {
        QString subtitleFile = sourcesPath + "/dataset/subs-with-commas.ass";
        bool ok;
        QByteArray guessedEncoding = SubtitleModel::guessFileEncoding(subtitleFile, &ok);
        qDebug() << "Guessed encoding: " << guessedEncoding;
        subtitleModel->importSubtitle(subtitleFile, 0, false, 30.00, 30.00, guessedEncoding);
        // Ensure all 2 lines are loaded
        REQUIRE(subtitleModel->rowCount() == 2);
        QList<std::pair<std::pair<int, GenTime>, SubtitleEvent>> allSubs = subtitleModel->getAllSubtitles();
        QStringList subtitlesText;
        QStringList control = {QStringLiteral("Line with one comma, second part."), QStringLiteral("Line with two commas, second part, third part.")};
        for (const auto &s : std::as_const(allSubs)) {
            subtitlesText << s.second.text();
        }
        // Ensure that non-ASCII characters are read correctly
        CHECK(subtitlesText == control);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Load a broken subtitle file")
    {
        QString subtitleFile = sourcesPath + "/dataset/02.srt";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 2 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 2);
        QList<std::pair<std::pair<int, GenTime>, SubtitleEvent>> allSubs = subtitleModel->getAllSubtitles();
        QList<GenTime> sTime;
        QList<GenTime> controleTime;
        controleTime << GenTime(140, 25) << GenTime(265, 25) << GenTime(628, 25) << GenTime(875, 25);
        QStringList subtitlesText;
        QStringList control = {QStringLiteral("J'hésite à vérifier"), QStringLiteral("!! Quand même !!")};
        for (const auto &s : allSubs) {
            subtitlesText << s.second.text();
            sTime << s.first.second;
            sTime << s.second.endTime();
        }
        // Ensure the texts are read correctly
        REQUIRE(subtitlesText == control);
        // Ensure timing is correct
        REQUIRE(sTime == controleTime);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Preserve multiple spaces in subtitles")
    {
        QString subtitleFile = sourcesPath + "/dataset/multiple-spaces.srt";
        subtitleModel->importSubtitle(subtitleFile);
        const QList<std::pair<std::pair<int, GenTime>, SubtitleEvent>> allSubs = subtitleModel->getAllSubtitles();
        CHECK(allSubs.at(0).second.text().toStdString() == "three   spaces");
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Load SBV subtitle file")
    {
        QString subtitleFile = sourcesPath + "/dataset/01.sbv";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 3 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 3);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Load VTT subtitle file")
    {
        QString subtitleFile = sourcesPath + "/dataset/01.vtt";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 2 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 2);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Load SRT subtitle file with two dots")
    {
        QString subtitleFile = sourcesPath + "/dataset/subs-with-two-dots.srt";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 2 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 2);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Subtitles get whitespace removed at start and end of comment")
    {
        const QString subtitleFile = sourcesPath + "/dataset/extra-whitespace.srt";
        subtitleModel->importSubtitle(subtitleFile);

        // Add another subtitle starting with a newline, which would be invalid in an SRT
        const int subId = KdenliveTests::getNextId();
        REQUIRE(subtitleModel->addSubtitle(subId, {0, GenTime(60)},
                                           SubtitleEvent(true, GenTime(80), "Default", "", 0, 0, 0, "", QStringLiteral("\n   some more whitespaces  \n")),
                                           false, false));
        REQUIRE(subtitleModel->rowCount() == 2);

        const auto allSubs = subtitleModel->getAllSubtitles();
        CHECK(allSubs.at(0).second.text() == "surrounded by whitespace");
        CHECK(allSubs.at(1).second.text() == "some more whitespaces");

        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Comments in SRT export have no leading or trailing whitespace")
    {
        const int subId = KdenliveTests::getNextId();
        REQUIRE(subtitleModel->addSubtitle(subId, {0, GenTime(60)},
                                           SubtitleEvent(true, GenTime(80), "Default", "", 0, 0, 0, "", QStringLiteral("\n   surrounded by whitespace  \n")),
                                           false, false));
        REQUIRE(subtitleModel->rowCount() == 1);

        QTemporaryFile tmp;
        REQUIRE(tmp.open());
        tmp.close();

        subtitleModel->saveSubtitleData(subtitleModel->toJson(), tmp.fileName());

        REQUIRE(tmp.open());
        CHECK(tmp.readAll().toStdString() == R"(1
00:01:00,000 --> 00:01:20,000
surrounded by whitespace

)");

        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Ensure 2 subtitles cannot be place at same frame position")
    {
        // In our current implementation, having 2 subtitles at same start time is not allowed
        int subId = KdenliveTests::getNextId();
        int subId2 = KdenliveTests::getNextId();
        int subId3 = KdenliveTests::getNextId();
        double fps = pCore->getCurrentFps();
        REQUIRE(subtitleModel->addSubtitle(subId, {0, GenTime(50, fps)},
                                           SubtitleEvent(true, GenTime(70, fps), "Default", "", 0, 0, 0, "", QStringLiteral("Hello")), false, false));
        REQUIRE(subtitleModel->addSubtitle(subId2, {0, GenTime(50, fps)},
                                           SubtitleEvent(true, GenTime(90, fps), "Default", "", 0, 0, 0, "", QStringLiteral("Hello2")), false, false) == false);
        REQUIRE(subtitleModel->addSubtitle(subId3, {0, GenTime(100, fps)},
                                           SubtitleEvent(true, GenTime(140, fps), "Default", "", 0, 0, 0, "", QStringLiteral("Second")), false, false));
        REQUIRE(subtitleModel->rowCount() == 2);
        REQUIRE(subtitleModel->moveSubtitle(subId, 0, GenTime(100, fps), false, false) == false);
        REQUIRE(subtitleModel->moveSubtitle(subId, 0, GenTime(300, fps), false, false));
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Ensure we cannot cut overlapping subtitles (it would create 2 subtitles at same frame position")
    {
        // In our current implementation, having 2 subtitles at same start time is not allowed
        int subId = KdenliveTests::getNextId();
        int subId2 = KdenliveTests::getNextId();
        double fps = pCore->getCurrentFps();
        REQUIRE(subtitleModel->addSubtitle(subId, {0, GenTime(50, fps)},
                                           SubtitleEvent(true, GenTime(70, fps), "Default", "", 0, 0, 0, "", QStringLiteral("Hello")), false, false));
        REQUIRE(subtitleModel->addSubtitle(subId2, {0, GenTime(60, fps)},
                                           SubtitleEvent(true, GenTime(90, fps), "Default", "", 0, 0, 0, "", QStringLiteral("Hello2")), false, false));
        REQUIRE(subtitleModel->rowCount() == 2);
        REQUIRE(timeline->requestClipsGroup({subId, subId2}));
        REQUIRE_FALSE(TimelineFunctions::requestClipCut(timeline, subId, 65));
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    SECTION("Read start/end time of the subtitles")
    {
        // srt
        QString subtitleFile = sourcesPath + "/dataset/01.srt";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 3 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 3);
        QList<std::pair<std::pair<int, GenTime>, SubtitleEvent>> allSubs = subtitleModel->getAllSubtitles();
        REQUIRE(allSubs.at(0).first.second.ms() - 5600 < 40);
        REQUIRE(allSubs.at(0).second.endTime().ms() - 10600 < 40);
        REQUIRE(allSubs.at(1).first.second.ms() - 20120 < 40);
        REQUIRE(allSubs.at(1).second.endTime().ms() - 25120 < 40);
        REQUIRE(allSubs.at(2).first.second.ms() - 25120 < 40);
        REQUIRE(allSubs.at(2).second.endTime().ms() - 35000 < 40);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);

        // sbv
        subtitleFile = sourcesPath + "/dataset/01.sbv";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 3 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 3);
        allSubs = subtitleModel->getAllSubtitles();
        REQUIRE(allSubs.at(0).first.second.ms() - 150000 < 40);
        REQUIRE(allSubs.at(0).second.endTime().ms() - 286000 < 40);
        REQUIRE(allSubs.at(1).first.second.ms() - 342000 < 40);
        REQUIRE(allSubs.at(1).second.endTime().ms() - 353000 < 40);
        REQUIRE(allSubs.at(2).first.second.ms() - 411000 < 40);
        REQUIRE(allSubs.at(2).first.second.ms() - 415000 < 40);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);

        // vtt
        subtitleFile = sourcesPath + "/dataset/01.vtt";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 2 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 2);
        allSubs = subtitleModel->getAllSubtitles();
        REQUIRE(allSubs.at(0).first.second.ms() - 600 < 40);
        REQUIRE(allSubs.at(0).second.endTime().ms() - 2000 < 40);
        REQUIRE(allSubs.at(1).first.second.ms() - 2400 < 40);
        REQUIRE(allSubs.at(1).second.endTime().ms() - 4400 < 40);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);

        // ASS
        subtitleFile = sourcesPath + "/dataset/subs-with-commas.ass";
        subtitleModel->importSubtitle(subtitleFile);
        // Ensure the 2 dialogues are loaded
        REQUIRE(subtitleModel->rowCount() == 2);
        allSubs = subtitleModel->getAllSubtitles();
        REQUIRE(allSubs.at(0).first.second.ms() - 580 < 40);
        REQUIRE(allSubs.at(0).second.endTime().ms() - 2980 < 40);
        REQUIRE(allSubs.at(1).first.second.ms() - 4330 < 40);
        REQUIRE(allSubs.at(1).second.endTime().ms() - 9100 < 40);
        subtitleModel->removeAllSubtitles();
        REQUIRE(subtitleModel->rowCount() == 0);
    }

    binModel->clean();
    pCore->projectManager()->closeCurrentDocument(false, false);
}
