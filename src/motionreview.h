#pragma once

#include "analysisregions.h"

class QWidget;

bool runMotionReview(QWidget* parent, const QString& source, const AnalysisRegions& regions,
                     const QString& suggestedMap, const QString& fallbackMap = {},
                     const QString& captureReport = {});
