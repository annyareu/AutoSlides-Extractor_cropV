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
inline QString chooseFile(const QString& portableDir, const QString& userDir)
{
    if (!portableDir.isEmpty()) {
        const QString path = QDir(portableDir).filePath(QStringLiteral("settings.ini"));
        // Respect an existing local file even if its permissions have changed.
        if (QFileInfo::exists(path))
            return path;
        QTemporaryFile probe(QDir(portableDir).filePath(QStringLiteral(".settings-write-XXXXXX")));
        if (probe.open())
            return path;
    }
    QDir().mkpath(userDir);
    return QDir(userDir).filePath(QStringLiteral("settings.ini"));
}

inline QString filePath()
{
    static const QString path = [] {
        const auto snapshot=qEnvironmentVariable("ASE_SETTINGS_FILE");
        if(!snapshot.isEmpty()&&QFileInfo(snapshot).isFile())return QFileInfo(snapshot).absoluteFilePath();
        QString portableDir;
#ifdef Q_OS_WIN
        portableDir = QCoreApplication::applicationDirPath();
#endif
        QString userDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        if (userDir.isEmpty())
            userDir = QDir::home().filePath(QStringLiteral(".config/AutoSlidesExtractor"));
        return chooseFile(portableDir, userDir);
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
    const auto incoming = values(source);
    if (!sync(destination))
        return false;
    const auto previous = values(destination);
    setValues(destination, incoming);
    if (sync(destination))
        return true;
    setValues(destination, previous);
    sync(destination);
    return false;
}
}
