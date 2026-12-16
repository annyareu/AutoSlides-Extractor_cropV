#pragma once

#include "motionplan.h"
#include "editsegments.h"
#include "analysisregions.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

namespace MotionMap {
enum class CutMode { Exclude, KeepOnly };

struct Freeze {
    MotionPlan::Range range;
    QRect rect;
};

struct Review {
    std::vector<MotionPlan::Range> motion;
    std::vector<MotionPlan::Range> output;
    CutMode cutMode = CutMode::Exclude;
    std::vector<MotionPlan::Time> editMarkers; // neutral split points; no effect on export
    bool automatic = true;
    bool freezeEnabled = false;
    std::vector<Freeze> freezes;
    QSize frameSize;
};

inline QJsonObject identity(const QString& path, MotionPlan::Time duration) {
    QFileInfo f(path);
    return {{"path", f.canonicalFilePath()}, {"size", f.size()},
            {"mtimeMs", f.lastModified().toMSecsSinceEpoch()}, {"durationUs", qint64(duration)}};
}

inline QJsonObject regionObject(const AnalysisRegions& regions) {
    QJsonArray includes, exclusions;
    for (const auto& rect : regions.includes) includes.append(AnalysisRegions::rectToJson(rect));
    for (const auto& rect : regions.exclusions) exclusions.append(AnalysisRegions::rectToJson(rect));
    return {{"version", 2}, {"referenceWidth", regions.referenceSize.width()},
            {"referenceHeight", regions.referenceSize.height()},
            {"includes", includes}, {"exclusions", exclusions}};
}

inline QString sidecar(const QString& source) {
    const QFileInfo f(source);
    return QDir(f.absolutePath()).filePath(f.completeBaseName() + ".motion-intervals.json");
}

inline QString reviewPath(const QString& motionPath) {
    if (motionPath.isEmpty() || motionPath.endsWith("video-review.json")) return motionPath;
    const QString suffix = "motion-intervals.json";
    if (motionPath.endsWith(suffix))
        return motionPath.first(motionPath.size() - suffix.size()) + "video-review.json";
    return motionPath + ".video-review.json";
}

inline QString preferred(const QString& source, const QString& slidesDir) {
    if (!slidesDir.isEmpty()) {
        const auto motion = QDir(slidesDir).filePath("motion-intervals.json");
        if (QFileInfo::exists(motion)) return motion;
    }
    return sidecar(source);
}

inline QString preferredReview(const QString& source, const QString& slidesDir) {
    const auto sourceMotion = sidecar(source);
    const auto sourceReview = reviewPath(sourceMotion);
    if (QFileInfo::exists(sourceReview)) return sourceReview;
    if (!slidesDir.isEmpty()) {
        const auto motion = QDir(slidesDir).filePath("motion-intervals.json");
        if (QFileInfo::exists(reviewPath(motion))) return reviewPath(motion);
        if (QFileInfo::exists(motion)) return motion;
    }
    return sourceMotion;
}

inline std::vector<MotionPlan::Range> keptRanges(const Review& review, MotionPlan::Time duration) {
    auto output = MotionPlan::normalize(review.output, duration);
    if (review.cutMode == CutMode::KeepOnly) return output;
    std::vector<MotionPlan::Range> kept;
    MotionPlan::Time cursor = 0;
    for (auto range : output) {
        if (cursor < range.start) kept.push_back({cursor, range.start});
        cursor = range.end;
    }
    if (cursor < duration) kept.push_back({cursor, duration});
    return kept;
}

namespace Detail {
inline MotionPlan::Range decodeRange(const QJsonObject& value) {
    return {value.value("startUs").toInteger(-1), value.value("endUs").toInteger(-1)};
}

inline QJsonObject encodeRange(MotionPlan::Range range) {
    return {{"startUs", qint64(range.start)}, {"endUs", qint64(range.end)}};
}

inline std::vector<MotionPlan::Range> decodeRanges(const QJsonValue& value, MotionPlan::Time duration) {
    if (!value.isArray()) throw std::runtime_error("Missing or invalid timeline");
    std::vector<MotionPlan::Range> ranges;
    for (const auto& entry : value.toArray()) ranges.push_back(decodeRange(entry.toObject()));
    return MotionPlan::normalize(std::move(ranges), duration);
}

inline QJsonArray encodeRanges(const std::vector<MotionPlan::Range>& ranges) {
    QJsonArray values;
    for (auto range : ranges) values.append(encodeRange(range));
    return values;
}

inline void validateFreeze(const Freeze& freeze, QSize frameSize, MotionPlan::Time duration) {
    if (freeze.range.start < 0 || freeze.range.end <= freeze.range.start ||
        freeze.range.end > duration || !freeze.rect.isValid() ||
        !QRect(QPoint(), frameSize).contains(freeze.rect))
        throw std::runtime_error("Invalid freeze region or time range");
}

inline Review read(const QString& path, const QJsonObject& id, QJsonObject* roi, bool requireReviewed) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot open saved video review");
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    const auto data = document.object();
    const int version = data.value("version").toInt();
    if (error.error != QJsonParseError::NoError || !document.isObject() ||
        (version != 1 && version != 2) ||
        (path.endsWith("video-review.json") && version != 2) ||
        data.value("source").toObject() != id ||
        (requireReviewed && !data.value("reviewed").toBool()))
        throw std::runtime_error("The saved review is invalid, unreviewed, or belongs to a different source");

