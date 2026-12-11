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
    const QString a = SettingsStore::chooseFile(dir.filePath("portable-a"), dir.filePath("user"));
    const QString b = SettingsStore::chooseFile(dir.filePath("portable-b"), dir.filePath("user"));
    CHECK(a != b);
    CHECK(a == dir.filePath("portable-a/settings.ini"));
    CHECK(SettingsStore::chooseFile(dir.filePath("missing"), dir.filePath("user"))
          == dir.filePath("user/settings.ini"));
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
    second.clear();
    CHECK(SettingsStore::sync(second));
    CHECK(!second.contains("export/video/crf"));
    CHECK(first.value("export/video/crf").toInt() == 23);
    return 0;
}
