#pragma once
#include "synthetic_screen.h"
#include "motionreview.h"
#include "motionmap.h"
#include <QDialog>
#include <QLabel>
#include <QMouseEvent>
#include <QTimer>
#include <QKeyEvent>
#include <QShortcut>
#include <QSlider>
#include <QWheelEvent>
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QVideoSink>
#include <QVideoFrame>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QDebug>

// Keep failures actionable across platform styles and font scales.
static bool editorControlsContained(QDialog& dialog)
{
    QApplication::processEvents();
    for (auto* w : dialog.findChildren<QWidget*>()) {
        if (!w->isVisible() || (!qobject_cast<QPushButton*>(w) && !qobject_cast<QComboBox*>(w))) continue;
        const QRect rect(w->mapTo(&dialog, QPoint()), w->size());
        // Navigation/zoom icons intentionally use compact fixed widths.
        const auto min = w->minimumSizeHint().boundedTo(w->maximumSize());
        if (!dialog.rect().contains(rect) || rect.width() < min.width() || rect.height() < min.height()) {
            const auto* button = qobject_cast<QPushButton*>(w);
            qCritical() << "Editor control clipped:" << (button ? button->text() : w->accessibleName())
                        << "geometry" << rect << "minimum" << min << "dialog" << dialog.size();
            return false;
        }
    }
    return true;
}

