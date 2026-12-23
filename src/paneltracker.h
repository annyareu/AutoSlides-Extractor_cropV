#pragma once
#include "cornerpanel.h"
#include "motionplan.h"
#include <array>
#include <cmath>

// Only downweight a small, repeatedly observed inset for event detection.
// Never modify the pixels used for encoding. Larger layouts, uncertain
// boundaries and any explicit user ROI are handled by the normal detector.
namespace ASEScreen {

// Pure C++17 24x24 Hue-Saturation histogram matching ase_smartcopy_v3.py
// (OpenCV HSV range H in [0..180), S in [0..256), NORM_MINMAX, HISTCMP_CORREL).
class HsvBackgroundHist {
public:
    static constexpr int kBins = 24;
    static constexpr std::size_t kSize = kBins * kBins;
    using Hist = std::array<float, kSize>;

    static Hist compute(const unsigned char* bgr, std::size_t stride, int w, int h, const Panel& box) {
        Hist hist{};
        if (!bgr || w <= 0 || h <= 0 || stride < std::size_t(w) * 3) return hist;
        const int x0 = std::clamp(box.x, 0, w);
        const int y0 = std::clamp(box.y, 0, h);
        const int x1 = std::clamp(box.x + box.width, x0, w);
        const int y1 = std::clamp(box.y + box.height, y0, h);
        if (x1 <= x0 || y1 <= y0) return hist;

        float maxVal = 0.0f;
        for (int y = y0; y < y1; ++y) {
            const unsigned char* row = bgr + std::size_t(y) * stride;
            for (int x = x0; x < x1; ++x) {
                const int b = row[x * 3 + 0];
                const int g = row[x * 3 + 1];
                const int r = row[x * 3 + 2];
                const int mx = std::max({r, g, b});
                const int mn = std::min({r, g, b});
                const int diff = mx - mn;

                // OpenCV BGR->HSV convention: H in [0, 179], S in [0, 255]
                float hueDeg = 0.0f;
                if (diff > 0) {
                    if (mx == r)      hueDeg = 60.0f * float(g - b) / float(diff);
                    else if (mx == g) hueDeg = 120.0f + 60.0f * float(b - r) / float(diff);
                    else              hueDeg = 240.0f + 60.0f * float(r - g) / float(diff);
                    if (hueDeg < 0.0f) hueDeg += 360.0f;
                }
                const int hCv = std::clamp(int(std::lround(hueDeg * 0.5f)), 0, 179);
                const int sCv = mx > 0 ? std::clamp(int(std::lround(255.0f * float(diff) / float(mx))), 0, 255) : 0;

                const int hBin = std::clamp((hCv * kBins) / 180, 0, kBins - 1);
                const int sBin = std::clamp((sCv * kBins) / 256, 0, kBins - 1);
                const float next = ++hist[std::size_t(hBin) * kBins + sBin];
                if (next > maxVal) maxVal = next;
            }
        }
        if (maxVal > 0.0f) {
            const float inv = 1.0f / maxVal;
            for (float& v : hist) v *= inv;
        }
        return hist;
    }

    static double correlate(const Hist& a, const Hist& b) {
        double meanA = 0.0, meanB = 0.0;
        for (std::size_t i = 0; i < kSize; ++i) {
            meanA += a[i];
            meanB += b[i];
        }
        meanA /= double(kSize);
        meanB /= double(kSize);

        double num = 0.0, denA = 0.0, denB = 0.0;
        for (std::size_t i = 0; i < kSize; ++i) {
            const double da = a[i] - meanA;
            const double db = b[i] - meanB;
            num += da * db;
            denA += da * da;
            denB += db * db;
        }
        const double denom = std::sqrt(denA * denB);
        return denom > 1e-12 ? num / denom : 0.0;
    }

    bool hasSeed() const { return seeded_; }

    void seed(const unsigned char* bgr, std::size_t stride, int w, int h, const Panel& box) {
        ref_ = compute(bgr, stride, w, h, box);
        seeded_ = false;
        for (float v : ref_) {
            if (v > 0.0f) { seeded_ = true; break; }
        }
    }

