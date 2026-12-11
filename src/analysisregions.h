#ifndef ANALYSISREGIONS_H
#define ANALYSISREGIONS_H

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRect>
#include <QSaveFile>
#include <QSize>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <opencv2/opencv.hpp>
#include "ssimcalculator.h"

// Coordinates are full-frame pixels in referenceSize, independent of preview
// zoom. Empty includes mean the whole frame. Includes are unioned, then all
// exclusions are subtracted; overlaps are never counted twice.
struct AnalysisRegions {
    QSize referenceSize;
    QVector<QRect> includes;
    QVector<QRect> exclusions;

    bool active() const { return !includes.isEmpty() || !exclusions.isEmpty(); }
    QRect fullRect() const { return QRect(QPoint(0, 0), referenceSize); }

    bool valid() const {
        if (!active()) return true;
        if (referenceSize.width() <= 0 || referenceSize.height() <= 0) return false;
        const QRect full = fullRect();
        for (const QRect& r : includes)
            if (!r.isValid() || !full.contains(r)) return false;
        for (const QRect& r : exclusions)
            if (!r.isValid() || !full.contains(r)) return false;

        // Rectangle subtraction uses QtCore only (the headless helper does
        // not link QtGui). No full-size pixel mask needed just to validate.
        QVector<QRect> usable = includes.isEmpty() ? QVector<QRect>{full} : includes;
        for (const QRect& excluded : exclusions) {
            QVector<QRect> next;
            for (const QRect& r : usable) {
                const QRect intersection = r.intersected(excluded);
                if (intersection.isEmpty()) {
                    next.append(r);
                    continue;
                }
                const QRect parts[] = {
                    QRect(r.x(), r.y(), r.width(), intersection.y() - r.y()),
                    QRect(r.x(), intersection.bottom() + 1, r.width(), r.bottom() - intersection.bottom()),
                    QRect(r.x(), intersection.y(), intersection.x() - r.x(), intersection.height()),
                    QRect(intersection.right() + 1, intersection.y(), r.right() - intersection.right(), intersection.height())
                };
                for (const QRect& part : parts)
                    if (part.isValid()) next.append(part);
            }
            usable.swap(next);
            if (usable.isEmpty()) return false;
        }
        return !usable.isEmpty();
    }

    bool matchesAspect(const QSize& size) const {
        if (!active()) return true;
        if (size.isEmpty() || referenceSize.isEmpty()) return false;
        const double a = double(size.width()) / size.height();
        const double b = double(referenceSize.width()) / referenceSize.height();
        return std::abs(a / b - 1.0) <= 0.005;
    }

    QRect scaledRect(const QRect& rect, const QSize& target) const {
        if (rect.isNull() || referenceSize.isEmpty() || target.isEmpty()) return {};
        const double sx = double(target.width()) / referenceSize.width();
        const double sy = double(target.height()) / referenceSize.height();
        const int x0 = int(std::floor(rect.x() * sx));
        const int y0 = int(std::floor(rect.y() * sy));
        const int x1 = int(std::ceil((rect.x() + rect.width()) * sx));
        const int y1 = int(std::ceil((rect.y() + rect.height()) * sy));
        return QRect(x0, y0, x1 - x0, y1 - y0)
            .intersected(QRect(QPoint(0, 0), target));
    }

    // Convert a selection made on a full-frame screenshot to actual video
    // coordinates once, before extraction and writing the result metadata.
    AnalysisRegions toFrameSize(const QSize& target) const {
        if (!active()) return {};
        if (!valid() || !matchesAspect(target))
            throw std::runtime_error("Analysis areas do not match the video frame aspect ratio");
        AnalysisRegions mapped;
        mapped.referenceSize = target;
        for (const QRect& r : includes) mapped.includes.append(scaledRect(r, target));
        for (const QRect& r : exclusions) mapped.exclusions.append(scaledRect(r, target));
        if (!mapped.valid()) throw std::runtime_error("No analysis pixels remain at the video resolution");
        return mapped;
    }

    QRect effectiveBounds(const QSize& size) const {
        if (!valid() || referenceSize != size) {
            throw std::runtime_error("Analysis area is invalid or does not match the full frame dimensions");
        }
        if (includes.isEmpty()) return QRect(QPoint(0, 0), size);
        QRect bounds;
        for (const QRect& r : includes) bounds = bounds.united(scaledRect(r, size));
        return bounds;
    }

    // Create a local union-minus-exclusions mask in bounding-box coordinates.
    cv::Mat inclusionMask(const QSize& size, const QRect& bounds) const {
        cv::Mat mask(bounds.height(), bounds.width(), CV_8UC1,
                     cv::Scalar(includes.isEmpty() ? 255 : 0));
        for (const QRect& r : includes) {
            const QRect local = scaledRect(r, size).intersected(bounds).translated(-bounds.topLeft());
            if (local.isValid())
                mask(cv::Rect(local.x(), local.y(), local.width(), local.height())).setTo(255);
        }
        for (const QRect& r : exclusions) {
            const QRect local = scaledRect(r, size).intersected(bounds).translated(-bounds.topLeft());
            if (local.isValid()) {
                mask(cv::Rect(local.x(), local.y(), local.width(), local.height())).setTo(0);
            }
        }
        if (cv::countNonZero(mask) == 0) {
            throw std::runtime_error("Excluded areas cover the entire analysis area");
        }
        return mask;
    }

