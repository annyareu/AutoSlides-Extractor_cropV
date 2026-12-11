#pragma once
#include "motionplan.h"
#include "analysisregions.h"
#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

namespace MotionMap {
inline QJsonObject identity(const QString& path, MotionPlan::Time duration) {
    QFileInfo f(path);
    return {{"path",f.canonicalFilePath()},{"size",f.size()},
            {"mtimeMs",f.lastModified().toMSecsSinceEpoch()},{"durationUs",qint64(duration)}};
}
inline QJsonObject regionObject(const AnalysisRegions& r) {
    QJsonArray in,ex;
    for(const auto& a:r.includes) in.append(AnalysisRegions::rectToJson(a));
    for(const auto& a:r.exclusions) ex.append(AnalysisRegions::rectToJson(a));
    return {{"version",2},{"referenceWidth",r.referenceSize.width()},
            {"referenceHeight",r.referenceSize.height()},{"includes",in},{"exclusions",ex}};
}
inline QString sidecar(const QString& source) {
    const QFileInfo f(source);
    return QDir(f.absolutePath()).filePath(f.completeBaseName()+".motion-intervals.json");
}
inline QString preferred(const QString& source,const QString& slidesDir) {
    if(!slidesDir.isEmpty()) {
        const auto p=QDir(slidesDir).filePath("motion-intervals.json");
        if(QFileInfo::exists(p)) return p;
    }
    return sidecar(source);
}
inline std::vector<MotionPlan::Range> load(const QString& path,const QJsonObject& id,
                                          QJsonObject* roi=nullptr,bool requireReviewed=true) {
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot open motion-intervals.json");
    QJsonParseError error;
    const auto doc=QJsonDocument::fromJson(f.readAll(),&error);
    const auto o=doc.object();
    if(error.error!=QJsonParseError::NoError || !doc.isObject() ||
       o.value("version").toInt()!=1 || o.value("source").toObject()!=id ||
       !o.value("intervals").isArray() || (requireReviewed && !o.value("reviewed").toBool()))
        throw std::runtime_error("Motion map is unreviewed, invalid, or belongs to a different source");
    std::vector<MotionPlan::Range> ranges;
    for(const auto& v:o.value("intervals").toArray()) {
        auto a=v.toObject();
        ranges.push_back({a.value("startUs").toInteger(-1),a.value("endUs").toInteger(-1)});
    }
    if(roi) *roi=o.value("analysisRegions").toObject();
    return MotionPlan::normalize(std::move(ranges),id.value("durationUs").toInteger(-1));
}
inline bool save(const QString& path,const QJsonObject& id,const QJsonObject& roi,
                 const std::vector<MotionPlan::Range>& ranges) {
    QJsonArray a;
    for(auto r:ranges) a.append(QJsonObject{{"startUs",qint64(r.start)},{"endUs",qint64(r.end)}});
    const QJsonObject o{{"version",1},{"source",id},{"analysisRegions",roi},{"reviewed",true},{"intervals",a}};
    QSaveFile f(path);
    const auto bytes=QJsonDocument(o).toJson();
    return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size() && f.commit();
}
}
