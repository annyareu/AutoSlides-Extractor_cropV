#pragma once
#include "publishfile.h"
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QString>

// An exclusively created directory on the destination filesystem. No live
// QTemporaryFile handle survives the FFmpeg close/verify/publish sequence.
class VideoExportTarget {
public:
    explicit VideoExportTarget(const QString& requested)
        : requested_(QFileInfo(requested).absoluteFilePath()),
          staging_(QFileInfo(requested_).absolutePath() + QStringLiteral("/.ase-export-XXXXXX")) {}
    bool isValid() const { return staging_.isValid(); }
    QString errorString() const { return staging_.errorString(); }
    QString stagedPath() const { return staging_.filePath(QStringLiteral("result.mp4")); }
    bool publish(QString& actual, QString& error) {
        const auto from = ASEPublish::fs::u8path(QDir::toNativeSeparators(stagedPath()).toUtf8().constData());
        const auto to = ASEPublish::fs::u8path(QDir::toNativeSeparators(requested_).toUtf8().constData());
        const auto result = ASEPublish::publish(from, to);
        if (result.error) {
            error = QStringLiteral("Cannot publish verified MP4: %1 (system code %2)")
                        .arg(QString::fromLocal8Bit(result.error.message().c_str())).arg(result.error.value());
            return false;
        }
        actual = QDir::fromNativeSeparators(QString::fromUtf8(result.path.u8string().c_str()));
        return true;
    }
private:
    QString requested_;
    QTemporaryDir staging_;
};
