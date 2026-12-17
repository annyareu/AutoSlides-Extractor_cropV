#pragma once

// Included by gui_layout_test.cpp after the English regression tests.
#include "cropimageview.h"
#include "uilanguage.h"
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>

namespace RussianGui {
using UILanguage::text;

static QPushButton* button(QWidget& owner, const QString& source)
{
    const auto caption = text(source);
    for (auto* item : owner.findChildren<QPushButton*>())
        if (item->text() == caption && item->isVisible()) return item;
    return nullptr;
}

static bool capture(QWidget& widget, const QDir& dir, const QString& name)
{
    QApplication::processEvents();
    auto picture = widget.grab();
    CHECK(!picture.isNull());
    if (picture.width() > 1440 || picture.height() > 960)
        picture = picture.scaled(1440, 960, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    CHECK(picture.save(dir.filePath("ru-" + name + ".png")));
    return true;
}

// The editor, area picker and importer all run nested event loops. Scope both
// the callback and safety timer to this click so a failure cannot hang CI.
template<class Exercise>
static bool openDialog(QWidget& parent, const QString& caption, Exercise exercise, int delay = 50)
{
    auto* trigger = button(parent, caption);
    CHECK(trigger && trigger->isEnabled());
    bool passed = false;
    QTimer watchdog;
    QObject::connect(&watchdog, &QTimer::timeout, [] {
        if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
            dialog->reject();
    });
    watchdog.start(5000);
    QTimer::singleShot(delay, &watchdog, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || dialog == &parent) return;
        passed = exercise(*dialog);
        if (!passed) dialog->reject();
    });
    trigger->click();
    return passed;
}

// Four one-second teaching slides. The speaker is a drawn symbol. Both
// preview dialogs decode the resulting video through the production path.
static bool demo(const QDir& root, const QString& source)
{
    CHECK(root.mkdir("slides_demo"));
    QDir slides(root.filePath("slides_demo"));
    CHECK(TimelineMetadata::setSource(slides.path(), source, 4., 0.));
    const QStringList topics{"Весна", "Лето", "Осень", "Зима"};
    for (int i = 0; i < topics.size(); ++i) {
        QImage image(768, 432, QImage::Format_RGB32);
        image.fill(QColor("#f3f6fb"));
        QPainter paint(&image);
        paint.setRenderHint(QPainter::Antialiasing);
        auto font = QApplication::font();
        font.setPixelSize(34);
        font.setBold(true);
        paint.setFont(font);
        paint.setPen(QColor("#162b50"));
        paint.drawText(38, 70, topics[i]);
        font.setBold(false);
        font.setPixelSize(23);
        paint.setFont(font);
        paint.drawText(38, 112, "Солнечные дни");
        for (int j = 0; j < 3; ++j) {
            const int count = 4 + (i * 3 + j * 5 + 2) % 18;
            const int y = 380 - count * 10;
            paint.fillRect(48 + j * 145, y, 108, 380 - y, QColor("#197e89"));
            paint.drawText(87 + j * 145, y - 10, QString::number(count));
        }
        paint.fillRect(528, 0, 240, 432, QColor("#233d63"));
        paint.setPen(Qt::NoPen);
        paint.setBrush(QColor("#b8d7ff"));
        paint.drawEllipse(QPoint(645 + i * 3, 151), 44, 44);
        paint.drawRoundedRect(567, 208, 162, 85, 40, 40);
        paint.setPen(Qt::white);
        paint.drawText(QRect(528, 320, 240, 50), Qt::AlignCenter, "Ведущий");
        paint.end();
        const auto name = QString("slide_demo_00%1.png").arg(i + 1);
        CHECK(image.save(slides.filePath(name)));
        CHECK(TimelineMetadata::addConfirmedCapture(slides.path(), i, i, name));
    }
    VideoExportOptions options;
    options.audioMode = VideoExportOptions::AudioMode::None;
    options.targetHeight = 0;
    const auto result = VideoExporter::exportFolder(slides.path(), source, options);
    if (!result.ok) qCritical() << result.error;
    CHECK(result.ok && result.frames == 4);
    return true;
}

