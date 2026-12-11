#include "motionreview.h"
#include "motionmap.h"
#include "hardwaredecoder.h"
#include <QDialog>
#include <QCoreApplication>
#include <QEvent>
#include <QPixmap>
#include <QSizePolicy>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressDialog>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
using MotionPlan::Time;
using MotionPlan::Range;

namespace {
QString stamp(Time t) {
    const auto ms=t/1000;
    return QString("%1:%2:%3.%4").arg(qlonglong(ms/3600000),2,10,QChar('0'))
        .arg(qlonglong(ms/60000%60),2,10,QChar('0')).arg(qlonglong(ms/1000%60),2,10,QChar('0'))
        .arg(qlonglong(ms%1000),3,10,QChar('0'));
}
class MotionStrip final: public QWidget {
public:
    MotionStrip(std::vector<Range>& ranges,Time duration,QWidget* parent)
        :QWidget(parent),ranges_(ranges),duration_(duration){setMinimumHeight(42);}
    std::function<void(Time)> seek;
    std::function<void(int)> selected;
    std::function<void()> changed;
    void position(Time t){position_=std::clamp(t,Time(0),duration_);update();}
    void selection(int i){selected_=i;update();}
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.fillRect(rect(),palette().base());
        p.fillRect(6,12,std::max(1,width()-12),18,palette().mid());
        for(int i=0;i<int(ranges_.size());++i){
            const auto r=ranges_[i];const int a=x(r.start),b=x(r.end);
            p.fillRect(QRect(a,12,std::max(1,b-a),18),i==selected_?QColor(237,156,46):QColor(56,125,194));
            p.setPen(palette().text().color());p.drawLine(a,8,a,34);p.drawLine(b,8,b,34);
        }
        p.setPen(QPen(QColor(210,55,50),2));p.drawLine(x(position_),3,x(position_),39);
    }
    void mousePressEvent(QMouseEvent* e) override {
        if(e->button()!=Qt::LeftButton)return;
        const int px=int(e->position().x());drag_=-1;edge_=0;int best=7;
        for(int i=0;i<int(ranges_.size());++i)for(int edge:{-1,1}){
            const int d=std::abs(px-x(edge<0?ranges_[i].start:ranges_[i].end));
            if(d<best){best=d;drag_=i;edge_=edge;}
        }
        if(drag_>=0){if(selected)selected(drag_);return;}
        const auto t=time(px);
        for(int i=0;i<int(ranges_.size());++i)
            if(t>=ranges_[i].start&&t<ranges_[i].end){if(selected)selected(i);break;}
        if(seek)seek(t);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if(drag_<0 || drag_>=int(ranges_.size()) || !(e->buttons()&Qt::LeftButton))return;
        auto& r=ranges_[drag_];auto t=time(int(e->position().x()));
        if(edge_<0)r.start=std::clamp(t,drag_?ranges_[drag_-1].end:Time(0),r.end-1);
        else r.end=std::clamp(t,r.start+1,drag_+1<int(ranges_.size())?ranges_[drag_+1].start:duration_);
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        if(drag_>=0 && drag_<int(ranges_.size())){
            const auto r=ranges_[drag_];drag_=-1;if(changed)changed();if(seek)seek(edge_<0?r.start:r.end);
        }
        drag_=-1;
    }
private:
    int x(Time t)const{return 6+int(double(std::max(1,width()-12))*double(t)/double(duration_));}
    Time time(int x)const{return std::clamp<Time>(std::llround(double(x-6)*double(duration_)/std::max(1,width()-12)),0,duration_);}
    std::vector<Range>& ranges_;Time duration_,position_=0;int selected_=-1,drag_=-1,edge_=0;
};

// One reusable decoder, latest seek wins. No Qt Multimedia, Python or Node
// runtime. Preview is intentionally silent and sampled at up to 5 fps.
class Preview {
public:
    Preview(QDialog* context,const QString& source,std::function<void(QImage)> display)
        :context_(context),display_(std::move(display)) {
        worker_=std::thread([this,source]{
            const bool ready=decoder_.openVideo(source.toUtf8().toStdString(),false,false);
            while(!stop_) {
                double t;quint64 ticket;
                {
                    std::unique_lock<std::mutex> l(mutex_);
                    wake_.wait(l,[&]{return stop_||pending_;});
                    if(stop_)break;
                    t=request_;ticket=serial_;pending_=false;
                }
                cv::Mat frame;QImage image;
                if(ready && decoder_.previewFrame(t,frame)) {
                    image=QImage(frame.data,frame.cols,frame.rows,int(frame.step),QImage::Format_BGR888)
                        .scaled(1000,600,Qt::KeepAspectRatio,Qt::SmoothTransformation);
                    // scaled() may return the same shallow image when size is unchanged.
                    image=image.copy();
                }
                if(!stop_)QMetaObject::invokeMethod(context_,[this,ticket,image]{
                    // The dialog owns the queued event; destruction removes it.
                    if(!stop_ && ticket==serial_)display_(image);
                },Qt::QueuedConnection);
            }
        });
    }
    ~Preview(){stop_=true;decoder_.requestCancellation();wake_.notify_all();worker_.join();QCoreApplication::removePostedEvents(context_,QEvent::MetaCall);}
    void seek(Time t){
        std::lock_guard<std::mutex> l(mutex_);request_=double(t)/1e6;++serial_;pending_=true;wake_.notify_one();
    }
private:
    QDialog* context_;std::function<void(QImage)> display_;
    HardwareDecoder decoder_;std::thread worker_;std::mutex mutex_;std::condition_variable wake_;
    std::atomic<bool> stop_{false};std::atomic<quint64> serial_{0};bool pending_=false;double request_=0;
};

