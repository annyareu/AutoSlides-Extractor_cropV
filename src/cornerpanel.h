#pragma once
#include <algorithm>
#include <cstdlib>
#include <cstddef>

namespace ASEScreen {
// A suggestion only. No face model is available. Look for an inset touching
// two frame edges with two strong boundaries and a textured interior.
struct Panel { int x = 0, y = 0, width = 0, height = 0; };

// Zoom virtual-background layout zones (matching ase_smartcopy_v3.py).
// Reference coordinates are defined on a 480x270 canvas and scaled to (w, h).
enum class ZoomLayout {
    NoZoom,
    LargeLeft,
    LargeRight,
    SmallTopRight
};

inline Panel scaleRefBox(int x0, int y0, int x1, int y1, int w, int h) {
    if (w <= 0 || h <= 0 || x1 <= x0 || y1 <= y0) return {};
    const int sx0 = std::clamp((x0 * w) / 480, 0, w);
    const int sy0 = std::clamp((y0 * h) / 270, 0, h);
    const int sx1 = std::clamp((x1 * w) / 480, sx0, w);
    const int sy1 = std::clamp((y1 * h) / 270, sy0, h);
    return {sx0, sy0, sx1 - sx0, sy1 - sy0};
}

// Exclusion mask covering the speaker webcam region for a confirmed Zoom layout.
// Returns an empty Panel for NoZoom so faces inside embedded videos are never masked.
inline Panel zoomMask(ZoomLayout layout, int w, int h) {
    switch (layout) {
    case ZoomLayout::LargeLeft:     return scaleRefBox(0,   0, 330, 270, w, h);
    case ZoomLayout::LargeRight:    return scaleRefBox(225, 0, 480, 170, w, h);
    case ZoomLayout::SmallTopRight: return scaleRefBox(295, 0, 480,  95, w, h);
    case ZoomLayout::NoZoom:        return {};
    }
    return {};
}

// Probe box used for HSV virtual-background histogram correlation.
inline Panel zoomProbeBox(ZoomLayout layout, int w, int h) {
    switch (layout) {
    case ZoomLayout::LargeLeft:     return scaleRefBox(10,  10, 310, 160, w, h);
    case ZoomLayout::LargeRight:    return scaleRefBox(240, 10, 465, 105, w, h);
    case ZoomLayout::SmallTopRight: return scaleRefBox(310,  5, 475,  70, w, h);
    case ZoomLayout::NoZoom:        return {};
    }
    return {};
}

inline Panel cornerPanel(const unsigned char* gray, std::size_t stride, int w, int h) {
    if (!gray || w < 160 || h < 90 || stride < std::size_t(w)) return {};
    Panel best;
    int score = 0;
    for (bool right : {true,false}) for (bool bottom : {true,false}) {
        auto at = [&](int x, int y) {
            return int(gray[std::size_t(bottom ? h-1-y : y)*stride + (right ? w-1-x : x)]);
        };
        auto edge = [&](bool vertical, int d, int a, int b) {
            int sum = 0;
            for (int i = a; i < b; ++i) {
                auto p = [&](int depth){ return vertical ? at(depth,i) : at(i,depth); };
                const int step = std::abs(p(d-1)-p(d));
                const int span = std::abs(p(d-2)-p(d+1));
                sum += std::min(120, (step + span) / 2);
            }
            return sum / (b-a);
        };
        auto peak = [&](bool vertical, int lo, int hi, int length) {
            int pos = 0, maxValue = 15;
            for (int i = lo; i <= hi; ++i) {
                const int value = edge(vertical,i,0,length);
                if (value > maxValue) { maxValue = value; pos = i; }
            }
            return pos;
        };
        const int dx = peak(true,w/20,w/4,h/10);
        if (!dx) continue;
        const int dy = peak(false,h/10,h/2,w/20);
        if (!dy || dx*5 < dy*2 || dx > dy*2) continue;
        const int left = edge(true,dx,0,dy), top = edge(false,dy,0,dx);
        if (std::min(left,top) < 20 || left + top <= score ||
            edge(true,dx,dy,dy+h/12) > left/2 ||
            edge(false,dy,dx,dx+w/24) > top/2) continue;
        int texture = 0, count = 0;
        for (int y = 2; y < dy-2; y += 2) for (int x = 2; x < dx-2; x += 2) {
            const int d = std::abs(at(x+1,y)-at(x-1,y)) + std::abs(at(x,y+1)-at(x,y-1));
            texture += d >= 5 && d <= 80;
            ++count;
        }
        if (texture * 5 < count) continue;
        score = left + top;
        best = {right ? w-dx : 0, bottom ? h-dy : 0, dx, dy};
    }
    return best;
}
}
