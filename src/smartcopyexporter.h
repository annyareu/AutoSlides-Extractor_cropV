#pragma once
#include "videoexporter.h"
namespace SmartCopyExporter {
// Returns an empty string on success or the reason Smart Copy cannot proceed.
QString validateRetainedSlides(const TimelineData& timeline, const QString& slidesDir);
VideoExportResult exportFolder(const QString& slidesDir,const QString& outputPath,
    const VideoExportOptions& options,const VideoExporter::ProgressFn& progress);
}
