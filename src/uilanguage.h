#pragma once

#include <QCoreApplication>
#include <QString>

class QApplication;
class QWidget;

namespace UILanguage {
// Install before constructing any dialogs. Tests can pass "ru" / "en" without
// touching the preference in settings.ini.
void install(QApplication& app, QString language = {});
bool russian();
bool toggle();
void refresh(QWidget* mainWindow);

// Translate before substituting paths, numbers or other user data. The Qt
// fallback also keeps widgets usable in standalone tests without a translator.
inline QString text(const QString& source)
{
    return QCoreApplication::translate("AutoSlides", source.toUtf8().constData());
}

// For English status/error messages already formatted by shared backend code.
QString message(const QString& source);
}
