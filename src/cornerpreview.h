#pragma once
#include "cornerpanel.h"
#include <QImage>

namespace ASEScreen {
inline QRect suggestCamera(const QImage& image) {
    const auto gray = image.convertToFormat(QImage::Format_Grayscale8);
    const auto panel = cornerPanel(gray.constBits(), gray.bytesPerLine(), gray.width(), gray.height());
    return {panel.x, panel.y, panel.width, panel.height};
}
}
