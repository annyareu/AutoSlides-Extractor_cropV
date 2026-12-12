#pragma once
#include <QStringList>
#include <QString>
#include <QJsonObject>
class QWidget;
struct AnalysisRegions;
namespace ASEScenario {
QList<QJsonObject> profiles();
QString validate(const QJsonObject& scenario,bool allowExternal=false);
int runCli(const QStringList& arguments);
void dialog(QWidget* parent,const QString& video,const QString& output,const AnalysisRegions& regions);
}