static bool check(QApplication& app, const QDir& dir)
{
    QTemporaryDir root;
    CHECK(root.isValid());
    const QString source = root.filePath("demo.mp4");
    CHECK(demo(QDir(root.path()), source));
    MainWindow window;
    window.resize(1150, 760);
    window.show();
    app.processEvents();
    auto* queue = window.findChild<VideoQueue*>();
    auto* table = window.findChild<QTableWidget*>();
    auto* mode = window.findChild<QComboBox*>("captureMode");
    auto* language = window.findChild<QPushButton*>("uiLanguage");
    auto* output = window.findChild<QLineEdit*>();
    CHECK(queue && table && mode && language && output && !UILanguage::russian());
    output->setText("Slides");
    CHECK(queue->addVideo(source) == 0);
    table->setCurrentCell(0, 0);
    table->selectRow(0);
    app.processEvents();
    CHECK(mode->currentText() == "Auto Motion Capture" && button(window, "Start"));

    // Exercise the language button: toggle installs the dictionary and the
    // main window refreshes in place, retaining the already selected source.
    language->click();
    app.processEvents();
    CHECK(UILanguage::russian() && language->text() == "English");
    CHECK(mode->isEnabled() && mode->currentIndex() == int(CaptureMode::Auto));
    CHECK(mode->currentText() == text("Auto Motion Capture") && mode->currentText().contains("Авто"));
    CHECK(table->currentRow() == 0 && queue->getVideo(0)->filePath == source);
    CHECK(button(window, "Start") && button(window, "Start")->isEnabled());
    const QFontMetrics metrics(mode->font());
    // Both desktop and offscreen runs must have readable Russian glyphs.
    // CMake supplies the Windows system font directory to the latter.
    for (auto character : QStringLiteral("АёЖйя"))
        CHECK(metrics.inFont(character));
    CHECK(metrics.horizontalAdvance(mode->currentText()) < mode->width());
    CHECK(capture(window, dir, "main"));

    CHECK(openDialog(window, "Set Analysis Areas...", [&](QDialog& areas) {
        auto* time = areas.findChild<QDoubleSpinBox*>();
        auto* view = areas.findChild<CropImageView*>();
        auto* list = areas.findChild<QListWidget*>();
        auto* frame = button(areas, "Frame from Video");
        auto* include = button(areas, "Add Include Area");
        auto* exclude = button(areas, "Add Exclude Area");
        auto* apply = button(areas, "Apply");
        CHECK(time && view && list && frame && include && exclude && apply);
        time->setValue(0);
        frame->click();
        view->setInitialSelection(QRect(0, 0, 528, 432));
        include->click();
        view->setInitialSelection(QRect(528, 0, 240, 432));
        exclude->click();
        CHECK(list->count() == 2 && apply->isEnabled());
        CHECK(capture(areas, dir, "areas"));
        apply->click();
        return true;
    }));
    const auto& regions = queue->getVideo(0)->analysisRegions;
    CHECK(regions.includes.size() == 1 && regions.exclusions.size() == 1);

    CHECK(openDialog(window, "Video Editor...", [&](QDialog& editor) {
        editor.resize(760,560);
        CHECK(editorControlsContained(editor) && editor.width() <= 900);
        editor.resize(1160, 740);
        CHECK(openDialog(editor, "Import…", [&](QDialog& importer) {
            auto* input = importer.findChild<QPlainTextEdit*>();
            auto* replace = button(importer, "Replace marks");
            CHECK(input && replace && !replace->isEnabled());
            input->setPlainText("00:00:00,000 --> 00:00:01,000 S\n00:00:01,000 --> 00:00:02,000 D\n"
                                "00:00:02,000 --> 00:00:03,000 S\n00:00:03,000 --> 00:00:04,000 D");
            CHECK(replace->isEnabled());
            CHECK(capture(importer, dir, "import"));
            replace->click();
            return true;
        }));
        auto* apply = button(editor, "Save and apply (Ctrl+S)");
        CHECK(apply && apply->isEnabled());
        CHECK(capture(editor, dir, "editor"));
        apply->click();
        return true;
    }, 250));
    CHECK(queue->getVideo(0)->captureMode == CaptureMode::Reviewed);
    const auto saved = MotionMap::loadReview(MotionMap::sidecar(source), MotionMap::identity(source, 4000000));
    CHECK(saved.automatic && saved.cutMode == MotionMap::CutMode::Exclude && saved.output.size() == 2);
    const auto kept=MotionMap::keptRanges(saved,4000000);
    CHECK((kept==std::vector<MotionPlan::Range>{{0,1000000},{2000000,3000000}}));

    ReviewSlidesDialog review(root.path(), true, 95, AutoCropConfig{});
    review.resize(1130, 700);
    review.show();
    app.processEvents();
    CHECK(QMetaObject::invokeMethod(&review, "onReviewFolder", Q_ARG(int, 0)));
    const auto items = review.findChildren<ReviewItemWidget*>();
    CHECK(items.size() == 4);
    items.first()->setChecked(true);
    CHECK(capture(review, dir, "review"));
    review.reject();

    ConfigManager manager;
    SettingsDialog settings(manager.loadConfig(), &manager, 0, &window);
    settings.resize(840, 855);
    settings.show();
    app.processEvents();
    CHECK(button(settings, "INI file") && button(settings, "Apply"));
    CHECK(capture(settings, dir, "settings"));
    settings.reject();
    language->click();
    app.processEvents();
    CHECK(!UILanguage::russian() && mode->currentText() == "Apply saved edits");
    CHECK(table->currentRow() == 0 && queue->getVideo(0)->filePath == source);
    qInfo() << "Russian UI, areas, text import and language round trip PASS";
    return true;
}
} // namespace RussianGui
