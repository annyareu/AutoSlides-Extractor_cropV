#pragma once

// Included by gui_layout_test.cpp, using its CHECK macro and QApplication.
#include "reviewslidesdialog.h"
#include "smartcopyexporter.h"
#include "timelinemetadata.h"
#include "trashmanager.h"
#include "videoexporter.h"
#include <QClipboard>
#include <QFile>
#include <QMenu>
#include <QMimeData>
#include <QUrl>

static bool checkReviewFiles()
{
    QTemporaryDir root;
    CHECK(root.isValid());
    QDir base(root.path());
    CHECK(base.mkdir("slides_fixture"));
    QDir folder(base.filePath("slides_fixture"));
    const QStringList names{"slide_fixture_001.png", "slide_fixture_002.png", "slide_fixture_003.png"};
    QImage slide(960, 540, QImage::Format_RGB32);
    slide.fill(Qt::darkBlue);
    int index = 0;
    for (const auto& name : names) {
        CHECK(slide.save(folder.filePath(name)));
        CHECK(TimelineMetadata::addConfirmedCapture(folder.path(), index, index, name));
        ++index;
    }
    const auto removed = folder.filePath("slide_fixture_004.jpg");
    CHECK(QFile::copy(folder.filePath(names.first()), removed));
    CHECK(TrashManager::moveToApplicationTrash(removed, root.path(), "manual", "manual", "fixture"));
    const auto trash = QDir(TrashManager::getTrashDirectory(root.path())).filePath(
                            TrashManager::encodeTrashFilename(removed, "manual"));
    ReviewSlidesDialog review(root.path(), true, 95, AutoCropConfig{});
    review.show();
    QApplication::processEvents();
    auto* table = review.findChild<QTableWidget*>();
    CHECK(table && table->rowCount() == 1);
    CHECK(table->item(0, 2)->text() == "3" && table->item(0, 3)->text() == "1");
    CHECK(QMetaObject::invokeMethod(&review, "onReviewFolder", Q_ARG(int, 0)));
    QApplication::processEvents();
    auto findItem = [&](const QString& path) -> ReviewItemWidget* {
        for (auto* item : review.findChildren<ReviewItemWidget*>())
            if (item->getImagePath() == path) return item;
        return nullptr;
    };
    const auto first = folder.filePath(names.at(0)), middle = folder.filePath(names.at(1));
    CHECK(findItem(first) && findItem(middle) && findItem(trash));
    findItem(first)->setChecked(true);
    findItem(middle)->setChecked(true);
    findItem(trash)->setChecked(true);
    // Never touch the user's desktop clipboard when launching the test manually.
    if (QApplication::platformName() == "offscreen") {
        CHECK(QMetaObject::invokeMethod(&review, "copySelectedFiles"));
        auto* mime = QApplication::clipboard()->mimeData();
        CHECK(mime && mime->urls().size() == 3);
        CHECK(mime->urls().at(0).toLocalFile() == first && mime->urls().at(2).toLocalFile() == trash);
        findItem(first)->customContextMenuRequested(QPoint(10, 10));
        auto* menu = review.findChild<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
        CHECK(menu);
        QStringList actions;
        for (auto* action : menu->actions()) {
            actions << action->text();
            if (action->text() == "Copy Image") action->trigger();
        }
        CHECK(actions.contains("Open Image") && actions.contains("Show in Folder"));
        CHECK(QApplication::clipboard()->image().size() == slide.size());
        menu->close();
    }

    // Simulate Explorer removing a live file and a file inside application trash.
    CHECK(QFile::rename(middle, base.filePath("outside.png")));
    CHECK(QFile::rename(trash, base.filePath("outside.jpg")));
    CHECK(QMetaObject::invokeMethod(&review, "refreshAfterReturn"));
    CHECK(!findItem(middle) && !findItem(trash) && findItem(first) && findItem(first)->isChecked());
    CHECK(review.findChildren<ReviewItemWidget*>().size() == 2);
    CHECK(TrashManager::getTrashCount(root.path()) == 1); // retained metadata, not visible
    TimelineData timeline;
    CHECK(TimelineMetadata::load(folder.path(), timeline));
    CHECK(timeline.events.size() == 3 && timeline.resolutions.value(timeline.events.at(1).id).state == "canonical");
    auto segments = VideoExporter::buildSegments(timeline, folder.path());
    CHECK(segments.size() == 2 && segments.first().file == names.first() && segments.last().start == 2.0);
    CHECK(SmartCopyExporter::validateRetainedSlides(timeline, folder.path()).contains(names.at(1)));
    // Two passes can mark the last slide as a duplicate of the middle one,
    // itself a duplicate of the first. Only the first file remains on disk.
    TimelineData chain = timeline;
    auto& b = chain.resolutions[chain.events.at(1).id];
    b.state = "duplicate";
    b.duplicateOf = names.first();
    auto& c = chain.resolutions[chain.events.at(2).id];
    c.state = "duplicate";
    c.duplicateOf = names.at(1);
    CHECK(QFile::rename(folder.filePath(names.last()), base.filePath("last.png")));
    CHECK(SmartCopyExporter::validateRetainedSlides(chain, folder.path()).isEmpty());
    CHECK(VideoExporter::buildSegments(chain, folder.path()).size() == 1);
    b.duplicateOf = names.last();
    CHECK(SmartCopyExporter::validateRetainedSlides(chain, folder.path()).contains("Circular"));
    b.duplicateOf = "../outside.png";
    CHECK(SmartCopyExporter::validateRetainedSlides(chain, folder.path()).contains("Invalid"));
    CHECK(QFile::rename(base.filePath("last.png"), folder.filePath(names.last())));
    CHECK(QFile::rename(first, base.filePath("first.png")));
    segments = VideoExporter::buildSegments(timeline, folder.path());
    CHECK(segments.size() == 2 && segments.first().file.isEmpty() && segments.last().file == names.last());
    CHECK(QFile::rename(base.filePath("first.png"), first));
    CHECK(QFile::rename(base.filePath("outside.png"), middle));
    CHECK(QFile::rename(base.filePath("outside.jpg"), trash));
    CHECK(QMetaObject::invokeMethod(&review, "onRefreshImages"));
    CHECK(findItem(middle) && findItem(trash) && !findItem(middle)->isChecked());
    CHECK(VideoExporter::buildSegments(timeline, folder.path()).size() == 3);
    findItem(first)->viewClicked();
    CHECK(QMetaObject::invokeMethod(&review, "onStartCrop"));
    CHECK(QFile::rename(first, base.filePath("first.png")));
    CHECK(QMetaObject::invokeMethod(&review, "refreshAfterReturn"));
    CHECK(!findItem(first) && !QFile::exists(first));
    CHECK(QMetaObject::invokeMethod(&review, "onBackToFolders"));
    CHECK(table->item(0, 2)->text() == "2" && table->item(0, 3)->text() == "1");
    CHECK(QFile::rename(trash, base.filePath("outside.jpg")));
    CHECK(QMetaObject::invokeMethod(&review, "onRefreshFolders"));
    CHECK(table->item(0, 3)->text() == "0");
    qInfo() << "Review refresh, selection, clipboard, trash and export timeline PASS";
    return true;
}