bool autoScan(QWidget* parent,const QString& source,const AnalysisRegions& regions,Time duration,
              Time minimum,int delta,std::vector<Range>& output,QString& error) {
    HardwareDecoder decoder;
    std::atomic<bool> cancel{false},done{false};std::atomic<int> percent{0};
    std::vector<Range> found;QString failure;
    QProgressDialog progress("Scanning motion in the analysis areas...","Cancel",0,100,parent);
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
            MotionPlan::StableRuns runs(duration,minimum,150000);
            cv::Mat anchor,local,difference,filtered;
            AnalysisRegions mapped;bool initialized=false;
            const bool ok=decoder.scanMotionFrames([&](const cv::Mat& image,qint64 t){
                if(cancel)return false;
                if(!initialized){mapped=regions.toFrameSize(QSize(image.cols,image.rows));initialized=true;}
                local=mapped.active()?mapped.comparisonImage(image):image;
                bool changed=anchor.empty();
                if(!changed){
                    const double peak=cv::norm(local,anchor,cv::NORM_INF);
                    if(peak>4.0*delta)changed=true;
                    else if(peak>delta){
                        cv::absdiff(local,anchor,difference);
                        cv::boxFilter(difference,filtered,CV_32F,cv::Size(5,5));
                        changed=cv::norm(filtered,cv::NORM_INF)>delta;
                    }
                }
                if(changed)local.copyTo(anchor);
                runs.observe(t,changed);percent=int(100.0*double(t)/double(duration));
                return !cancel;
            },640);
            if(!ok||cancel)throw std::runtime_error(decoder.getLastError());
            found=runs.finish();
        }catch(const std::exception& e){failure=QString::fromUtf8(e.what());}
        catch(...){failure="Unexpected scan error";}
        done=true;
    });
    progress.show();poll.start(100);loop.exec();poll.stop();worker.join();progress.hide();
    if(cancel){error="Cancelled; existing marks retained.";return false;}
    if(!failure.isEmpty()){error=failure;return false;}
    output=std::move(found);return true;
}
}