static bool checkVideoEditor(const QString& captureDir)
{
    QTemporaryDir root;
    CHECK(root.isValid());
    const QString source=root.filePath("demo.mp4");
    const QString report=root.filePath("demo.screen.mp4.capture.json");
    SyntheticScreen::makeSource(source,true);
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
        QPushButton *apply=nullptr,*add=nullptr,*remove=nullptr,*details=nullptr,*action=nullptr;
        QComboBox *motionMode=nullptr;
        bool detected=false;
        for(auto* w:dialog->findChildren<QWidget*>()) {
            if(w->accessibleName()=="Final video timeline") cut=w;
            if(w->accessibleName()=="Original motion timeline") motion=w;
            if(w->accessibleName()=="Original motion selection") motionMode=qobject_cast<QComboBox*>(w);
            if(auto* button=qobject_cast<QPushButton*>(w)) {
                if(button->text()=="Save and apply (Ctrl+S)") apply=button;
                if(button->text()=="Add marker (M)") add=button;
                if(button->text()=="Delete marker (Del)") remove=button;
                if(button->text()=="Adjust motion…") details=button;
                if(button->text()=="Cut fragment (D)") action=button;
                if(button->isVisible()) CHECK(dialog->rect().contains(QRect(button->mapTo(dialog,QPoint()),button->size())));
            }
            if(auto* label=qobject_cast<QLabel*>(w)) detected |= label->text().contains("detected at last export");
        }
        CHECK(detected && cut && motion && apply && add && remove && details && action && motionMode);
        CHECK(cut->isVisible() && motion->isVisible() && cut->mapTo(dialog,QPoint()).y()<motion->mapTo(dialog,QPoint()).y());
        CHECK(motionMode->currentIndex()==0);
        CHECK(apply->isEnabled() && add->isVisible() && remove->isVisible());
        // Pop open the optional motion controls at a compact window size.
        // Marker buttons and the scissors must still be visible, not clipped
        // or pushed out by the details panel or selected time readout.
        const auto initialSize=dialog->size();
        dialog->resize(760,560);
        auto contained=[&]{
            if (!editorControlsContained(*dialog)) return false;
            const bool usable = add->isVisible() && remove->isVisible() && action->isVisible()
                && apply->isVisible() && cut->width()>500 && dialog->width()<=900;
            if (!usable) qCritical() << "Compact editor geometry:" << dialog->size()
                << "minimum" << dialog->minimumSizeHint() << "timeline" << cut->size()
                << "marker / remove / action / apply visibility" << add->isVisible() << remove->isVisible()
                << action->isVisible() << apply->isVisible();
            return usable;
        };
        CHECK(contained());
        CHECK(add->mapTo(dialog,QPoint()).y()==remove->mapTo(dialog,QPoint()).y());
        details->click();
        CHECK(motionMode->isVisible() && contained());
        CHECK(motionMode->mapTo(dialog,QPoint()).y()>details->mapTo(dialog,QPoint()).y());
        details->click();
        CHECK(!motionMode->isVisible() && contained());
        // A larger font should not force the principal marker toolbar out of
        // a compact window. Keep the same check, including the optional controls.
        const auto baseFont = dialog->font();
        for (const qreal scale : {1.25, 1.5}) {
            auto font=baseFont;
            if (font.pointSizeF()>0) font.setPointSizeF(font.pointSizeF()*scale);
            else font.setPixelSize(qMax(1,qRound(font.pixelSize()*scale)));
            dialog->setFont(font);
            dialog->resize(760,560);
            CHECK(contained());
            details->click();
            CHECK(motionMode->isVisible() && contained());
            details->click();
            CHECK(!motionMode->isVisible() && contained());
        }
        dialog->setFont(baseFont);
        dialog->resize(initialSize);
        QApplication::processEvents();
        auto drag=[](QWidget* track,double from,double to) {
            for(auto type:{QEvent::MouseButtonPress,QEvent::MouseMove,QEvent::MouseButtonRelease}) {
                QPointF pos(6+(track->width()-12)*(type==QEvent::MouseButtonPress?from:to),17);
                QMouseEvent event(type,pos,track->mapToGlobal(pos),type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,
                    type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,Qt::NoModifier);
                QApplication::sendEvent(track,&event);
            }
        };
        // The automatic track is display-only until the user explicitly
        // selects manual motion; accidental drags must not alter export.
        drag(motion,.15,.25);
        CHECK(motionMode->currentIndex()==0);
        auto click=[&](double at){drag(cut,at,at);};
        auto key=[&](int code, Qt::KeyboardModifiers modifiers=Qt::NoModifier) {
            // Activate the registered shortcut by sending a real Qt key event.
            QKeyEvent press(QEvent::KeyPress,code,modifiers,QString(QChar(code)));
            QApplication::sendEvent(dialog,&press);
            QKeyEvent release(QEvent::KeyRelease,code,modifiers);
            QApplication::sendEvent(dialog,&release);
            QApplication::processEvents();
        };
        click(.1);add->click();CHECK(remove->isEnabled());
        click(.4);key(Qt::Key_M);CHECK(remove->isEnabled());
        key(Qt::Key_D);CHECK(action->text()=="Keep fragment (S)");
        key(Qt::Key_S);CHECK(action->text()=="Cut fragment (D)");
        key(Qt::Key_D);CHECK(action->text()=="Keep fragment (S)");
        click(.6);add->click();click(.9);add->click();action->click();
        CHECK(action->text()=="Keep fragment (S)");
        auto* zoom=dialog->findChild<QSlider*>();CHECK(zoom && zoom->maximum()>=4);
        zoom->setValue(0);
        const QPointF wheelAt(cut->width()/2.,17);
        QWheelEvent wheel(wheelAt,cut->mapToGlobal(wheelAt),QPoint(),QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(cut,&wheel);
        CHECK(zoom->value()==1);
        zoom->setValue(zoom->maximum());zoom->setValue(0);
        CHECK(apply->isEnabled() && motionMode->currentIndex()==0);
        // Space must always play/pause, even with a navigation button focused.
        auto* media=dialog->findChild<QMediaPlayer*>();CHECK(media && media->audioOutput() && media->videoSink());
        int rendered=0;
        QObject frameObserver;
        QObject::connect(media->videoSink(), &QVideoSink::videoFrameChanged, &frameObserver, [&](const QVideoFrame& frame){if(frame.isValid())++rendered;});
        click(.1);
        key(Qt::Key_Space);
        QElapsedTimer elapsed;elapsed.start();
        while(elapsed.elapsed()<2500 && !(media->playbackState()==QMediaPlayer::PlayingState && media->position()>500 && rendered>=2 && media->hasAudio())) {
            QEventLoop wait; QTimer::singleShot(50,&wait,&QEventLoop::quit); wait.exec();
            if(media->error()!=QMediaPlayer::NoError)break;
        }
        if (!(media->playbackState()==QMediaPlayer::PlayingState && media->position()>500 && rendered>=2 && media->hasAudio()))
            qCritical() << "Playback failed: state" << media->playbackState()
                        << "status" << media->mediaStatus() << "ms" << media->position()
                        << "rendered" << rendered << "audio" << media->hasAudio()
                        << "video" << media->hasVideo() << "error" << media->errorString();
        CHECK(media->playbackState()==QMediaPlayer::PlayingState && media->position()>500 && rendered>=2 && media->hasAudio());
        key(Qt::Key_Space);
        CHECK(media->playbackState()!=QMediaPlayer::PlayingState);
        CHECK(dialog->grab().save(QDir(captureDir).filePath("editor.png")));
        details->click();motionMode->setCurrentIndex(1);
        drag(motion,.15,.25);
        CHECK(apply->isEnabled());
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
    QJsonObject originalRegions;
    const auto saved=MotionMap::loadReview(map,MotionMap::identity(source,4000000),&originalRegions);
    CHECK(saved.cutMode==MotionMap::CutMode::Exclude && saved.output.size()==2 && saved.editMarkers.size()==4);
    CHECK(!saved.automatic && saved.motion.size()==1);
    // Opening an equivalent legacy keep-list must show the exact same cuts.
    auto legacy=saved;
    legacy.output=MotionMap::keptRanges(saved,4000000);
    legacy.cutMode=MotionMap::CutMode::KeepOnly;
    CHECK(MotionMap::saveReview(map,MotionMap::identity(source,4000000),originalRegions,legacy));
    watchdog.start(5000);
    QTimer::singleShot(50,&watchdog,[&]{
        auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if(!dialog)return;
        for(auto* button:dialog->findChildren<QPushButton*>()) {
            if(button->text()=="Save and apply (Ctrl+S)") { button->click(); return; }
        }
        dialog->reject();
    });
    CHECK(runMotionReview(nullptr,source,{},map,{},report));
    auto reopened=MotionMap::loadReview(map,MotionMap::identity(source,4000000));
    CHECK(reopened.cutMode==MotionMap::CutMode::Exclude && reopened.output==saved.output && reopened.editMarkers==saved.editMarkers);
    return true;
}
