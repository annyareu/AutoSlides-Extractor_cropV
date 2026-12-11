#pragma once
#include "videoexporter.h"
namespace SmartCopyExporter {
VideoExportResult exportFolder(const QString& slidesDir,const QString& outputPath,
    const VideoExportOptions& options,const VideoExporter::ProgressFn& progress);
}