bool runMotionReview(QWidget* parent,const QString& source,const AnalysisRegions& regions,const QString& suggestedMap) {
    HardwareDecoder probe; qint64 duration=0;
    if(!QFileInfo(source).isFile()||!probe.openVideo(source.toUtf8().toStdString(),false,false)||!probe.motionVideoSpan(duration)){
        QMessageBox::warning(parent,"Motion Review","Cannot establish video clock/duration.");return false;
    }
    const auto vi=probe.getVideoInfo();probe.close();AnalysisRegions mapped;
    try{mapped=regions.toFrameSize(QSize(vi.width,vi.height));}
    catch(const std::exception& e){QMessageBox::warning(parent,"Motion Review",QString::fromUtf8(e.what()));return false;}
    const QJsonObject sourceId=MotionMap::identity(source,duration),roi=MotionMap::regionObject(mapped);
    std::vector<Range> ranges;
    QDialog d(parent);d.setWindowTitle("Motion Review - "+QFileInfo(source).fileName());d.resize(1000,720);
    auto* layout=new QVBoxLayout(&d);
    auto* video=new QLabel("Opening preview...",&d);
    video->setMinimumSize(320,200);video->setAlignment(Qt::AlignCenter);
    video->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    video->setFocusPolicy(Qt::StrongFocus);layout->addWidget(video,1);
    auto* status=new QLabel("Silent sampled preview. Blue = retain original video; unmarked = slide export.",&d);
    status->setWordWrap(true);layout->addWidget(status);
    auto* bar=new MotionStrip(ranges,duration,&d);layout->addWidget(bar);
    auto* controls=new QHBoxLayout;layout->addLayout(controls);
    auto button=[&](QHBoxLayout* row,const QString& label){auto* b=new QPushButton(label,&d);row->addWidget(b);return b;};
    auto* play=button(controls,"Play / Pause");auto* back=button(controls,"-10 s");auto* forward=button(controls,"+10 s");
    auto* previous=button(controls,"Prev mark");auto* next=button(controls,"Next mark");auto* timeLabel=new QLabel(&d);controls->addWidget(timeLabel);
    auto* table=new QTableWidget(0,2,&d);table->setHorizontalHeaderLabels({"Start","End"});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setMaximumHeight(160);layout->addWidget(table);
    auto* edits=new QHBoxLayout;layout->addLayout(edits);auto* start=new QDoubleSpinBox(&d);auto* end=new QDoubleSpinBox(&d);
    for(auto* s:{start,end}){s->setDecimals(6);s->setRange(0,double(duration)/1e6);s->setSingleStep(.1);s->setSuffix(" s");edits->addWidget(s);}
    auto* in=button(edits,"In at playhead");auto* out=button(edits,"Out at playhead");auto* add=button(edits,"Add");
    auto* apply=button(edits,"Apply bounds");auto* remove=button(edits,"Delete mark");auto* clear=button(edits,"Clear");
    auto* opts=new QHBoxLayout;layout->addLayout(opts);opts->addWidget(new QLabel("Min. stable seconds",&d));
    auto* minimum=new QDoubleSpinBox(&d);minimum->setRange(.1,120);minimum->setValue(2);opts->addWidget(minimum);
    opts->addWidget(new QLabel("Motion tolerance",&d));auto* tolerance=new QSpinBox(&d);tolerance->setRange(1,63);tolerance->setValue(16);opts->addWidget(tolerance);
    auto* scan=button(opts,"Find motion");auto* load=button(opts,"Load map...");
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Cancel,&d);
    auto* save=buttons->addButton("Save reviewed marks...",QDialogButtonBox::AcceptRole);layout->addWidget(buttons);
    Time position=0;
    QTimer playback;playback.setInterval(200);
    Preview preview(&d,source,[&](QImage im){
        if(im.isNull()){video->setText("Preview unavailable at this position");return;}
        video->setPixmap(QPixmap::fromImage(im).scaled(video->size(),Qt::KeepAspectRatio,Qt::SmoothTransformation));
    });
    const auto current=[&](){return position;};
    const auto seek=[&](Time t){
        position=std::clamp<Time>(t,0,std::max<Time>(0,duration-100000));
        bar->position(position);timeLabel->setText(stamp(position)+" / "+stamp(duration));preview.seek(position);
    };
    auto refresh=[&](int select=-1){
        QSignalBlocker blocker(table);table->setRowCount(int(ranges.size()));
        for(int i=0;i<int(ranges.size());++i){
            table->setItem(i,0,new QTableWidgetItem(stamp(ranges[i].start)));
            table->setItem(i,1,new QTableWidgetItem(stamp(ranges[i].end)));
        }
        if(select>=0&&select<int(ranges.size())){
            table->selectRow(select);start->setValue(ranges[select].start/1e6);end->setValue(ranges[select].end/1e6);
        }else{table->clearSelection();table->setCurrentCell(-1,-1);select=-1;}
        bar->selection(select);
    };
    auto select=[&](int i){
        if(i<0||i>=int(ranges.size()))return;
        table->selectRow(i);start->setValue(ranges[i].start/1e6);end->setValue(ranges[i].end/1e6);bar->selection(i);
    };
    bar->seek=seek;bar->selected=select;bar->changed=[&]{ranges=MotionPlan::normalize(ranges,duration);refresh();};
    QObject::connect(table,&QTableWidget::currentCellChanged,&d,[&](int r,int,int,int){
        if(r>=0&&r<int(ranges.size())){start->setValue(ranges[r].start/1e6);end->setValue(ranges[r].end/1e6);bar->selection(r);}
        else bar->selection(-1);
    });
    QObject::connect(table,&QTableWidget::cellDoubleClicked,&d,[&](int r,int){if(r>=0&&r<int(ranges.size()))seek(ranges[r].start);});
    QObject::connect(&playback,&QTimer::timeout,&d,[&]{if(position+200000>=duration)playback.stop();else seek(position+200000);});
    auto toggle=[&]{if(playback.isActive())playback.stop();else playback.start();};
    QObject::connect(play,&QPushButton::clicked,&d,toggle);
    QObject::connect(back,&QPushButton::clicked,&d,[&]{seek(current()-10000000);});
    QObject::connect(forward,&QPushButton::clicked,&d,[&]{seek(current()+10000000);});
    auto shortcut=[&](int key,const std::function<void()>& f){
        auto* s=new QShortcut(QKeySequence(key),video);s->setContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(s,&QShortcut::activated,&d,f);
    };
    shortcut(Qt::Key_Left,[&]{seek(current()-10000000);});shortcut(Qt::Key_Right,[&]{seek(current()+10000000);});
    shortcut(Qt::Key_Space,toggle);
    QObject::connect(previous,&QPushButton::clicked,&d,[&]{
        for(int i=int(ranges.size())-1;i>=0;--i)if(ranges[i].start<current()-1000){select(i);seek(ranges[i].start);break;}
    });
    QObject::connect(next,&QPushButton::clicked,&d,[&]{
        for(int i=0;i<int(ranges.size());++i)if(ranges[i].start>current()+1000){select(i);seek(ranges[i].start);break;}
    });
    QObject::connect(in,&QPushButton::clicked,&d,[&]{start->setValue(current()/1e6);});
    QObject::connect(out,&QPushButton::clicked,&d,[&]{end->setValue(current()/1e6);});
    auto edit=[&](bool replace){
        try{
            auto tmp=ranges;Range r{std::llround(start->value()*1e6),std::llround(end->value()*1e6)};
            const int idx=table->currentRow();if(replace){if(idx<0||idx>=int(tmp.size()))return;tmp[idx]=r;}else tmp.push_back(r);
            ranges=MotionPlan::normalize(tmp,duration);refresh();
        }catch(const std::exception& e){QMessageBox::warning(&d,"Motion Review",QString::fromUtf8(e.what()));}
    };
    QObject::connect(add,&QPushButton::clicked,&d,[&]{edit(false);});
    QObject::connect(apply,&QPushButton::clicked,&d,[&]{edit(true);});
    QObject::connect(remove,&QPushButton::clicked,&d,[&]{const int i=table->currentRow();if(i>=0&&i<int(ranges.size())){ranges.erase(ranges.begin()+i);refresh();}});
    QObject::connect(clear,&QPushButton::clicked,&d,[&]{if(QMessageBox::question(&d,"Clear marks","Remove all motion marks?")==QMessageBox::Yes){ranges.clear();refresh();}});
    auto loadMap=[&](const QString& name){
        try{
            QJsonObject oldRoi;auto v=MotionMap::load(name,sourceId,&oldRoi,false);
            if(oldRoi!=roi&&QMessageBox::question(&d,"Changed analysis areas","Load marks for manual review with the current analysis areas?")!=QMessageBox::Yes)return;
            ranges=std::move(v);refresh();
        }catch(const std::exception& e){QMessageBox::warning(&d,"Motion Review",QString::fromUtf8(e.what()));}
    };
    QObject::connect(load,&QPushButton::clicked,&d,[&]{
        playback.stop();const auto name=QFileDialog::getOpenFileName(&d,"Load motion map",suggestedMap,"JSON (*.json)");if(!name.isEmpty())loadMap(name);
    });
    QObject::connect(scan,&QPushButton::clicked,&d,[&]{
        if(!ranges.empty()&&QMessageBox::question(&d,"Find motion","Replace existing marks with new proposals?")!=QMessageBox::Yes)return;
        playback.stop();QString error;std::vector<Range> found;
        if(autoScan(&d,source,mapped,duration,std::llround(minimum->value()*1e6),tolerance->value(),found,error)){
            ranges=std::move(found);refresh();status->setText(QString("%1 motion proposals. Inspect and correct before saving.").arg(qulonglong(ranges.size())));
        }else status->setText(error);
    });
    QObject::connect(buttons,&QDialogButtonBox::rejected,&d,&QDialog::reject);
    QObject::connect(save,&QPushButton::clicked,&d,[&]{
        playback.stop();
        if(ranges.empty()&&QMessageBox::question(&d,"No motion marks","All intervals will be eligible for static export. Save anyway?")!=QMessageBox::Yes)return;
        if(MotionMap::identity(source,duration)!=sourceId){QMessageBox::warning(&d,"Motion Review","Source changed; reopen before saving.");return;}
        const auto name=QFileDialog::getSaveFileName(&d,"Save reviewed motion map",suggestedMap,"Motion intervals (*.json)");
        if(name.isEmpty())return;
        const QString base=QFileInfo(name).fileName();
        if(base!="motion-intervals.json"&&!base.endsWith(".motion-intervals.json")){
            QMessageBox::warning(&d,"Motion Review","Use motion-intervals.json or *.motion-intervals.json.");return;
        }
        if(!MotionMap::save(name,sourceId,roi,ranges)){QMessageBox::warning(&d,"Motion Review","Cannot save motion map.");return;}
        d.accept();
    });
    if(QFileInfo::exists(suggestedMap))loadMap(suggestedMap);
    seek(0);video->setFocus();
    const bool accepted=d.exec()==QDialog::Accepted;playback.stop();return accepted;
}
