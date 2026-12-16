// Instantiate the actual desktop widgets; no mock layout or personal data.
#include "mainwindow.h"
#include "settingsdialog.h"
#include "configmanager.h"
#include <QApplication>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <QDir>
#include <QGroupBox>
#include <QPushButton>
#include <QFont>
#include <QTabWidget>
#include <QImage>
#include <QPixmap>
#include <QDebug>
#include <QLayout>

#include <cstdio>
#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "GUI FAIL at %s:%d: %s\n", __FILE__, __LINE__, #condition); std::fflush(stderr); return false; } } while (false)

#include "review_files_test.h"
#include "editor_test.h"
#include "russian_gui.h"

static bool checkButtons(MainWindow& window)
{
    QGroupBox* input = nullptr;
    for (auto* group : window.findChildren<QGroupBox*>())
        if (group->title() == "Video Input") input = group;
    CHECK(input);
    auto* mode = input->findChild<QComboBox*>("captureMode");
    CHECK(mode && mode->isVisible() && mode->count() == 3);
    CHECK(mode->itemText(0) == "Slides only" && mode->itemText(1) == "Auto Motion Capture"
          && mode->itemText(2) == "Apply saved edits");
    CHECK(mode->height() >= mode->minimumSizeHint().height());
    CHECK(input->rect().contains(QRect(mode->mapTo(input, QPoint()), mode->size())));
    const QStringList expected{"Add Videos", "Remove Selected", "Set Analysis Areas...",
                               "Video Editor...", "Scenarios..."};
    QStringList seen;
    for (auto* button : input->findChildren<QPushButton*>()) {
        CHECK(button->isVisible());
        const QRect rect(button->mapTo(input, QPoint()), button->size());
        if (button->height() < button->minimumSizeHint().height() ||
            !input->rect().contains(rect)) {
            qCritical() << "Clipped Video Input button" << button->text()
                        << rect << button->minimumSizeHint() << input->size();
            return false;
        }
        seen << button->text();
    }
    CHECK(seen.size() == expected.size());
    for (const auto& text : expected) CHECK(seen.count(text) == 1);
    for (auto* button : window.findChildren<QPushButton*>()) {
        if (!button->isVisible()) continue;
        if (button->height() < button->minimumSizeHint().height()) {
            qCritical() << "Clipped main-window button" << button->text()
                        << button->size() << button->minimumSizeHint();
            return false;
        }
    }
    qInfo() << "Main window geometry PASS" << window.size() << "Video Input" << input->size();
    return true;
}

static bool checkGui(QApplication& app, const QFont& base, qreal scale, const QString& captureDir)
{
    auto font = base;
    if (font.pointSizeF() > 0) font.setPointSizeF(font.pointSizeF() * scale);
    else font.setPixelSize(qMax(1, qRound(font.pixelSize() * scale)));
    app.setFont(font);
    MainWindow window;
    window.show();
    app.processEvents();
    for (const auto& requested : {QSize(960,720), QSize(960,700), QSize(1280,900)}) {
        window.resize(requested);
        app.processEvents();
        CHECK(checkButtons(window));
    }
    if (scale == 1.0) {
        window.resize(960,720);
        app.processEvents();
        CHECK(window.grab().save(QDir(captureDir).filePath("main-window.png")));
    }
    ConfigManager manager;
    SettingsDialog dialog(manager.loadConfig(), &manager, 0, &window);
    dialog.show();
    app.processEvents();
    auto* tabs = dialog.findChild<QTabWidget*>();
    CHECK(tabs);
    for (int i = 0; i < tabs->count(); ++i) {
        tabs->setCurrentIndex(i);
        app.processEvents();
        QStringList found;
        for (auto* button : dialog.findChildren<QPushButton*>()) {
            if (!button->isVisible() || button->text() != "INI file") continue;
            CHECK(button->height() >= button->minimumSizeHint().height());
            CHECK(dialog.rect().contains(QRect(button->mapTo(&dialog,QPoint()),button->size())));
            CHECK(button->menu());
            for(auto* action:button->menu()->actions())
                if(!action->isSeparator() && action->isEnabled()) found << action->text();
        }
        const QStringList expected{"Open INI","Reload INI","Import INI...","Export INI..."};
        CHECK(found==expected);
        if (scale == 1.0 && i == 0)
            CHECK(dialog.grab().save(QDir(captureDir).filePath("settings.png")));
        if (scale == 1.0 && tabs->tabText(i) == "CLI")
            CHECK(dialog.grab().save(QDir(captureDir).filePath("settings-cli.png")));
    }
    dialog.reject();
    window.hide();
    return true;
}

int main(int argc, char** argv)
{
    QTemporaryDir root;
    if (!root.isValid()) return 1;
    qputenv("ASE_SETTINGS_FILE", QDir(root.path()).filePath("settings.ini").toUtf8());
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");
    QApplication app(argc, argv);
    app.setApplicationName("AutoSlides Extractor");
    app.setOrganizationName("AutoSlidesExtractor");
    app.setStyle(QStyleFactory::create("Fusion"));
    UILanguage::install(app, "en");
    const QString captureDir = QDir::current().filePath("gui-check");
    if (!QDir().mkpath(captureDir)) return 1;
    if (!checkReviewFiles() || !checkVideoEditor(captureDir)) return 1;
    const auto base = app.font();
    for (const auto scale : {1.0, 1.25, 1.5})
        if (!checkGui(app,base,scale,captureDir)) return 1;
    app.setFont(base);
    if (!RussianGui::check(app, QDir(captureDir))) return 1;
    qInfo() << "Desktop GUI geometry PASS at 100%, 125%, 150% fonts; real widget captures:" << captureDir;
    return 0;
}
