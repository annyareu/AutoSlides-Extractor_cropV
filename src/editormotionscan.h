#pragma once
#include "editorclock.h"
#include "uilanguage.h"
#include "hardwaredecoder.h"
#include "motionmap.h"
#include "screenanalysis.h"
#include <QProgressDialog>
#include <QEventLoop>
#include <QTimer>
#include <thread>
#include <atomic>

namespace Editor {
inline bool autoScan(QWidget* parent,const QString& source,const AnalysisRegions& regions,Time duration,
              Time minimum,int delta,MotionMap::Review edits,std::vector<Range>& output,QString& error) {
    HardwareDecoder decoder;
    std::atomic<bool> cancel{false},done{false};std::atomic<int> percent{0};
    std::vector<Range> found;QString failure;
    QProgressDialog progress(UILanguage::text("Scanning motion in the analysis areas..."),UILanguage::text("Cancel"),0,100,parent);
    progress.setWindowModality(Qt::WindowModal);progress.setAutoClose(false);progress.setAutoReset(false);
    progress.setMinimumDuration(0);
    QObject::connect(&progress,&QProgressDialog::canceled,&progress,[&]{cancel=true;decoder.requestCancellation();});
    QEventLoop loop;QTimer poll;
    QObject::connect(&poll,&QTimer::timeout,&loop,[&]{
        if(done.load()){loop.quit();return;}if(!cancel)progress.setValue(percent.load());
    });
    std::thread worker([&]{
        try {
            if(cancel || !decoder.openVideo(source.toUtf8().toStdString(),false,false))
                throw std::runtime_error("Cannot open source");
            qint64 span=0;
            if(!decoder.motionVideoSpan(span)||span!=duration)throw std::runtime_error("Source clock changed");
            edits.automatic=true;
            ASEScreen::Analysis detector(duration,edits.frameSize,regions,edits,minimum,delta);
            const bool ok=decoder.scanMotionFrames([&](const cv::Mat& image,qint64 t){
                if(cancel)return false;
                detector.observe(image,t);
                percent = int(100.0 * double(t) / double(duration));
                return !cancel;
            }, 960);
            if(!ok||cancel)throw std::runtime_error(decoder.getLastError());
            found=detector.finish();
        }catch(const std::exception& e){failure=QString::fromUtf8(e.what());}
        catch(...){failure=UILanguage::text("Unexpected scan error");}
        done=true;
    });
    progress.show();poll.start(100);loop.exec();poll.stop();worker.join();progress.hide();
    if(cancel){error=UILanguage::text("Cancelled; existing marks retained.");return false;}
    if(!failure.isEmpty()){error=failure;return false;}
    output=std::move(found);return true;
}
}
