#include "analysisregions.h"
#include "cropimageview.h"
#include "slidedetector.h"
#include "phashcalculator.h"
#include <QApplication>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void mouse(CropImageView& view, QEvent::Type type, const QPoint& point)
{
    const Qt::MouseButton button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
    const Qt::MouseButtons buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type, QPointF(point), QPointF(view.mapToGlobal(point)),
                      button, buttons, Qt::NoModifier);
    QApplication::sendEvent(&view, &event);
}

void drag(CropImageView& view, QPoint start, QPoint end)
{
    mouse(view, QEvent::MouseButtonPress, start);
    mouse(view, QEvent::MouseMove, end);
    mouse(view, QEvent::MouseButtonRelease, end);
}

void testSelection()
{
    CropImageView view;
    view.resize(400, 300);
    QPixmap pix(800, 600);
    pix.fill(Qt::white);
    view.setImage(pix);
    view.setSelectionMode(true);
    view.setInitialSelection(QRect(100, 100, 200, 120));
    drag(view, {100, 80}, {120, 90});
    require(view.selectionImageRect() == QRect(140, 120, 200, 120), "move changed size or position");
    drag(view, {169, 90}, {184, 90});
    require(view.selectionImageRect() == QRect(140, 120, 230, 120), "right-edge resize incorrect");
    drag(view, {70, 60}, {65, 55});
    require(view.selectionImageRect() == QRect(130, 110, 240, 130), "corner resize incorrect");
    drag(view, {125, 88}, {-100, -100});
    require(view.selectionImageRect() == QRect(0, 0, 240, 130), "move did not clamp to frame");
    drag(view, {220, 170}, {400, 300});
    require(view.selectionImageRect() == QRect(440, 340, 360, 260), "new rectangle misses last image edge");
    view.resize(800, 600);
    require(view.selectionImageRect() == QRect(440, 340, 360, 260), "window resize changed source coordinates");
}

