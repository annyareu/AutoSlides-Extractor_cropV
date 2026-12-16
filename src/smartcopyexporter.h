#pragma once
#include "videoexporter.h"
struct ScreenCapture;
namespace SmartCopyExporter {
// Returns an empty string on success or the reason Smart Copy cannot proceed.
QString validateRetainedSlides(const TimelineData& timeline, const QString& slidesDir);
VideoExportResult exportFolder(const QString& slidesDir,const QString& outputPath,
    const VideoExportOptions& options,const VideoExporter::ProgressFn& progress,
    ScreenCapture* screen=nullptr);
}
