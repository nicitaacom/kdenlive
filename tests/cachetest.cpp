/*
    SPDX-FileCopyrightText: 2022 Jean-Baptiste Mardelle <jb@kdenlive.org>
    SPDX-FileCopyrightText: 2022 Eric Jiang
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/
#include "catch.hpp"
#include "test_utils.hpp"
// test specific headers
#include "doc/docundostack.hpp"
#include "doc/kdenlivedoc.h"
#include "doc/kthumb.h"
#include "monitor/scopes/sharedframe.h"

#include "core.h"
#include "utils/thumbnailcache.hpp"

#include <QStandardPaths>
#include <future>
#include <mlt++/Mlt.h>

TEST_CASE("Thumbnail extraction respects the returned pixel format and row stride", "[Cache]")
{
    const auto read = [](mlt_image_format format, QByteArray pixels, int displayWidth = 0) {
        Mlt::Frame frame(mlt_frame_init(nullptr));
        mlt_frame_close(frame.get_frame());
        frame.set("width", 3);
        frame.set("height", 2);
        frame.set("format", int(format));
        mlt_frame_set_image(frame.get_frame(), reinterpret_cast<uint8_t *>(pixels.data()), int(pixels.size()), nullptr);
        return KThumb::getFrame(&frame, 3, 2, displayWidth);
    };
    // The second row starts at byte nine, with no row padding. The result
    // must keep its own pixels after the source frame is released.
    const auto rgb = QByteArray::fromHex("ff0000 0000ff ffff00 ff00ff 00ffff 00ff00");
    const auto image = read(mlt_image_rgb, rgb);
    REQUIRE(image.size() == QSize(3, 2));
    CHECK(image.pixelColor(0, 0) == Qt::red);
    CHECK(image.pixelColor(0, 1) == Qt::magenta);
    CHECK(image.pixelColor(2, 1) == Qt::green);
    const auto wide = read(mlt_image_rgb, rgb, 6);
    REQUIRE(wide.size() == QSize(6, 2));
    CHECK(wide.pixelColor(5, 1) == Qt::green);
    const auto rgba = read(mlt_image_rgba, QByteArray::fromHex("ff00007f 0000ffff ffff00ff ff00ff00 00ffffff 00ff0040"));
    REQUIRE(rgba.size() == QSize(3, 2));
    CHECK(rgba.pixelColor(0, 0) == QColor(255, 0, 0, 127));
    CHECK(rgba.pixelColor(2, 1) == QColor(0, 255, 0, 64));
    CHECK(read(mlt_image_yuv422, QByteArray(12, '\0')).isNull());
}

TEST_CASE("The preview distinguishes a repaint from a new edit at the same position", "[Cache]")
{
    const auto makeFrame = [](uint8_t channel) {
        Mlt::Frame raw(mlt_frame_init(nullptr));
        mlt_frame_close(raw.get_frame());
        raw.set("width", 4);
        raw.set("height", 2);
        raw.set("format", int(mlt_image_rgb));
        auto *data = static_cast<uint8_t *>(mlt_pool_alloc(24));
        std::fill_n(data, 24, channel);
        mlt_frame_set_image(raw.get_frame(), data, 24, mlt_pool_release);
        return SharedFrame(raw);
    };
    const auto original = makeFrame(57);
    const SharedFrame repaint(original);
    const auto edit = makeFrame(99);
    CHECK(original.sharesFrameWith(repaint));
    CHECK(original.get_position() == edit.get_position());
    CHECK_FALSE(original.sharesFrameWith(edit));
    REQUIRE(original.get_image(mlt_image_rgb));
    CHECK(original.get_image(mlt_image_rgb)[23] == 57);
    // This producer has no converter. Consumers must never see RGB bytes
    // masquerading as RGBA or planar YUV, even on a repeated request.
    CHECK_FALSE(original.get_image(mlt_image_rgba));
    CHECK_FALSE(repaint.get_image(mlt_image_rgba));
    CHECK_FALSE(original.get_image(mlt_image_yuv420p));
    CHECK_FALSE(SharedFrame().get_image(mlt_image_rgba));
    CHECK(edit.get_image(mlt_image_rgb)[23] == 99);
}

TEST_CASE("Cache insert-remove", "[Cache]")
{
    // Create timeline
    auto binModel = pCore->projectItemModel();
    std::shared_ptr<DocUndoStack> undoStack = std::make_shared<DocUndoStack>(nullptr);

    // Here we do some trickery to enable testing.
    // We mock the project class so that the undoStack function returns our undoStack
    KdenliveDoc document(undoStack);
    Mock<KdenliveDoc> docMock(document);
    When(Method(docMock, getCacheDir)).AlwaysReturn(QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)));
    KdenliveDoc &mockedDoc = docMock.get();

    pCore->projectManager()->testSetDocument(&mockedDoc);
    QDateTime documentDate = QDateTime::currentDateTime();
    KdenliveTests::updateTimeline(false, QString(), QString(), documentDate, 0);
    auto timeline = mockedDoc.getTimeline(mockedDoc.uuid());
    pCore->projectManager()->testSetActiveTimeline(timeline);

    // Create bin clip
    QString binId = KdenliveTests::createProducer(pCore->getProjectProfile(), "red", binModel, 20, false);

    SECTION("Insert and remove thumbnail")
    {
        QImage img(100, 100, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::red);
        ThumbnailCache::get()->storeThumbnail(binId, 0, img, false);
        REQUIRE(ThumbnailCache::get()->checkIntegrity());
        ThumbnailCache::get()->storeThumbnail(binId, 0, img, false);
        REQUIRE(ThumbnailCache::get()->checkIntegrity());
    }
    SECTION("Repeated access keeps the most recent frames and supports partial invalidation")
    {
        auto &cache = ThumbnailCache::get();
        cache->clearCache();
        // Two 4 MB thumbnails fit in the 10 MB cache. Accessing the first
        // twice should protect it when a third thumbnail is inserted.
        QImage img(1000, 1000, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::red);
        cache->storeThumbnail(binId, 0, img, false);
        cache->storeThumbnail(binId, 1, img, false);
        REQUIRE(cache->getThumbnail(binId, 0, true) == img);
        REQUIRE(cache->getThumbnail(binId, 0, true) == img);
        cache->storeThumbnail(binId, 2, img, false);
        REQUIRE(cache->hasThumbnail(binId, 0, true));
        REQUIRE_FALSE(cache->hasThumbnail(binId, 1, true));
        REQUIRE(cache->hasThumbnail(binId, 2, true));
        cache->invalidateThumbsForClip(binId, {0, 1});
        REQUIRE_FALSE(cache->hasThumbnail(binId, 0, true));
        REQUIRE(cache->hasThumbnail(binId, 2, true));
        cache->invalidateThumbsForClip(binId);
        REQUIRE_FALSE(cache->hasThumbnail(binId, 2, true));
        REQUIRE(cache->checkIntegrity());
    }
    SECTION("A late render cannot replace a newer thumbnail")
    {
        auto &cache = ThumbnailCache::get();
        const auto clip = binModel->getClipByBinID(binId);
        const QString current = clip->hashForThumbs();
        REQUIRE_FALSE(current.isEmpty());
        QImage img(100, 100, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::blue);
        cache->storeThumbnail(binId, 3, img, false, current);
        img.fill(Qt::red);
        cache->storeThumbnail(binId, 3, img, false, QStringLiteral("outdated"));
        CHECK(cache->getThumbnail(binId, 3, true).pixelColor(0, 0) == Qt::blue);
    }
    SECTION("Concurrent title thumbnails use isolated graphic scenes")
    {
        REQUIRE(KThumb::mayRenderTitle(ClipType::Text));
        REQUIRE(KThumb::mayRenderTitle(ClipType::TextTemplate));
        REQUIRE(KThumb::mayRenderTitle(ClipType::Timeline));
        REQUIRE_FALSE(KThumb::mayRenderTitle(ClipType::AV));
        REQUIRE_FALSE(KThumb::mayRenderTitle(ClipType::Image));
        const auto draw = [](int number) {
            const auto xml = QStringLiteral("<kdenlivetitle duration=\"50\" width=\"720\" height=\"576\" out=\"49\">"
                                            "<item type=\"QGraphicsTextItem\" z-index=\"0\"><position x=\"40\" y=\"60\">"
                                            "<transform>1,0,0,0,1,0,0,0,1</transform></position>"
                                            "<content font=\"DejaVu Sans\" font-pixel-size=\"84\" font-color=\"255,255,255,255\">Title %1</content></item>"
                                            "<background color=\"0,0,0,0\"/></kdenlivetitle>").arg(number);
            auto source = std::make_unique<Mlt::Producer>(pCore->thumbProfile(), "kdenlivetitle");
            source->set("xmldata", xml.toUtf8().constData());
            return KThumb::renderThumbnail(std::move(source), ClipType::Text, 0);
        };
        const auto first = draw(1);
        const auto second = draw(2);
        REQUIRE_FALSE(first.isNull());
        REQUIRE_FALSE(second.isNull());
        REQUIRE(first != second);
        std::vector<std::future<bool>> workers;
        for (int i = 0; i < 4; ++i) {
            workers.emplace_back(std::async(std::launch::async, [&, i] {
                for (int j = 0; j < 8; ++j) {
                    if ((i + j) % 2 ? draw(1) != first : draw(2) != second) {
                        return false;
                    }
                }
                return true;
            }));
        }
        for (auto &worker : workers) {
            REQUIRE(worker.get());
        }
    }
    pCore->projectManager()->closeCurrentDocument(false, false);
}

TEST_CASE("getAudioKey() should dereference `ok` param", "ThumbnailCache") {
    // Create timeline
    auto binModel = pCore->projectItemModel();
    std::shared_ptr<DocUndoStack> undoStack = std::make_shared<DocUndoStack>(nullptr);

    // Here we do some trickery to enable testing.
    // We mock the project class so that the undoStack function returns our undoStack
    KdenliveDoc document(undoStack);
    Mock<KdenliveDoc> docMock(document);
    When(Method(docMock, getCacheDir)).AlwaysReturn(QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)));
    KdenliveDoc &mockedDoc = docMock.get();

    pCore->projectManager()->testSetDocument(&mockedDoc);
    QDateTime documentDate = QDateTime::currentDateTime();
    KdenliveTests::updateTimeline(false, QString(), QString(), documentDate, 0);
    auto timeline = mockedDoc.getTimeline(mockedDoc.uuid());
    pCore->projectManager()->testSetActiveTimeline(timeline);

    // Create bin clip
    QString binId = KdenliveTests::createProducer(pCore->getProjectProfile(), "red", binModel, 20, false);

    SECTION("Request invalid id")
    {
        // Catches a bug where, after setting *ok, the code checks
        //     if (ok) {
        // instead of
        //     if (*ok) {
        bool ok = true;
        KdenliveTests::getAudioKey(QStringLiteral("nonexistent-key"), &ok);
        REQUIRE(ok == false);
        REQUIRE_FALSE(ThumbnailCache::get()->hasThumbnail(QStringLiteral("nonexistent-key"), -1));
        REQUIRE(ThumbnailCache::get()->getAudioThumbnail(QStringLiteral("nonexistent-key")).isNull());
    }
    SECTION("Request valid id")
    {
        bool ok = false;
        KdenliveTests::getAudioKey(binId, &ok);
        REQUIRE(ok == true);
    }
    pCore->projectManager()->closeCurrentDocument(false, false);
}
