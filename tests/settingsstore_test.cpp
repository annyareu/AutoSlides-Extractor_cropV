#include "settingsstore.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>

#define CHECK(condition) do { if (!(condition)) { qCritical() << "Failed:" << #condition; return 1; } } while (false)

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir root;
    CHECK(root.isValid());
    QDir dir(root.path());
    CHECK(dir.mkdir("portable-a"));
    CHECK(dir.mkdir("portable-b"));
    using Mode = SettingsStore::Mode;
    const auto pa = dir.filePath("portable-a");
    const auto pb = dir.filePath("portable-b");
    const auto user = dir.filePath("user");
    const QString a = SettingsStore::chooseFile(pa, user, Mode::Portable);
    const QString b = SettingsStore::chooseFile(pb, user, Mode::Portable);
    CHECK(a != b);
    CHECK(a == dir.filePath("portable-a/settings.ini"));
    // A missing/unwritable portable location never chooses a user settings file.
    CHECK(SettingsStore::chooseFile(dir.filePath("missing"), user, Mode::Portable)
          == dir.filePath("missing/settings.ini"));
    CHECK(SettingsStore::chooseFile(pa, user, Mode::Installed) == dir.filePath("user/settings.ini"));
    { QFile marker(QDir(pa).filePath("portable.mode")); CHECK(marker.open(QIODevice::WriteOnly)); }
    CHECK(SettingsStore::directoryMode(pa, Mode::Installed) == Mode::Portable);
    { QFile marker(QDir(pa).filePath("installed.mode")); CHECK(marker.open(QIODevice::WriteOnly)); }
    CHECK(SettingsStore::directoryMode(pa, Mode::Portable) == Mode::Installed);
    {
        QSettings settings(a, QSettings::IniFormat);
        settings.setValue("formatVersion", 1);
        settings.setValue("outputDirectory", QString::fromUtf8("C:/\xD0\xA2\xD0\xB5\xD1\x81\xD1\x82"));
        settings.setValue("export/video/audioMode", "copy");
        settings.setValue("export/video/crf", 23);
        settings.setValue("exclusionListSize", 0);
        CHECK(SettingsStore::sync(settings));
    }
    QSettings second(b, QSettings::IniFormat);
    CHECK(!second.contains("outputDirectory"));
    second.setValue("outputDirectory", "D:/old");
    second.setValue("obsolete", true);
    CHECK(SettingsStore::sync(second));
    CHECK(SettingsStore::importFile(second, a));
    CHECK(!second.contains("obsolete"));
    CHECK(second.value("export/video/audioMode").toString() == "copy");
    CHECK(second.value("export/video/crf").toInt() == 23);
    CHECK(second.value("exclusionListSize").toInt() == 0);
    QSettings first(a, QSettings::IniFormat);
    CHECK(first.value("outputDirectory") == second.value("outputDirectory"));
    const QString invalid = dir.filePath("invalid.ini");
    { QSettings bad(invalid, QSettings::IniFormat); bad.setValue("unrelated", 1); CHECK(SettingsStore::sync(bad)); }
    CHECK(!SettingsStore::importFile(second, invalid));
    CHECK(second.value("export/video/audioMode").toString() == "copy");
    const auto snapshot = SettingsStore::editableValues(second);
    { QSettings manual(b, QSettings::IniFormat);
      manual.setValue("export/video/crf", 27);
      CHECK(SettingsStore::sync(manual)); }
    CHECK(SettingsStore::unchanged(second, snapshot)); // separate export settings
    { QSettings manual(b, QSettings::IniFormat);
      manual.setValue("outputDirectory", "D:/manual change");
      CHECK(SettingsStore::sync(manual)); }
    CHECK(!SettingsStore::unchanged(second, snapshot)); // stale writer must refuse
    CHECK(second.value("outputDirectory").toString() == "D:/manual change");
    CHECK(SettingsStore::unchanged(second, SettingsStore::editableValues(second)));
    second.clear();
    CHECK(SettingsStore::sync(second));
    CHECK(!second.contains("export/video/crf"));
    CHECK(first.value("export/video/crf").toInt() == 23);
    return 0;
}
