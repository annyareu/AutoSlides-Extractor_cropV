#pragma once

#include "motionplan.h"
#include <cstddef>
#include <cstring>

// This is the screen-capture policy. The strict Smart Copy verifier in
// autocontent.h intentionally makes no exceptions for cursor movement.
namespace ASEScreen {
// Shorter pauses bridge neighbouring actions. Beyond this gap, hold
// the last image. Isolated changes are still captured at their exact PTS.
inline constexpr MotionPlan::Time defaultStillUs = 1250000;
// Approved screen-capture step cadence inside active change zones (0.2-1.5 s, default 0.3 s).
inline constexpr MotionPlan::Time defaultScreenCadenceUs = 300000;
inline constexpr MotionPlan::Time minScreenCadenceUs = 200000;
inline constexpr MotionPlan::Time maxScreenCadenceUs = 1500000;
class Detector {
    using Time = MotionPlan::Time;
    struct Patch {
        // Trim at most four stray pixels (e.g. codec ringing) around a
        // small translated high-contrast shape. Reject larger outliers.
        std::vector<int> xs, ys;
        void add(int x, int y) { xs.push_back(x); ys.push_back(y); }
        static bool compactAxis(std::vector<int>& points, int side, int& center) {
            std::sort(points.begin(), points.end());
            const int n = int(points.size());
            const int trim = std::min(4, n / 3);
            for (int i = 0; i <= trim; ++i) {
                if (points[i + n - trim - 1] - points[i] < side) {
                    center = points[n/2] + points[(n-1)/2];
                    return true;
                }
            }
            return false;
        }
        int cx = 0, cy = 0;
        bool compact(int side) {
            return xs.size() >= 2 && compactAxis(xs, side, cx) && compactAxis(ys, side, cy);
        }
    };
public:
    // The image is the BGR8 analysis ROI, already masked. Compare against
    // the last *retained* image so gradual changes accumulate. Never infer
    // frame times from a nominal FPS or from the extraction interval.
    Detector(Time durationUs, Time minimumStillUs = defaultStillUs, int tolerance = 16)
        : runs_(durationUs, minimumStillUs, 150000), tolerance_(tolerance) {
        if (tolerance < 1 || tolerance > 63)
            throw std::invalid_argument("Invalid screen tolerance");
    }
    bool observe(const unsigned char* bgr, std::size_t stride, int w, int h, Time t) {
        if (!bgr || w <= 0 || h <= 0 || stride < std::size_t(w) * 3 ||
            (!anchor_.empty() && (w != width_ || h != height_)))
            throw std::invalid_argument("Invalid or changing screen geometry");
        const auto row = std::size_t(w) * 3;
        bool substantial=anchor_.empty();
        const bool changed = anchor_.empty() || different(bgr, stride, substantial);
        // Keep a single character or click at its PTS. A blinking caret
        // alone must not extend a live interval for minutes.
        runs_.observe(t, changed && substantial);
        if (changed) {
            width_ = w; height_ = h;
            anchor_.resize(row * h);
            for (int y = 0; y < h; ++y)
                std::memcpy(anchor_.data() + y * row, bgr + y * stride, row);
        }
        return changed;
    }
    std::vector<MotionPlan::Range> finish() { return runs_.finish(); }

private:
    bool different(const unsigned char* bgr, std::size_t stride, bool& substantial) const {
        // Count local support, not a whole-image average: a few letters can
        // change in a large, otherwise stationary IDE window. Dense, low
        // contrast panels matter too. Ignore isolated compression speckles.
        const int weak = std::max(3, tolerance_ / 2);
        const int strong = 2 * tolerance_;
        const int side = std::clamp(std::max(width_, height_) / 50, 8, 40);
        Patch brighter, darker;
        int area = 0, contrast = 0, detail = 0, fill = 0;
        for (int y = 0; y < height_; y += 8) {
            for (int x = 0; x < width_; x += 8) {
                int faint = 0, mid = 0, clear = 0;
                for (int yy = y; yy < std::min(y + 8, height_); ++yy) {
                    const auto a = anchor_.data() + std::size_t(yy) * width_ * 3;
                    const auto b = bgr + yy * stride;
                    for (int xx = x; xx < std::min(x + 8, width_); ++xx) {
                        const int pos = 3 * xx;
                        const int blue = int(b[pos]) - a[pos];
                        const int green = int(b[pos+1]) - a[pos+1];
                        const int red = int(b[pos+2]) - a[pos+2];
                        const int diff = std::max({std::abs(blue), std::abs(green), std::abs(red)});
                        if (diff < weak) continue;
                        ++faint;
                        mid += diff >= tolerance_;
                        if (diff < strong) continue;
                        ++clear;
                        const int light = (red + 2 * green + blue) / 4;
                        if (std::abs(light) >= std::max(50, strong)) {
                            (light > 0 ? brighter : darker).add(xx, yy);
                            contrast += std::abs(light) >= 70;
                        }
                    }
                }
                if (faint >= 32 || mid >= 8 || clear >= 2) {
                    area += faint;
                    detail += clear;
                    fill += mid;
                }
                if (area > 2 * side * side) { substantial=true; return true; }
            }
        }
        if (contrast < 7 && detail < 18 && fill < 55 && area < 180) return false;
        // A cursor moving over a plain background leaves two compact,
        // opposite luminance footprints. A newly appearing glyph, highlight,
        // menu, or click ring is not a translation. On doubt keep the frame.
        const auto smallerFootprint = std::min(brighter.xs.size(), darker.xs.size());
        const auto largerFootprint = std::max(brighter.xs.size(), darker.xs.size());
        const bool pointer = brighter.compact(side) && darker.compact(side)
            && area < side * side && contrast >= 4 && largerFootprint <= 4 * smallerFootprint
            && (std::abs(brighter.cx - darker.cx) >= 2 ||
                std::abs(brighter.cy - darker.cy) >= 2);
        substantial = area >= 180 || detail >= 64 || fill >= 100;
        return !pointer;
    }
    MotionPlan::StableRuns runs_;
    int tolerance_, width_ = 0, height_ = 0;
    std::vector<unsigned char> anchor_;
};
}