    // Temporary 2D image for pHash/ML. Never modifies the original frame.
    // Exclusions become a constant so motion there has no influence.
    cv::Mat comparisonImage(const cv::Mat& source) const {
        if (!active() || source.empty()) return source;
        const QSize size(source.cols, source.rows);
        const QRect bounds = effectiveBounds(size);
        const cv::Mat cropped = source(cv::Rect(bounds.x(), bounds.y(), bounds.width(), bounds.height()));
        if (exclusions.isEmpty() && includes.size() <= 1) return cropped;
        cv::Mat result = cropped.clone();
        const cv::Mat mask = inclusionMask(size, bounds);
        result.setTo(cv::Scalar::all(0), mask == 0);
        return result;
    }

    // Global SSIM only uses sums of corresponding pixels, not spatial
    // neighbourhoods. Pack the valid pixels into a row to exclude them from
    // BOTH the statistics and sample count. Mask before resize so excluded
    // pixels cannot bleed into kept pixels during interpolation.
    cv::Mat prepareSSIM(const cv::Mat& source, bool downsample, int width, int height) const {
        if (!active() || source.empty())
            return SSIMCalculator::prepareForSSIM(source, downsample, width, height);
        if (exclusions.isEmpty() && includes.size() <= 1) {
            cv::Mat gray = SSIMCalculator::prepareForSSIM(comparisonImage(source), downsample, width, height);
            if (gray.total() < 16) throw std::runtime_error("Analysis area is too small at the selected resolution");
            return gray;
        }
        const QSize size(source.cols, source.rows);
        const QRect bounds = effectiveBounds(size);
        cv::Mat mask = inclusionMask(size, bounds);
        cv::Mat masked = source(cv::Rect(bounds.x(), bounds.y(), bounds.width(), bounds.height())).clone();
        masked.setTo(cv::Scalar::all(0), mask == 0);
        cv::Mat gray = SSIMCalculator::prepareForSSIM(masked, downsample, width, height);
        if (gray.empty()) throw std::runtime_error("Cannot prepare analysis frame");
        if (mask.size() != gray.size()) {
            cv::Mat floatMask, reduced;
            mask.convertTo(floatMask, CV_32F, 1.0 / 255.0);
            cv::resize(floatMask, reduced, gray.size(), 0, 0, cv::INTER_AREA);
            cv::compare(reduced, 0.99999, mask, cv::CMP_GE);
        }
        const int count = cv::countNonZero(mask);
        if (count < 16) throw std::runtime_error("Analysis area is too small at the selected resolution");
        cv::Mat packed(1, count, CV_8UC1);
        auto* dst = packed.ptr<uchar>();
        for (int y = 0; y < gray.rows; ++y) {
            const auto* pixels = gray.ptr<uchar>(y);
            const auto* keep = mask.ptr<uchar>(y);
            for (int x = 0; x < gray.cols; ++x)
                if (keep[x]) *dst++ = pixels[x];
        }
        return packed;
    }

    static QJsonArray rectToJson(const QRect& r) {
        return QJsonArray{r.x(), r.y(), r.width(), r.height()};
    }
    static bool rectFromJson(const QJsonValue& value, QRect& result) {
        if (!value.isArray()) return false;
        const auto a = value.toArray();
        if (a.size() != 4) return false;
        for (const auto& v : a) if (!v.isDouble() || v.toDouble() != double(v.toInt())) return false;
        const int x = a[0].toInt(), y = a[1].toInt(), w = a[2].toInt(), h = a[3].toInt();
        if (x < 0 || y < 0 || w <= 0 || h <= 0 ||
            x > std::numeric_limits<int>::max() - w ||
            y > std::numeric_limits<int>::max() - h) return false;
        result = QRect(x, y, w, h);
        return result.isValid();
    }
    static QString metadataPath(const QString& dir) {
        return QDir(dir).filePath("analysis-regions.json");
    }
    bool save(const QString& dir) const {
        if (!valid()) return false;
        QJsonObject data;
        data["version"] = 2;
        data["referenceWidth"] = referenceSize.width();
        data["referenceHeight"] = referenceSize.height();
        QJsonArray included;
        for (const QRect& r : includes) included.append(rectToJson(r));
        data["includes"] = included;
        QJsonArray array;
        for (const QRect& r : exclusions) array.append(rectToJson(r));
        data["exclusions"] = array;
        QSaveFile file(metadataPath(dir));
        if (!file.open(QIODevice::WriteOnly)) return false;
        const QByteArray bytes = QJsonDocument(data).toJson();
        if (file.write(bytes) != bytes.size()) return false;
        return file.commit();
    }
    static bool load(const QString& dir, AnalysisRegions& result) {
        const QString path = metadataPath(dir);
        if (!QFile::exists(path)) { result = {}; return true; } // legacy output
        return loadFile(path, result);
    }
    // Explicit input files must exist; a typo must never disable the mask.
    static bool loadFile(const QString& path, AnalysisRegions& result) {
        result = {};
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return false;
        QJsonParseError err;
        const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;
        const auto obj = doc.object();
        const int version = obj.value("version").toInt();
        if ((version != 1 && version != 2) || !obj.value("exclusions").isArray()) return false;
        AnalysisRegions regions;
        regions.referenceSize = QSize(obj.value("referenceWidth").toInt(), obj.value("referenceHeight").toInt());
        if (version == 1 && obj.contains("include")) {
            QRect r;
            if (!rectFromJson(obj.value("include"), r)) return false;
            regions.includes.append(r);
        }
        if (version == 2) {
            if (!obj.value("includes").isArray()) return false;
            for (const auto& value : obj.value("includes").toArray()) {
                QRect r;
                if (!rectFromJson(value, r)) return false;
                regions.includes.append(r);
            }
        }
        for (const auto& value : obj.value("exclusions").toArray()) {
            QRect r;
            if (!rectFromJson(value, r)) return false;
            regions.exclusions.append(r);
        }
        if (!regions.valid()) return false;
        result = regions;
        return true;
    }
};

#endif
