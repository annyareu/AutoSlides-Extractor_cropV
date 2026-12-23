#include "cornerpanel.h"
#include "paneltracker.h"
#include "screenactivity.h"
#include "smartcopyplan.h"
#include "streamactivity.h"
#include <iostream>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << "Failure line " << __LINE__ << ": " << #x << "\n"; return 1; } } while (false)

static void fillBox(std::vector<unsigned char>& img, int w, int h,
                    const ASEScreen::Panel& box, unsigned char b, unsigned char g, unsigned char r) {
    for (int y = box.y; y < box.y + box.height && y < h; ++y) {
        for (int x = box.x; x < box.x + box.width && x < w; ++x) {
            const std::size_t idx = (std::size_t(y) * w + x) * 3;
            img[idx + 0] = b;
            img[idx + 1] = g;
            img[idx + 2] = r;
        }
    }
}

int main() {
    using namespace ASEScreen;

    // 1. Approved screen-capture cadence constants (0.2-1.5 s, default 0.3 s)
    CHECK(minScreenCadenceUs == 200000);
    CHECK(defaultScreenCadenceUs == 300000);
    CHECK(maxScreenCadenceUs == 1500000);

    // 2. Zoom layout masks (NoZoom must return an empty mask so embedded faces stay unmasked)
    const int w = 480, h = 270;
    CHECK(zoomMask(ZoomLayout::LargeLeft, w, h).width == 330);
    CHECK(zoomMask(ZoomLayout::LargeRight, w, h).x == 225);
    CHECK(zoomMask(ZoomLayout::SmallTopRight, w, h).x == 295);
    CHECK(zoomMask(ZoomLayout::NoZoom, w, h).width == 0);

    // 3. HSV virtual-background persistence seed & discrimination
    std::vector<unsigned char> frame(std::size_t(w) * h * 3, 20);
    // Distinct blue-teal virtual background in LargeLeft probe region
    fillBox(frame, w, h, zoomProbeBox(ZoomLayout::LargeLeft, w, h), 180, 140, 30);
    HsvBackgroundHist hist;
    hist.seedFromFaceCenter(frame.data(), std::size_t(w) * 3, w, h, 100.0);
    CHECK(hist.hasSeed());
    CHECK(hist.classify(frame.data(), std::size_t(w) * 3, w, h) == ZoomLayout::LargeLeft);

    // Replace frame with an unrelated warm-orange embedded video (no Zoom background)
    std::vector<unsigned char> videoFrame(std::size_t(w) * h * 3, 20);
    fillBox(videoFrame, w, h, {0, 0, w, h}, 20, 90, 220);
    CHECK(hist.classify(videoFrame.data(), std::size_t(w) * 3, w, h) == ZoomLayout::NoZoom);

    // Move matching virtual background to SmallTopRight only
    std::vector<unsigned char> trFrame(std::size_t(w) * h * 3, 20);
    fillBox(trFrame, w, h, zoomProbeBox(ZoomLayout::SmallTopRight, w, h), 180, 140, 30);
    CHECK(hist.classify(trFrame.data(), std::size_t(w) * 3, w, h) == ZoomLayout::SmallTopRight);

    // 4. 0.8 s temporal hysteresis + instant snap on hard cut / black right region
    ZoomHysteresis hyst;
    CHECK(hyst.update(ZoomLayout::LargeRight, false, 0.0, 0) == ZoomLayout::LargeRight);
    CHECK(hyst.update(ZoomLayout::SmallTopRight, false, 1.0, 200000) == ZoomLayout::LargeRight);
    CHECK(hyst.update(ZoomLayout::SmallTopRight, false, 1.0, 700000) == ZoomLayout::LargeRight);
    CHECK(hyst.update(ZoomLayout::SmallTopRight, false, 1.0, 1000000) == ZoomLayout::SmallTopRight);
    // Instant snap to NoZoom on hard cut (lpFullRightPct >= 8.0)
    CHECK(hyst.update(ZoomLayout::NoZoom, false, 10.0, 1033333) == ZoomLayout::NoZoom);

    // 5. NoZoomClassifier skips first 3 entry frames and requires >= 1.5 s active video
    NoZoomClassifier clf;
    for (int i = 0; i < 60; ++i)
        clf.observe(true, false, i < 3 ? 20.0 : 0.0, 0.0, i * 33333LL);
    CHECK(clf.finish().empty());

    NoZoomClassifier videoClf;
    for (int i = 0; i < 60; ++i)
        videoClf.observe(true, false, 2.3, 0.5, i * 33333LL);
    const auto zones = videoClf.finish();
    CHECK(zones.size() == 1);
    CHECK(zones[0].end - zones[0].start >= 1500000);

    // 6. Smart Copy 5-segment classification & monotonic/trailing clock verification
    std::vector<SmartPlan::Packet> pkts;
    for (SmartPlan::Time t : {0LL, 10LL, 20LL, 30LL}) {
        pkts.push_back({t, t - 2, 2, true});
        pkts.push_back({t + 6, t, 3, false});
        pkts.push_back({t + 3, t + 3, 1, false});
        pkts.push_back({t + 8, t + 4, 4, false});
    }
    const std::vector<SmartPlan::Range> vZones{{6, 36}};
    const auto plan = SmartPlan::build(pkts, 40, vZones, {{0, 0}, {6, 1}, {8, 2}, {30, 3}, {33, 4}}, 0, true);
    CHECK(plan.copied == (std::vector<SmartPlan::Range>{{10, 30}}));
    CHECK(SmartPlan::verifyPlanClock(plan, 40));

    const auto segs = SmartPlan::describeSegments(plan, 40, vZones);
    CHECK(segs.size() == 5);
    CHECK(segs[0].mode == SmartPlan::SegmentMode::EncodeStaticHold);
    CHECK(segs[1].mode == SmartPlan::SegmentMode::EncodeVideoBridge);
    CHECK(segs[2].mode == SmartPlan::SegmentMode::StreamCopyCore);
    CHECK(segs[3].mode == SmartPlan::SegmentMode::EncodeVideoBridge);
    CHECK(segs[4].mode == SmartPlan::SegmentMode::EncodeStaticHold);

    std::cout << "SmartCopy v3 port checks PASS\n";
    return 0;
}
