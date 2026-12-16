#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QDebug>

// Explicit file-based settings. Never fall back to the old registry.
namespace SettingsStore {
enum class Mode { Portable, Installed };

inline Mode directoryMode(const QString& executableDir, Mode defaultMode)
{
    const QDir dir(executableDir);
    // Installed marker wins if an old portable folder was installed over.
    if (QFileInfo::exists(dir.filePath("installed.mode"))) return Mode::Installed;
    if (QFileInfo::exists(dir.filePath("portable.mode"))) return Mode::Portable;
    return defaultMode;
}

inline QString chooseFile(const QString& portableDir, const QString& userDir, Mode mode)
{
    // Never switch configuration stores after a permission failure.
    if (mode == Mode::Portable)
        return QDir(portableDir).filePath("settings.ini");
    QDir().mkpath(userDir);
    return QDir(userDir).filePath("settings.ini");
}

inline Mode activeMode()
{
#ifdef Q_OS_WIN
    return directoryMode(QCoreApplication::applicationDirPath(), Mode::Portable);
#else
    return directoryMode(QCoreApplication::applicationDirPath(), Mode::Installed);
#endif
}

inline QString modeName()
{
    if (!qEnvironmentVariable("ASE_SETTINGS_FILE").isEmpty()) return "Explicit file";
    return activeMode() == Mode::Portable ? "Portable" : "Installed / user settings";
}

inline QString filePath()
{
    static const QString path = [] {
        const auto snapshot = qEnvironmentVariable("ASE_SETTINGS_FILE");
        if (!snapshot.isEmpty()) return QFileInfo(snapshot).absoluteFilePath();
        QString userDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        if (userDir.isEmpty())
            userDir = QDir::home().filePath(".config/AutoSlidesExtractor");
        return chooseFile(QCoreApplication::applicationDirPath(), userDir, activeMode());
    }();
    return path;
}

inline bool sync(QSettings& settings)
{
    settings.sync();
    if (settings.status() == QSettings::NoError)
        return true;
    qWarning() << "Cannot read/write settings:" << settings.fileName() << settings.status();
    return false;
}

inline QMap<QString, QVariant> values(QSettings& settings)
{
    QMap<QString, QVariant> result;
    for (const QString& key : settings.allKeys())
        result.insert(key, settings.value(key));
    return result;
}

// ConfigManager owns the ordinary settings and exclusions; independent export
// dialogs own export/* keys. Normalize scalar values across INI reloads.
inline QMap<QString, QString> editableValues(QSettings& settings)
{
    QMap<QString, QString> result;
    for (const auto& key : settings.allKeys())
        if (!key.startsWith("export/") && key != "ui/language")
            result.insert(key, settings.value(key).toString());
    return result;
}

inline bool unchanged(QSettings& settings, const QMap<QString, QString>& expected)
{
    return sync(settings) && editableValues(settings) == expected;
}

inline void setValues(QSettings& settings, const QMap<QString, QVariant>& entries)
{
    settings.clear();
    for (auto it = entries.cbegin(); it != entries.cend(); ++it)
        settings.setValue(it.key(), it.value());
}

// Read and validate before touching live settings. QSettings uses atomic INI
// writes. Preserve the previous values for best-effort rollback on I/O error.
inline bool importFile(QSettings& destination, const QString& path)
{
    if (!QFileInfo(path).isFile())
        return false;
    QSettings source(path, QSettings::IniFormat);
    if (!sync(source) || !source.contains(QStringLiteral("outputDirectory")))
        return false;
    if (source.contains(QStringLiteral("formatVersion")) &&
        source.value(QStringLiteral("formatVersion")).toInt() != 1)
        return false;
    auto incoming = values(source);
    if (!sync(destination))
        return false;
    const auto previous = values(destination);
    // Import processing options without switching the application language.
    incoming.remove("ui/language");
    if (previous.contains("ui/language"))
        incoming.insert("ui/language", previous.value("ui/language"));
    setValues(destination, incoming);
    if (sync(destination))
        return true;
    setValues(destination, previous);
    sync(destination);
    return false;
}
}