    const auto duration = id.value("durationUs").toInteger(-1);
    Review review;
    review.automatic = false;
    review.motion = decodeRanges(data.value("intervals"), duration);
    if (version == 2) {
        const auto mode = data.value("cutMode").toString();
        if ((mode != "exclude" && mode != "keep") || !data.value("automatic").isBool() ||
            !data.value("freezeEnabled").isBool() ||
            !data.value("freezes").isArray() || !data.value("analysisRegions").isObject())
            throw std::runtime_error("Invalid video review settings");
        review.cutMode = mode == "keep" ? CutMode::KeepOnly : CutMode::Exclude;
        review.automatic = data.value("automatic").toBool();
        review.output = decodeRanges(data.value("output"), duration);
        // Optional field: compatible with reviews created before independent markers.
        for (const auto& value : data.value("editMarkers").toArray())
            EditSegments::add(review.editMarkers, value.toInteger(-1), duration);
        if (keptRanges(review, duration).empty()) throw std::runtime_error("The review keeps no video");
        review.frameSize = QSize(data.value("frameWidth").toInt(), data.value("frameHeight").toInt());
        if (review.frameSize.isEmpty()) throw std::runtime_error("Invalid review frame dimensions");
        review.freezeEnabled = data.value("freezeEnabled").toBool();
        for (const auto& value : data.value("freezes").toArray()) {
            const auto entry = value.toObject();
            Freeze freeze{decodeRange(entry), {}};
            if (!AnalysisRegions::rectFromJson(entry.value("rect"), freeze.rect))
                throw std::runtime_error("Invalid freeze region");
            validateFreeze(freeze, review.frameSize, duration);
            review.freezes.push_back(freeze);
        }
    }
    if (roi) *roi = data.value("analysisRegions").toObject();
    return review;
}

inline bool write(const QString& path, const QJsonObject& data) {
    QSaveFile file(path);
    const auto bytes = QJsonDocument(data).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
}

inline QJsonArray activeMasks(const Review& review) {
    QJsonArray masks;
    if (review.freezeEnabled) for (const auto& freeze:review.freezes) {
        auto item=Detail::encodeRange(freeze.range);
        item["rect"]=AnalysisRegions::rectToJson(freeze.rect);
        masks.append(item);
    }
    return masks;
}

inline Review loadReview(const QString& motionPath, const QJsonObject& id,
                         QJsonObject* roi = nullptr, bool requireReviewed = true) {
    const auto review = reviewPath(motionPath);
    return Detail::read(QFileInfo::exists(review) ? review : motionPath, id, roi, requireReviewed);
}

// Opening a version 1 file explicitly still reads that file, even if a newer
// review exists beside it. Discovery goes through preferredReview() or loadReview().
inline std::vector<MotionPlan::Range> load(const QString& path, const QJsonObject& id,
                                          QJsonObject* roi = nullptr, bool requireReviewed = true) {
    return Detail::read(path, id, roi, requireReviewed).motion;
}

inline bool saveReview(const QString& motionPath, const QJsonObject& id, const QJsonObject& roi,
                       const Review& review) {
    if (motionPath.isEmpty() || review.frameSize.isEmpty()) return false;
    const auto duration = id.value("durationUs").toInteger(-1);
    try {
        if (keptRanges(review, duration).empty()) return false;
        QJsonArray freezes;
        for (const auto& freeze : review.freezes) {
            Detail::validateFreeze(freeze, review.frameSize, duration);
            auto value = Detail::encodeRange(freeze.range);
            value["rect"] = AnalysisRegions::rectToJson(freeze.rect);
            freezes.append(value);
        }
        QJsonArray editMarkers;
        for (const auto t : review.editMarkers)
            if (t > 0 && t < duration) editMarkers.append(qint64(t));
        const QJsonObject data{
            {"version", 2}, {"source", id}, {"analysisRegions", roi}, {"reviewed", true},
            {"intervals", Detail::encodeRanges(MotionPlan::normalize(review.motion, duration))},
            {"output", Detail::encodeRanges(MotionPlan::normalize(review.output, duration))},
            {"editMarkers", editMarkers},
            {"cutMode", review.cutMode == CutMode::KeepOnly ? "keep" : "exclude"},
            {"automatic", review.automatic},
            {"frameWidth", review.frameSize.width()}, {"frameHeight", review.frameSize.height()},
            {"freezeEnabled", review.freezeEnabled}, {"freezes", freezes}};
        return Detail::write(reviewPath(motionPath), data);
    } catch (const std::exception&) {
        return false;
    }
}

inline bool save(const QString& path, const QJsonObject& id, const QJsonObject& roi,
                 const std::vector<MotionPlan::Range>& ranges) {
    return Detail::write(path, {{"version", 1}, {"source", id}, {"analysisRegions", roi},
                                {"reviewed", true}, {"intervals", Detail::encodeRanges(ranges)}});
}
}
