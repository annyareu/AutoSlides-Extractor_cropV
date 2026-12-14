#pragma once
#include "synthetic_screen.h"
#include "motionreview.h"
#include "motionmap.h"
#include <QDialog>
#include <QLabel>
#include <QMouseEvent>
#include <QTimer>

static bool checkVideoEditor(const QString& captureDir)
{
    QTemporaryDir root;
    CHECK(root.isValid());
    const QString source=root.filePath("demo.mp4");
    const QString report=root.filePath("demo.screen.mp4.capture.json");
    SyntheticScreen::makeSource(source);
    CHECK(TimelineMetadata::setSource(root.path(),source,4.,0.));
    VideoExportOptions opt;
    opt.screenCapture=true;
    opt.audioSourcePath=source;
    opt.targetHeight=0;
    opt.audioMode=VideoExportOptions::AudioMode::Copy;
    auto result=VideoExporter::exportFolder(root.path(),root.filePath("demo.screen.mp4"),opt);
    CHECK(result.ok && QFileInfo::exists(report));
    const QString map=MotionMap::sidecar(source);
    auto exercise=[&](QDialog* dialog)->bool {
        CHECK(dialog && dialog->windowTitle().startsWith("Video Editor"));
        QWidget *cut=nullptr,*motion=nullptr;
        QPushButton *apply=nullptr;
        QComboBox *cutMode=nullptr,*motionMode=nullptr;
        bool detected=false;
        for(auto* w:dialog->findChildren<QWidget*>()) {
            if(w->accessibleName()=="Final video timeline") cut=w;
            if(w->accessibleName()=="Original motion timeline") motion=w;
            if(w->accessibleName()=="Final video selection") cutMode=qobject_cast<QComboBox*>(w);
            if(w->accessibleName()=="Original motion selection") motionMode=qobject_cast<QComboBox*>(w);
            if(auto* button=qobject_cast<QPushButton*>(w)) {
                if(button->text()=="Apply to this video") apply=button;
                if(button->isVisible()) CHECK(dialog->rect().contains(QRect(button->mapTo(dialog,QPoint()),button->size())));
            }
            if(auto* label=qobject_cast<QLabel*>(w)) detected |= label->text().contains("detected at last export");
        }
        CHECK(detected && cut && motion && apply && cutMode && motionMode);
        CHECK(cut->isVisible() && motion->isVisible() && cut->mapTo(dialog,QPoint()).y()<motion->mapTo(dialog,QPoint()).y());
        CHECK(motionMode->currentIndex()==0);
        cutMode->setCurrentIndex(1);
        CHECK(!apply->isEnabled());
        auto drag=[](QWidget* track,double from,double to) {
            for(auto type:{QEvent::MouseButtonPress,QEvent::MouseMove,QEvent::MouseButtonRelease}) {
                QPointF pos(6+(track->width()-12)*(type==QEvent::MouseButtonPress?from:to),17);
                QMouseEvent event(type,pos,track->mapToGlobal(pos),type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,
                    type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(track,&event);
            }
        };
        drag(cut,.1,.4);
        drag(cut,.6,.9);
        CHECK(apply->isEnabled() && motionMode->currentIndex()==0);
        CHECK(dialog->grab().save(QDir(captureDir).filePath("editor.png")));
        motionMode->setCurrentIndex(1);
        drag(motion,.15,.25);
        CHECK(cutMode->currentIndex()==1 && apply->isEnabled());
        apply->click();
        return true;
    };
    QTimer watchdog;
    QObject::connect(&watchdog,&QTimer::timeout,[]{
        if(auto* dlg=qobject_cast<QDialog*>(QApplication::activeModalWidget())) dlg->reject();
    });
    watchdog.start(5000);
    QTimer::singleShot(200,&watchdog,[&]{
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if(!exercise(dialog) && dialog) dialog->reject();
    });
    CHECK(runMotionReview(nullptr,source,{},map,{},report));
    const auto saved=MotionMap::loadReview(map,MotionMap::identity(source,4000000));
    CHECK(saved.cutMode==MotionMap::CutMode::KeepOnly && saved.output.size()==2);
    CHECK(!saved.automatic && saved.motion.size()==1);
    return true;
}
