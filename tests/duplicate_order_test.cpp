#include "postprocessor.h"
#include "timelinemetadata.h"
#include "trashmanager.h"
#include "trashmetadata.h"
#include "videoexporter.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QDebug>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "imageiohelper.h"

#define CHECK(x) do { if (!(x)) { qCritical() << "duplicate order failed:" << #x << __LINE__; return false; } } while(false)

struct PostProcessorRegression {
    static bool run(bool postCrop, bool earlyCropped) {
        QTemporaryDir root;
        CHECK(root.isValid());
        QDir dir(root.path());
        CHECK(dir.mkdir("slides_fixture"));
        const QString slides=dir.filePath("slides_fixture");
        const QString a="slide_fixture_999.jpg", b="slide_fixture_1000.jpg",
                      c="slide_fixture_1001.jpg";
        const QString first=QDir(slides).filePath(a), second=QDir(slides).filePath(b),
                      third=QDir(slides).filePath(c);
        cv::Mat fixture(120,160,CV_8UC3,cv::Scalar(240,240,240));
        cv::rectangle(fixture,cv::Rect(10,15,120,45),cv::Scalar(20,50,90),cv::FILLED);
        cv::putText(fixture,"same",cv::Point(15,85),cv::FONT_HERSHEY_SIMPLEX,1,cv::Scalar(0,0,0),2);
        CHECK(ImageIOHelper::imwriteUnicode(first,fixture));
        CHECK(QFile::copy(first,second));
        CHECK(QFile::copy(first,third));
        CHECK(TimelineMetadata::addConfirmedCapture(slides,0,0,a));
        CHECK(TimelineMetadata::addConfirmedCapture(slides,2,2,b));
        CHECK(TimelineMetadata::addConfirmedCapture(slides,4,4,c));
        PostProcessor p;
        auto hashes=p.calculateHashes({third,second,first});
        CHECK(hashes.size()==3);
        QStringList removed;
        if (postCrop)
            removed=p.removePostCropDuplicates(slides,{earlyCropped?first:second},hashes,0,true,root.path());
        else
            removed=p.removeDuplicates(hashes,0,DuplicateSSIMCheck{},true,root.path());
        CHECK(removed.contains(second));
        CHECK(QFile::exists(first)&&!QFile::exists(second));
        if (!postCrop || earlyCropped) CHECK(!QFile::exists(third));
        else CHECK(QFile::exists(third)); // untouched pair is not reconsidered
        TimelineData data;
        CHECK(TimelineMetadata::load(slides,data));
        CHECK(data.events.size()==3);
        for (const auto& e : data.events) {
            if (e.initialFile==b || (e.initialFile==c && !QFile::exists(third))) {
                const auto resolution=data.resolutions.value(e.id);
                CHECK(resolution.state=="duplicate" && resolution.duplicateOf==a);
            }
        }
        const auto entries=TrashMetadata::getEntries(TrashManager::getTrashDirectory(root.path()));
        CHECK(entries.size()==removed.size());
        for(const auto& entry:entries) {
            CHECK(entry.reason.contains(a));
            CHECK(entry.slideIndex.size()==4);
            CHECK(TrashManager::restoreFromApplicationTrash(entry.trashedFilename,root.path()));
            CHECK(QFile::exists(entry.getOriginalPath(root.path())));
        }
        return true;
    }
    static bool chain() {
        QTemporaryDir root;
        CHECK(root.isValid());
        const QString a="slide_fixture_001.jpg", b="slide_fixture_002.jpg",
                      d="slide_fixture_003.jpg", c="slide_fixture_004.jpg";
        for(const auto& name:{a,d}) {
            QFile f(QDir(root.path()).filePath(name));
            CHECK(f.open(QIODevice::WriteOnly)&&f.write("present",7)==7);
        }
        CHECK(TimelineMetadata::addConfirmedCapture(root.path(),0,0,a));
        CHECK(TimelineMetadata::addConfirmedCapture(root.path(),2,2,b));
        CHECK(TimelineMetadata::addConfirmedCapture(root.path(),4,4,d));
        CHECK(TimelineMetadata::addConfirmedCapture(root.path(),6,6,c));
        CHECK(TimelineMetadata::markDuplicate(root.path(),b,a));
        CHECK(TimelineMetadata::markDuplicate(root.path(),c,b));
        TimelineData data;
        CHECK(TimelineMetadata::load(root.path(),data));
        const auto segments=VideoExporter::buildSegments(data,root.path());
        CHECK(segments.size()==3);
        CHECK(segments[0].file==a && segments[1].file==d);
        CHECK(segments[2].start==6 && segments[2].file==a);
        return true;
    }
};

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if (!PostProcessorRegression::run(false,false) ||
        !PostProcessorRegression::run(true,true) ||
        !PostProcessorRegression::run(true,false) ||
        !PostProcessorRegression::chain()) return 1;
    qInfo()<<"Chronological duplicate selection, four-digit trash/restore and chained timeline resolution PASS";
    return 0;
}