void testRegions()
{
    AnalysisRegions regions;
    regions.referenceSize = QSize(100, 60);
    regions.includes = {QRect(0, 0, 40, 60), QRect(80, 0, 20, 60), QRect(20, 0, 20, 60)};
    regions.exclusions = {QRect(10, 0, 10, 60), QRect(85, 10, 10, 10), QRect(40, 0, 20, 60)};
    require(regions.valid(), "valid multi-region selection rejected");
    const QRect bounds = regions.effectiveBounds(regions.referenceSize);
    const cv::Mat mask = regions.inclusionMask(regions.referenceSize, bounds);
    require(cv::countNonZero(mask) == 2900, "include union or exclude subtraction incorrect");

    cv::Mat a(60, 100, CV_8UC3);
    cv::randu(a, cv::Scalar::all(0), cv::Scalar::all(255));
    cv::Mat b = a.clone();
    b.setTo(cv::Scalar::all(255), mask == 0);
    const cv::Mat original = b.clone();
    for (bool downsample : {false, true}) {
        const cv::Mat pa = regions.prepareSSIM(a, downsample, 50, 30);
        const cv::Mat pb = regions.prepareSSIM(b, downsample, 50, 30);
        require(pa.size() == pb.size(), "masked sample count changed");
        require(cv::countNonZero(pa != pb) == 0, "excluded pixels leaked into SSIM");
        require(SSIMCalculator::globalSSIMFromGray(pa, pb) > 0.99999, "excluded motion lowered SSIM");
    }
    const cv::Mat ca = regions.comparisonImage(a);
    const cv::Mat cb = regions.comparisonImage(b);
    require(cv::norm(ca, cb, cv::NORM_INF) == 0, "excluded pixels leaked into hash input");
    const auto ha = PHashCalculator::calculatePHash(ca);
    require(!ha.empty() && ha == PHashCalculator::calculatePHash(cb), "excluded pixels changed pHash");
    require(cv::norm(original, b, cv::NORM_INF) == 0, "analysis modified original frame");

    b.setTo(cv::Scalar::all(0), mask);
    const cv::Mat pa = regions.prepareSSIM(a, false, 50, 30);
    const cv::Mat pb = regions.prepareSSIM(b, false, 50, 30);
    require(SSIMCalculator::globalSSIMFromGray(pa, pb) < 0.9, "included changes were ignored");

    QTemporaryDir dir;
    require(dir.isValid() && regions.save(dir.path()), "cannot save region metadata");
    AnalysisRegions loaded;
    require(AnalysisRegions::load(dir.path(), loaded), "cannot reload region metadata");
    require(loaded.referenceSize == regions.referenceSize &&
            loaded.includes == regions.includes && loaded.exclusions == regions.exclusions,
            "region metadata round trip failed");
    const auto scaled = regions.toFrameSize(QSize(200, 120));
    require(scaled.referenceSize == QSize(200, 120) &&
            scaled.includes[0] == QRect(0, 0, 80, 120), "preview coordinates not scaled to video");
    require(cv::countNonZero(scaled.inclusionMask(scaled.referenceSize, scaled.effectiveBounds(scaled.referenceSize))) == 11600,
            "scaled mask area incorrect");
    bool rejected = false;
    try { regions.toFrameSize(QSize(200, 200)); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "cropped preview with wrong aspect was accepted");
    rejected = false;
    try { scaled.comparisonImage(a); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "wrong-resolution saved image accepted");
    regions.exclusions.append(QRect(0, 0, 100, 60));
    require(!regions.valid(), "fully excluded frame accepted");
    AnalysisRegions tiny;
    tiny.referenceSize = QSize(100, 60);
    tiny.includes = {QRect(0, 0, 1, 1)};
    rejected = false;
    try { tiny.prepareSSIM(a, true, 50, 30); }
    catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "one-pixel analysis area accepted");

    AnalysisRegions legacy;
    require(cv::norm(legacy.prepareSSIM(a, true, 50, 30),
                     SSIMCalculator::prepareForSSIM(a, true, 50, 30), cv::NORM_INF) == 0,
            "legacy full-frame behavior changed");
}
void testExplicitRegionFile()
{
    QTemporaryDir dir;
    require(dir.isValid(), "temporary directory unavailable");
    AnalysisRegions input;
    input.referenceSize = QSize(100, 60);
    input.exclusions = {QRect(80, 0, 20, 60)};
    require(input.save(dir.path()), "save explicit input failed");
    const QString other = dir.filePath("custom.json");
    require(QFile::rename(AnalysisRegions::metadataPath(dir.path()), other), "rename failed");
    AnalysisRegions loaded;
    require(AnalysisRegions::loadFile(other, loaded), "explicit file load failed");
    require(loaded.exclusions == input.exclusions && loaded.referenceSize == input.referenceSize,
            "explicit file changed geometry");
    require(!AnalysisRegions::loadFile(dir.filePath("missing.json"), loaded), "missing input accepted");
    require(AnalysisRegions::load(dir.path(), loaded) && !loaded.active(), "legacy missing metadata changed");
}
void testChunkDetector()
{
    AnalysisRegions regions;
    regions.referenceSize = QSize(100, 60);
    regions.includes = {QRect(0, 0, 40, 60), QRect(80, 0, 20, 60)};
    regions.exclusions = {QRect(10, 0, 10, 60)};
    const cv::Mat mask = regions.inclusionMask(regions.referenceSize, regions.effectiveBounds(regions.referenceSize));
    std::vector<cv::Mat> frames;
    for (int i = 0; i < 8; ++i) {
        cv::Mat frame(60, 100, CV_8UC3, cv::Scalar::all(i % 2 ? 0 : 255));
        frame.setTo(cv::Scalar::all(i < 3 ? 30 : 220), mask);
        frames.push_back(frame);
    }
    const cv::Mat original = frames[5].clone();
    SlideDetector detector;
    ProcessingState state;
    const auto first = detector.detectSlidesFromChunk(
        std::vector<cv::Mat>(frames.begin(), frames.begin() + 4), {0, 1, 2, 3},
        state, false, 0.99, 3, true, 50, 30, regions);
    require(first.selectedSlideIndices == std::vector<int>{0}, "first chunk did not keep just the opening slide");
    state.globalFrameOffset = 4;
    const auto second = detector.detectSlidesFromChunk(
        std::vector<cv::Mat>(frames.begin() + 4, frames.end()), {4, 5, 6, 7},
        state, true, 0.99, 3, true, 50, 30, regions);
    require(second.selectedSlideIndices == std::vector<int>{5}, "masked change not confirmed across chunk boundary");
    require(cv::norm(frames[5], original, cv::NORM_INF) == 0, "detector changed the full-resolution saved frame");
}
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    try {
        testSelection();
        testRegions();
        testExplicitRegionFile();
        testChunkDetector();
        std::cout << "Analysis region and mouse selection tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