    void seedFromFaceCenter(const unsigned char* bgr, std::size_t stride, int w, int h, double faceCenterX) {
        const Panel box = faceCenterX < double(w) * 0.50
            ? scaleRefBox(10, 10, 310, 160, w, h)
            : scaleRefBox(250, 10, 460, 95, w, h);
        seed(bgr, stride, w, h, box);
    }

    ZoomLayout classify(const unsigned char* bgr, std::size_t stride, int w, int h) const {
        if (!seeded_) return ZoomLayout::NoZoom;
        const double cL  = correlate(ref_, compute(bgr, stride, w, h, zoomProbeBox(ZoomLayout::LargeLeft, w, h)));
        const double cR  = correlate(ref_, compute(bgr, stride, w, h, zoomProbeBox(ZoomLayout::LargeRight, w, h)));
        const double cTR = correlate(ref_, compute(bgr, stride, w, h, zoomProbeBox(ZoomLayout::SmallTopRight, w, h)));
        if (cL >= 0.72 && cL >= cR) return ZoomLayout::LargeLeft;
        if (cR >= 0.85 && cR > cTR + 0.04) return ZoomLayout::LargeRight;
        if (cTR >= 0.72) return ZoomLayout::SmallTopRight;
        return ZoomLayout::NoZoom;
    }

private:
    Hist ref_{};
    bool seeded_ = false;
};

// 0.8s (800000 us, ~24 frames at 30 fps) temporal hysteresis matching ase_smartcopy_v3.py.
// Snaps immediately on a black right region or a hard cut (lpFullRightPct >= 8.0%).
class ZoomHysteresis {
public:
    static constexpr MotionPlan::Time kDefaultHysteresisUs = 800000;
    static constexpr double kHardCutPct = 8.0;

    explicit ZoomHysteresis(MotionPlan::Time hysteresisUs = kDefaultHysteresisUs)
        : hysteresisUs_(hysteresisUs) {}

    void reset(ZoomLayout initial = ZoomLayout::NoZoom) {
        initialized_ = false;
        current_ = initial;
        candidate_ = initial;
        candidateSince_ = 0;
    }

    ZoomLayout current() const { return current_; }

    ZoomLayout update(ZoomLayout raw, bool isBlackRight, double lpFullRightPct, MotionPlan::Time t) {
        if (!initialized_) {
            initialized_ = true;
            current_ = raw;
            candidate_ = raw;
            candidateSince_ = t;
            return current_;
        }
        if (raw == current_) {
            candidate_ = current_;
            candidateSince_ = t;
            return current_;
        }
        if ((raw == ZoomLayout::NoZoom && isBlackRight) || lpFullRightPct >= kHardCutPct) {
            current_ = raw;
            candidate_ = raw;
            candidateSince_ = t;
            return current_;
        }
        if (raw != candidate_) {
            candidate_ = raw;
            candidateSince_ = t;
        } else if (t - candidateSince_ >= hysteresisUs_) {
            current_ = candidate_;
            candidateSince_ = t;
        }
        return current_;
    }

private:
    MotionPlan::Time hysteresisUs_;
    bool initialized_ = false;
    ZoomLayout current_ = ZoomLayout::NoZoom;
    ZoomLayout candidate_ = ZoomLayout::NoZoom;
    MotionPlan::Time candidateSince_ = 0;
};

class PanelTracker {
    Panel previous_;
    MotionPlan::Time since_=0;
    std::vector<unsigned char> gray_;
public:
    Panel observe(const unsigned char* bgr,std::size_t stride,int w,int h,MotionPlan::Time t) {
        if(w<160 || h<90 || !bgr || stride<std::size_t(w)*3) return {};
        gray_.resize(std::size_t(w)*h);
        for(int y=0;y<h;++y) {
            const auto* p=bgr+stride*y;
            for(int x=0;x<w;++x,p+=3)
                gray_[std::size_t(y)*w+x]=static_cast<unsigned char>((29*p[0]+150*p[1]+77*p[2]+128)>>8);
        }
        auto panel=cornerPanel(gray_.data(),w,w,h);
        if(panel.width*panel.height>w*h/20 || panel.width>panel.height)panel={};
        if(panel.x!=previous_.x || panel.y!=previous_.y ||
           panel.width!=previous_.width || panel.height!=previous_.height) {
            previous_=panel;
            since_=t;
        }
        return t-since_>=500000 ? panel : Panel{};
    }
};
}
