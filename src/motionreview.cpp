#include "uilanguage.h"
#include "motionreview.h"
#include "editmarksdialog.h"
#include "editortimeline.h"
#include "editorpreview.h"
#include "editortransport.h"
#include "editormotionscan.h"
#include "editorwidgets.h"
#include "editorhotkeys.h"
#include <QScrollBar>
#include <QSlider>
#include "motionmap.h"
#include "hardwaredecoder.h"
#include "screenanalysis.h"
#include "cornerpreview.h"
#include <QCoreApplication>
#include <QImage>
#include <QIcon>
#include <QPixmap>
#include <cmath>

#include <QAction>
#include <QApplication>
#include <QMediaPlayer>
#include <QAudioOutput>
#include <QVideoSink>
#include <QVideoFrame>
#include <QUrl>
#include <QKeyEvent>
#include <QCheckBox>
#include <QDesktopServices>
#include <QLineEdit>
#include <QRadioButton>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QPolygon>
#include <QProgressDialog>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

using namespace Editor;

namespace {
std::optional<Range> editRange(QWidget* parent, const QString& title, Range initial, Time duration, Time playhead)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto* layout = new QFormLayout(&dialog);
    auto timeInput = [&](const QString& label, Time value) {
        auto* row = new QHBoxLayout;
        auto* input = new QDoubleSpinBox(&dialog);
        input->setDecimals(6);
        input->setRange(0, double(duration) / second);
        input->setValue(double(value) / second);
        input->setSingleStep(0.01);
        input->setSuffix(UILanguage::text(" s"));
        row->addWidget(input, 1);
        auto* here = new QPushButton(UILanguage::text("Use playhead"), &dialog);
        row->addWidget(here);
        QObject::connect(here, &QPushButton::clicked, &dialog, [=] { input->setValue(double(playhead) / second); });
        layout->addRow(label, row);
        return input;
    };
    auto* start = timeInput(UILanguage::russian() ? UILanguage::text("Range start") : QStringLiteral("Start"), initial.start);
    auto* end = timeInput(UILanguage::russian() ? UILanguage::text("Range end") : QStringLiteral("End"), initial.end);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (end->value() <= start->value()) {
            QMessageBox::information(&dialog, title, UILanguage::text("End must be later than start."));
            return;
        }
        dialog.accept();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return {};
    return Range{std::llround(start->value() * second), std::llround(end->value() * second)};
}


}

bool runMotionReview(QWidget* parent, const QString& source, const AnalysisRegions& regions,
                     const QString& suggestedMap, const QString& fallbackMap,
                     const QString& captureReport)
{
    HardwareDecoder probe;
    qint64 durationUs = 0;
    if (!QFileInfo(source).isFile() || !probe.openVideo(source.toUtf8().toStdString(), false, false) ||
        !probe.motionVideoSpan(durationUs) || durationUs <= 0) {
        QMessageBox::warning(parent, UILanguage::text("Motion Review"), UILanguage::text("Cannot establish the source video duration."));
        return false;
    }
    const Time duration = durationUs;
    const auto info = probe.getVideoInfo();
    const auto keyframes=probe.indexedKeyframeTimes();
    const QSize frameSize(info.width, info.height);
    probe.close();

    AnalysisRegions mapped;
    try {
        mapped = regions.toFrameSize(frameSize);
    } catch (const std::exception& error) {
        QMessageBox::warning(parent, UILanguage::text("Motion Review"), UILanguage::message(QString::fromUtf8(error.what())));
        return false;
    }
    const auto sourceId = MotionMap::identity(source, duration);
    const auto roi = MotionMap::regionObject(mapped);
    MotionMap::Review review;
    review.frameSize = frameSize;

    QDialog dialog(parent);
    dialog.setWindowTitle(UILanguage::text("Video Editor — ") + QFileInfo(source).fileName());
    dialog.resize(970, 690);
    Widgets controls(dialog, frameSize, duration, review);
    auto* video=controls.video;
    auto* controlPanel=controls.controlPanel;
    auto* play=controls.play;
    auto* pauseBtn=controls.pause;
    auto* back=controls.back;
    auto* forward=controls.forward;
    auto* timeLabel=controls.timeLabel;
    auto* visibleTimes=controls.visibleTimes;
    auto* zoom=controls.zoom;
    const auto& spans=controls.spans;
    auto* pan=controls.pan;
    auto* tracks=controls.tracks;
    auto* cutStatus=controls.cutStatus;
    auto* importMarks=controls.importMarks;
    auto* saveMarks=controls.saveMarks;
    auto* resetMarks=controls.resetMarks;
    auto* cutTrack=controls.cutTrack;
    auto* previous=controls.previous;
    auto* next=controls.next;
    auto* addMarker=controls.addMarker;
    auto* deleteMarker=controls.deleteMarker;
    auto* selectionLabel=controls.selectionLabel;
    auto* fragmentAction=controls.fragmentAction;
    auto* markerHelp=controls.markerHelp;
    auto* motionStatus=controls.motionStatus;
    auto* motionMode=controls.motionMode;
    auto* scan=controls.scan;
    auto* motionActions=controls.motionActions;
    auto* motionTrack=controls.motionTrack;
    auto* freezePanel=controls.freezePanel;
    auto* freezeEnabled=controls.freezeEnabled;
    auto* freezeList=controls.freezeList;
    auto* freezeAdd=controls.freezeAdd;
    auto* freezeActions=controls.freezeActions;
    auto* drawingPanel=controls.drawingPanel;
    auto* finishDrawing=controls.finishDrawing;
    auto* cancelDrawing=controls.cancelDrawing;
    auto* advanced=controls.advanced;
    auto* saveVideo=controls.saveVideo;
    auto* status=controls.status;
    auto* buttons=controls.buttons;
    auto* apply=controls.apply;


    Time position = 0;
    Transport transport(&dialog, source, frameSize, duration, review);
    pauseBtn->setEnabled(false);
    transport.stateChanged = [&](bool playing) {
        play->setEnabled(!playing);
        pauseBtn->setEnabled(playing);
    };
    auto stopPlayback = [&] { transport.pause(); };
    struct Drawing {
        Range range;
        int replace;
    };
    std::optional<Drawing> drawing;
    Preview preview(source, frameSize, [&](QImage image, const std::vector<MotionMap::Freeze>& visible) {
        if(!transport.active())video->present(image, visible);
    });

    Time span = duration, firstVisible = 0;
    auto showWindow = [&](Time start) {
        firstVisible = std::clamp<Time>(start, 0, duration - span);
        const Time last = firstVisible + span;
        cutTrack->setWindow(firstVisible, last);
        motionTrack->setWindow(firstVisible, last);
        visibleTimes->setText(span == duration ? QString() : rangeLabel({firstVisible, last}));
        const QSignalBlocker block(pan);
        pan->setVisible(span < duration);
        if (span < duration) {
            // Map the whole source into the scrollbar even for multi-hour recordings.
            pan->setRange(0, 10000000);
            auto page = qRound(10000000.0 * double(span) / double(duration));
            pan->setPageStep(std::max(1, page));
            pan->setSingleStep(std::max(1, page / 10));
            pan->setValue(qRound(10000000.0 * double(firstVisible) / double(duration - span)));
        }
    };
    QObject::connect(zoom, &QSlider::valueChanged, &dialog, [&](int index) {
        if (index < 0 || index >= int(spans.size())) return;
        span = std::min(duration, spans[index]);
        showWindow(position - span / 2);
    });
    auto wheelZoom=[&](Time anchor,double fraction,int steps){
        const int index=std::clamp(zoom->value()+steps,0,zoom->maximum());
        if(index==zoom->value())return;
        const QSignalBlocker block(zoom);
        zoom->setValue(index);span=spans[index];
        showWindow(anchor-std::llround(span*fraction));
    };
    cutTrack->zoomAt=wheelZoom;motionTrack->zoomAt=wheelZoom;
    QObject::connect(pan, &QScrollBar::valueChanged, &dialog, [&](int value) {
        stopPlayback();
        showWindow(std::llround(double(value) * double(duration - span) / 10000000.0));
    });
    auto updatePosition = [&](Time time) {
        position = std::clamp<Time>(time, 0, duration);
        if (position < firstVisible || position > firstVisible + span) showWindow(position - span / 2);
        timeLabel->setText(stamp(position) + " / " + stamp(duration));
        cutTrack->position(position);
        motionTrack->position(position);
    };
    auto seek = [&](Time time) {
        updatePosition(time);
        std::vector<MotionMap::Freeze> visible;
        if (review.freezeEnabled && !drawing) {
            for (const auto& freeze : review.freezes)
                if (position >= freeze.range.start && position < freeze.range.end) visible.push_back(freeze);
        }
        preview.seek(std::min(position, duration - 1), std::move(visible));
    };
    // Only display the analysis of this source and these masks. The report
    // remains read-only. Switching modes never silently rewrites manual marks.
    std::optional<std::vector<Range>> automaticRanges;
    QJsonArray analysisMasks;
    if (!captureReport.isEmpty()) {
        QFile file(captureReport);
        if (file.open(QIODevice::ReadOnly)) {
            const auto data=QJsonDocument::fromJson(file.readAll()).object();
            if (data.value("version").toInt()==1 && data.value("origin").toString()=="automatic"
                && data.value("source").toObject()==sourceId && data.value("analysisRegions").toObject()==roi
                && data.value("freezeMasks").isArray()) {
                try {
                    analysisMasks=data.value("freezeMasks").toArray();
                    automaticRanges=MotionMap::Detail::decodeRanges(data.value("intervals"),duration);
                } catch (const std::exception&) { /* Ignore invalid optional reports. */ }
            }
        }
    }
    auto selectionKept=[&]{
        if(!cutTrack->chosen)return false;
        const auto kept=MotionMap::keptRanges(review,duration);const auto selected=*cutTrack->chosen;
        return std::any_of(kept.begin(),kept.end(),[&](Range r){return selected.start>=r.start && selected.end<=r.end;});
    };
    auto refreshSelection=[&] {
        fragmentAction->setEnabled(cutTrack->chosen.has_value() && !drawing);
        freezeAdd->setEnabled(cutTrack->chosen.has_value() && !drawing);
        const bool cut=cutTrack->chosen && !selectionKept();
        fragmentAction->setText(UILanguage::text(cut ? "Keep fragment (S)" : "Cut fragment (D)"));
        fragmentAction->setToolTip(UILanguage::text(cut ? "Mark fragment to keep (S)" : "Mark fragment to cut (D)"));
        fragmentAction->setStyleSheet(cut ? QStringLiteral("QPushButton { background-color: #9e4145; color: white; }") : QString());
        deleteMarker->setEnabled(cutTrack->picked && *cutTrack->picked>0 && *cutTrack->picked<duration);
        selectionLabel->setText(cutTrack->chosen ? UILanguage::text("Selected: %1").arg(rangeLabel(*cutTrack->chosen)) : UILanguage::text("Green: keep · Red: cut"));
    };
    auto refresh = [&] {
        const auto kept = MotionMap::keptRanges(review, duration);
        cutTrack->display(kept);
        const bool current=automaticRanges && analysisMasks==MotionMap::activeMasks(review);
        if (review.automatic) motionTrack->display(current ? *automaticRanges : std::vector<Range>{},false);
        else motionTrack->display(review.motion);
        if (kept.empty()) cutStatus->setText(UILanguage::text("No video selected"));
        else if (kept.size() == 1 && kept.front() == Range{0, duration}) cutStatus->setText(UILanguage::text("Whole video"));
        else cutStatus->setText(UILanguage::text("%1 fragments to keep").arg(qulonglong(kept.size())));
        if (review.automatic) motionStatus->setText(current
            ? UILanguage::text("%1 detected at last export").arg(qulonglong(automaticRanges->size()))
            : UILanguage::text("Detect during export"));
        else if (review.motion.empty()) motionStatus->setText(UILanguage::text("Changes only"));
        else motionStatus->setText(UILanguage::text("%1 marked").arg(qulonglong(review.motion.size())));
        cutStatus->setToolTip(UILanguage::text("Green ranges appear in the final video, in source order, with their audio."));
        motionStatus->setToolTip(UILanguage::text("Blue ranges keep the original moving image when they intersect the kept video."));
        saveMarks->setEnabled((!review.output.empty() || !review.editMarkers.empty()) && !kept.empty());
        resetMarks->setEnabled(!review.output.empty() || !review.editMarkers.empty());
        refreshSelection();
        apply->setEnabled(!kept.empty() && !drawing);
    };
    auto refreshFreezes = [&](int selected) {
        const QSignalBlocker block(freezeEnabled);
        freezeEnabled->setChecked(review.freezeEnabled);
        freezeList->clear();
        for (const auto& freeze : review.freezes) freezeList->addItem(rangeLabel(freeze.range));
        if (review.freezes.empty()) freezeList->addItem(UILanguage::text("No frozen areas"));
        else freezeList->setCurrentIndex(std::clamp(selected, 0, int(review.freezes.size()) - 1));
        freezeList->setVisible(!review.freezes.empty());
        freezeActions->setVisible(!review.freezes.empty());
        freezeEnabled->setVisible(!review.freezes.empty());
        refresh();
    };
    auto refreshModes = [&] {
        const QSignalBlocker motionBlock(motionMode);
        motionMode->setCurrentIndex(review.automatic ? 0 : 1);
        refresh();
    };
    const auto marksDir = QFileInfo(captureReport.isEmpty() ? source : captureReport).absolutePath();
    struct CutEdit { std::vector<Range> output; std::vector<Time> points; };
    std::vector<CutEdit> undo,redo;
    auto snapshot=[&]{return CutEdit{review.output,review.editMarkers};};
    auto checkpoint=[&]{undo.push_back(snapshot());if(undo.size()>100)undo.erase(undo.begin());redo.clear();};
    auto restore=[&](std::vector<CutEdit>& from,std::vector<CutEdit>& to) {
        if(from.empty())return;
        to.push_back(snapshot());auto edit=std::move(from.back());from.pop_back();
        review.output=std::move(edit.output);review.editMarkers=std::move(edit.points);
        cutTrack->clearChoice();refreshModes();
    };
    cutTrack->beforeEdit=checkpoint;
    cutTrack->selectionChanged=refreshSelection;
    auto replaceCuts = [&](std::vector<Range> marks, bool keep, std::vector<Time> points = {}) {
        checkpoint();
        review.editMarkers = std::move(points);
        cutTrack->clearChoice();
        review.output = keep ? EditSegments::complement(marks, duration) : std::move(marks);
        review.cutMode = MotionMap::CutMode::Exclude;
        cutTrack->select(-1);
        refreshModes();
    };
    QObject::connect(importMarks, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        if (auto result = EditMarks::importDialog(&dialog, marksDir, duration, source)) {
            const Time first = result->marks.empty() ? 0 : result->marks.front().start;
            replaceCuts(std::move(result->marks), result->keep, std::move(result->markers));
            seek(first);
        }
    });
    QObject::connect(saveMarks, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        EditMarks::saveDialog(&dialog, marksDir, source, review.output,
                              false, duration, review.editMarkers);
    });
    QObject::connect(resetMarks, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        replaceCuts({}, false);
    });
    cutTrack->seek = [&](Time t){stopPlayback();seek(t);};
    motionTrack->seek = cutTrack->seek;
    cutTrack->changed = refresh;
    motionTrack->changed = [&] {
        review.automatic = false;
        refreshModes();
    };
    QObject::connect(motionMode, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        review.automatic = index == 0;
        refresh();
    });

    transport.positionChanged = updatePosition;
    transport.display = [&](QImage image, const std::vector<MotionMap::Freeze>& visible) { video->present(image, visible); };
    transport.ended = [&] { seek(duration); };
    transport.error = [&](const QString& error) { status->setText(UILanguage::text("Playback error: %1").arg(error)); };
    auto togglePlayback = [&] {
        if (drawing) return;
        if (transport.active()) { stopPlayback(); seek(position); return; }
        if (position == duration) seek(0);
        transport.play(position);
    };
    auto step = [&](Time distance) {
        if (!drawing) {stopPlayback();seek(std::clamp(position + distance, Time(0), Time(duration)));}
    };
    auto startPlayback = [&] {
        if (drawing || transport.active()) return;
        if (position == duration) seek(0);
        transport.play(position);
    };
    auto pausePlayback = [&] {
        if (!transport.active()) return;
        stopPlayback();
        seek(position);
    };
    QObject::connect(play, &QPushButton::clicked, &dialog, startPlayback);
    QObject::connect(pauseBtn, &QPushButton::clicked, &dialog, pausePlayback);
    const Time frameStep=info.frameRate>0 ? std::max<Time>(1,std::llround(second/info.frameRate)) : 33333;
    auto jumpFrame=[&](bool next) {
        if(drawing)return;
        if(keyframes.size()<2){step(next?frameStep:-frameStep);return;}
        if(next) {
            const auto i=std::upper_bound(keyframes.begin(),keyframes.end(),position);
            if(i!=keyframes.end())step(*i-position);else step(duration-position);
        } else {
            const auto i=std::lower_bound(keyframes.begin(),keyframes.end(),position);
            if(i!=keyframes.begin())step(*std::prev(i)-position);else step(-position);
        }
    };
    QObject::connect(back, &QPushButton::clicked, &dialog, [&] { jumpFrame(false); });
    QObject::connect(forward, &QPushButton::clicked, &dialog, [&] { jumpFrame(true); });
    auto prevMark=[&]{if(!drawing){stopPlayback();cutTrack->jump(false);}};
    auto nextMark=[&]{if(!drawing){stopPlayback();cutTrack->jump(true);}};
    QObject::connect(previous, &QPushButton::clicked, &dialog, prevMark);
    QObject::connect(next, &QPushButton::clicked, &dialog, nextMark);
    auto markHere=[&]{if(!drawing){stopPlayback();cutTrack->addPoint(position);}};
    auto eraseHere=[&]{if(!drawing){stopPlayback();cutTrack->erasePoint();}};
    auto setKept=[&](bool keep){
        if(drawing || !cutTrack->chosen)return;
        stopPlayback();cutTrack->setFragment(!keep);
    };
    cutTrack->setKept=setKept;
    QObject::connect(fragmentAction,&QPushButton::clicked,&dialog,[&]{setKept(!selectionKept());});
    QObject::connect(addMarker,&QPushButton::clicked,&dialog,markHere);
    QObject::connect(deleteMarker,&QPushButton::clicked,&dialog,eraseHere);
    auto openSaveDialog = [&](bool selectedOnly) {
        stopPlayback();
        if (drawing) return;
        QDialog saveDlg(&dialog);
        saveDlg.setWindowTitle(UILanguage::text("Save video"));
        auto* form = new QVBoxLayout(&saveDlg);
        auto* pathRow = new QHBoxLayout;
        QSettings settings(SettingsStore::filePath(), QSettings::IniFormat);
        const QString defaultDir = settings.value("export/editorOutputDir", marksDir).toString();
        const QString baseName = QFileInfo(source).completeBaseName() + (selectedOnly ? "_fragment" : "_edited");
        auto* formatBox = new QComboBox(&saveDlg);
        formatBox->addItem(UILanguage::text("MP4 (*.mp4)"), QStringLiteral("mp4"));
        formatBox->addItem(UILanguage::text("MKV (*.mkv)"), QStringLiteral("mkv"));
        const QString savedExt = settings.value("export/editorFormat", "mp4").toString();
        formatBox->setCurrentIndex(savedExt == "mkv" ? 1 : 0);
        auto* pathEdit = new QLineEdit(QDir(defaultDir).filePath(baseName + "." + formatBox->currentData().toString()), &saveDlg);
        auto* browseBtn = new QPushButton(UILanguage::text("Browse"), &saveDlg);
        pathRow->addWidget(new QLabel(UILanguage::text("Output file:"), &saveDlg));
        pathRow->addWidget(pathEdit, 1);
        pathRow->addWidget(browseBtn);
        form->addLayout(pathRow);
        auto* fmtRow = new QHBoxLayout;
        fmtRow->addWidget(new QLabel(UILanguage::text("Format:"), &saveDlg));
        fmtRow->addWidget(formatBox);
        fmtRow->addStretch();
        form->addLayout(fmtRow);
        auto* openFolder = new QCheckBox(UILanguage::text("Open folder with output file"), &saveDlg);
        openFolder->setChecked(settings.value("export/editorOpenFolder", true).toBool());
        auto* splitKept = new QCheckBox(UILanguage::text("Save kept fragments separately"), &saveDlg);
        splitKept->setChecked(settings.value("export/editorSplitKept", false).toBool());
        auto* splitCut = new QCheckBox(UILanguage::text("Save cut fragments separately"), &saveDlg);
        splitCut->setChecked(settings.value("export/editorSplitCut", false).toBool());
        form->addWidget(openFolder);
        form->addWidget(splitKept);
        form->addWidget(splitCut);
        auto* frameAccurate = new QRadioButton(UILanguage::text("Frame-accurate cut (default)"), &saveDlg);
        auto* keyframeOnly = new QRadioButton(UILanguage::text("Keyframe-only cut (faster)"), &saveDlg);
        const bool frameAccDefault = settings.value("export/editorFrameAccurate", true).toBool();
        frameAccurate->setChecked(frameAccDefault);
        keyframeOnly->setChecked(!frameAccDefault);
        form->addWidget(frameAccurate);
        form->addWidget(keyframeOnly);
        auto* dlgButtons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &saveDlg);
        form->addWidget(dlgButtons);
        QObject::connect(formatBox, &QComboBox::currentIndexChanged, &saveDlg, [&] {
            const QString ext = formatBox->currentData().toString();
            const QFileInfo fi(pathEdit->text());
            pathEdit->setText(fi.dir().filePath(fi.completeBaseName() + "." + ext));
        });
        QObject::connect(browseBtn, &QPushButton::clicked, &saveDlg, [&] {
            const QString filter = formatBox->currentData().toString() == "mkv"
                ? UILanguage::text("MKV video (*.mkv)") : UILanguage::text("MP4 video (*.mp4)");
            const QString chosen = QFileDialog::getSaveFileName(&saveDlg, UILanguage::text("Save video"), pathEdit->text(), filter);
            if (!chosen.isEmpty()) pathEdit->setText(chosen);
        });
        QObject::connect(dlgButtons, &QDialogButtonBox::accepted, &saveDlg, &QDialog::accept);
        QObject::connect(dlgButtons, &QDialogButtonBox::rejected, &saveDlg, &QDialog::reject);
        if (saveDlg.exec() != QDialog::Accepted) return;
        const QString outPath = pathEdit->text().trimmed();
        if (outPath.isEmpty()) return;
        settings.setValue("export/editorOutputDir", QFileInfo(outPath).absolutePath());
        settings.setValue("export/editorFormat", formatBox->currentData().toString());
        settings.setValue("export/editorOpenFolder", openFolder->isChecked());
        settings.setValue("export/editorSplitKept", splitKept->isChecked());
        settings.setValue("export/editorSplitCut", splitCut->isChecked());
        settings.setValue("export/editorFrameAccurate", frameAccurate->isChecked());
        SettingsStore::sync(settings);
        // Save the current review edits so they are ready for export.
        MotionMap::saveReview(suggestedMap, sourceId, roi, review);
        if (openFolder->isChecked()) {
            const QString outDir = QFileInfo(outPath).absolutePath();
            if (QDir(outDir).exists()) QDesktopServices::openUrl(QUrl::fromLocalFile(outDir));
        }
        status->setText(UILanguage::text("Export settings saved. Click Apply and run Start to export the video."));
    };
    QObject::connect(saveVideo, &QPushButton::clicked, &dialog, [&] { openSaveDialog(false); });

    bool allCollapsed = false;
    cutTrack->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(cutTrack,&QWidget::customContextMenuRequested,&dialog,[&](QPoint at){
        cutTrack->selectAtPixel(at.x());
        QMenu menu(&dialog);
        auto* saveSel=menu.addAction(UILanguage::text("Save selected fragment as…"));
        auto* saveAll=menu.addAction(UILanguage::text("Save all fragments as…"));
        menu.addSeparator();
        auto* add=menu.addAction(UILanguage::text("Add marker (M)"));
        auto* del=menu.addAction(UILanguage::text("Delete marker(s)"));
        auto* delAll=menu.addAction(UILanguage::text("Delete all markers"));
        menu.addSeparator();
        auto* keep=menu.addAction(UILanguage::text("Mark fragment to keep"));
        auto* cut=menu.addAction(UILanguage::text("Mark fragment to cut"));
        auto* invert=menu.addAction(UILanguage::text("Invert fragments on timeline"));
        menu.addSeparator();
        auto* silence=menu.addAction(UILanguage::text("Set audio silence"));
        silence->setEnabled(false);
        silence->setToolTip(UILanguage::text("Audio silence export will be added in a follow-up update."));
        menu.addSeparator();
        auto* collapseOne=menu.addAction(UILanguage::text("Collapse selected fragment"));
        auto* toggleAll=menu.addAction(UILanguage::text(allCollapsed ? "Expand all selected fragments" : "Collapse all selected fragments"));
        saveSel->setEnabled(cutTrack->chosen.has_value());
        del->setEnabled(deleteMarker->isEnabled());
        delAll->setEnabled(!review.editMarkers.empty() || !review.output.empty());
        keep->setEnabled(cutTrack->chosen.has_value());
        cut->setEnabled(keep->isEnabled());
        collapseOne->setEnabled(cutTrack->chosen.has_value());
        auto* action=menu.exec(cutTrack->mapToGlobal(at));
        if(action==saveSel) openSaveDialog(true);
        else if(action==saveAll) openSaveDialog(false);
        else if(action==add) markHere();
        else if(action==del) eraseHere();
        else if(action==delAll) { stopPlayback(); cutTrack->clearAllMarkers(); }
        else if(action==keep) setKept(true);
        else if(action==cut) setKept(false);
        else if(action==invert) { stopPlayback(); cutTrack->invertFragments(); }
        else if(action==collapseOne) { allCollapsed = false; status->setText(UILanguage::text("Fragment collapse view toggled.")); }
        else if(action==toggleAll) { allCollapsed = !allCollapsed; }
    });
    HotkeyConfig hotkeyConfig;
    auto showKeys=[&]{
        stopPlayback();
        QMessageBox::information(&dialog,UILanguage::text("Keyboard shortcuts"),
            hotkeyConfig.helpText() + QStringLiteral("\n\n") +
            UILanguage::text("Config file: %1").arg(HotkeyConfig::filePath()));
    };
    QObject::connect(markerHelp,&QPushButton::clicked,&dialog,showKeys);
    Hotkeys hotkeys(dialog);
    auto bindId = [&](const QString& id, const std::function<void()>& action, bool repeat=false) {
        const auto seq = hotkeyConfig.sequence(id);
        if (!seq.isEmpty()) hotkeys.bind(seq, action, repeat);
    };
    auto shortcut = [&](const QKeySequence& key, const std::function<void()>& action, bool repeat=false) {
        hotkeys.bind(key, action, repeat);
    };
    bindId("toggle_play", togglePlayback);
    bindId("play", startPlayback);
    bindId("pause", pausePlayback);
    bindId("next_marker", nextMark, true);
    bindId("prev_marker", prevMark, true);
    bindId("prev_keyframe", [&] { jumpFrame(false); }, true);
    bindId("next_keyframe", [&] { jumpFrame(true); }, true);
    bindId("prev_frame", [&] { stopPlayback(); step(-frameStep); }, true);
    bindId("next_frame", [&] { stopPlayback(); step(frameStep); }, true);
    bindId("add_marker", markHere);
    shortcut(0x042c, markHere); // Russian keyboard: physical M (Ь)
    bindId("delete_marker", eraseHere);
    bindId("cut_fragment", [&]{setKept(false);});
    shortcut(0x0412, [&]{setKept(false);}); // physical D (В)
    bindId("keep_fragment", [&]{setKept(true);});
    shortcut(0x042b, [&]{setKept(true);}); // physical S (Ы)
    bindId("start", [&]{if(!drawing){stopPlayback();seek(0);}});
    bindId("end", [&]{if(!drawing){stopPlayback();seek(duration);}});
    bindId("undo", [&]{if(!drawing)restore(undo,redo);});
    bindId("redo", [&]{if(!drawing)restore(redo,undo);});
    auto saveProject=[&]{if(!drawing && apply->isEnabled())apply->click();};
    bindId("save_apply", saveProject);
    shortcut(QKeySequence(int(Qt::CTRL) | 0x042b), saveProject);
    bindId("save_export", [&]{openSaveDialog(false);});
    bindId("help", showKeys);
    bindId("jump_back_10s", [&]{step(-10*second);}, true);
    bindId("jump_forward_10s", [&]{step(10*second);}, true);
    bindId("zoom_in", [&]{if(!drawing)zoom->setValue(zoom->value()+1);}, true);
    bindId("zoom_out", [&]{if(!drawing)zoom->setValue(zoom->value()-1);}, true);

    auto initialRange = [&] {
        const Time start = std::min(position, duration - 1);
        return Range{start, std::min(duration, start + 10 * second)};
    };
    auto configureRanges = [&](QPushButton* control, Timeline* timeline, const std::vector<Range>& ranges) {
        auto* menu = new QMenu(control);
        auto* add = menu->addAction(UILanguage::text("Add by time…"));
        auto* edit = menu->addAction(UILanguage::text("Edit selected bounds…"));
        auto* remove = menu->addAction(UILanguage::text("Remove selected range"));
        auto* clear = menu->addAction(UILanguage::text("Clear ranges"));
        clear->setVisible(timeline != cutTrack);
        control->setMenu(menu);
        const auto* rangeList = &ranges;
        QObject::connect(menu, &QMenu::aboutToShow, &dialog, [&, timeline, edit, remove, clear, rangeList] {
            edit->setEnabled(timeline->selectedRange().has_value());
            remove->setEnabled(timeline->selectedRange().has_value());
            clear->setEnabled(!rangeList->empty());
        });
        QObject::connect(add, &QAction::triggered, &dialog, [&, timeline] {
            stopPlayback();
            if (const auto range = editRange(&dialog, UILanguage::text("Add range"), initialRange(), duration, position))
                timeline->store(*range);
        });
        QObject::connect(edit, &QAction::triggered, &dialog, [&, timeline] {
            stopPlayback();
            if (const auto initial = timeline->selectedRange()) {
                const auto range = editRange(&dialog, UILanguage::text("Edit range bounds"), *initial, duration, position);
                if (range) timeline->store(*range, timeline->selected());
            }
        });
        QObject::connect(remove, &QAction::triggered, &dialog, [timeline] { timeline->remove(); });
        QObject::connect(clear, &QAction::triggered, &dialog, [&, timeline] {
            if (QMessageBox::question(&dialog, UILanguage::text("Clear ranges"), UILanguage::text("Remove all ranges on this timeline?")) == QMessageBox::Yes)
                timeline->clear();
        });
    };
    configureRanges(motionActions, motionTrack, review.motion);

    auto setDrawing = [&](bool active) {
        controlPanel->setEnabled(!active);
        tracks->setEnabled(!active);
        zoom->setEnabled(!active);
        pan->setEnabled(!active);
        freezePanel->setVisible(!active);
        advanced->setEnabled(!active);
        drawingPanel->setVisible(active);
        finishDrawing->setEnabled(false);
        video->drawArea(active);
        refresh();
    };
    video->selectionChanged = [&] { finishDrawing->setEnabled(video->selection().isValid()); };
    auto beginDrawing = [&](Range range, int replace) {
        drawing = Drawing{range, replace};
        setDrawing(true);
        seek(range.start);
    };
    auto leaveDrawing = [&] {
        drawing.reset();
        setDrawing(false);
        refreshFreezes(freezeList->currentIndex());
        seek(position);
    };
    QObject::connect(freezeEnabled, &QCheckBox::toggled, &dialog, [&](bool enabled) {
        review.freezeEnabled = enabled;
        refresh();
        seek(position);
    });
    QObject::connect(freezeList, &QComboBox::activated, &dialog, [&](int index) {
        if (index >= 0 && index < int(review.freezes.size())) {
            stopPlayback();
            seek(review.freezes[index].range.start);
        }
    });
    QObject::connect(freezeAdd, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        const auto chosen=cutTrack->chosen;
        if(!chosen) {
            QMessageBox::information(&dialog,UILanguage::text("Freeze area interval"),UILanguage::text("First select a fragment on the final video timeline."));
            return;
        }
        beginDrawing(*chosen,-1);
    });
    QObject::connect(finishDrawing, &QPushButton::clicked, &dialog, [&] {
        const auto rect = video->selection();
        if (!drawing || !rect.isValid()) return;
        int selected = drawing->replace;
        const MotionMap::Freeze freeze{drawing->range, rect};
        if (selected < 0) {
            selected = int(review.freezes.size());
            review.freezes.push_back(freeze);
        } else {
            review.freezes[selected] = freeze;
        }
        review.freezeEnabled = true;
        leaveDrawing();
        refreshFreezes(selected);
    });
    QObject::connect(cancelDrawing, &QPushButton::clicked, &dialog, leaveDrawing);
    auto* freezeMenu = new QMenu(freezeActions);
    freezeActions->setMenu(freezeMenu);
    auto* editFreeze = freezeMenu->addAction(UILanguage::text("Edit interval…"));
    auto* redrawFreeze = freezeMenu->addAction(UILanguage::text("Redraw area"));
    auto* removeFreeze = freezeMenu->addAction(UILanguage::text("Remove area"));
    QObject::connect(editFreeze, &QAction::triggered, &dialog, [&] {
        const int index = freezeList->currentIndex();
        if (index < 0 || index >= int(review.freezes.size())) return;
        stopPlayback();
        auto& freeze = review.freezes[index];
        if (const auto range = editRange(&dialog, UILanguage::text("Freeze area interval"), freeze.range, duration, position)) {
            freeze.range = *range;
            refreshFreezes(index);
            seek(range->start);
        }
    });
    QObject::connect(redrawFreeze, &QAction::triggered, &dialog, [&] {
        const int index = freezeList->currentIndex();
        if (index < 0 || index >= int(review.freezes.size())) return;
        stopPlayback();
        beginDrawing(review.freezes[index].range, index);
    });
    QObject::connect(removeFreeze, &QAction::triggered, &dialog, [&] {
        const int index = freezeList->currentIndex();
        if (index < 0 || index >= int(review.freezes.size())) return;
        review.freezes.erase(review.freezes.begin() + index);
        refreshFreezes(index);
        seek(position);
    });

    double minimumStill = 0.65;
    int motionTolerance = 16;
    auto* options = new QMenu(advanced);
    advanced->setMenu(options);
    auto* detectionOptions = options->addAction(UILanguage::text("Motion detection settings…"));
    auto* importMotion = options->addAction(UILanguage::text("Import motion ranges…"));
    auto* exportMotion = options->addAction(UILanguage::text("Export motion ranges…"));
    QObject::connect(detectionOptions, &QAction::triggered, &dialog, [&] {
        stopPlayback();
        QDialog optionsDialog(&dialog);
        optionsDialog.setWindowTitle(UILanguage::text("Motion detection settings"));
        auto* form = new QFormLayout(&optionsDialog);
        auto* minimum = new QDoubleSpinBox(&optionsDialog);
        minimum->setRange(0.1, 5);
        minimum->setValue(minimumStill);
        minimum->setSuffix(UILanguage::text(" s"));
        form->addRow(UILanguage::text("Minimum duration of continuous video"), minimum);
        auto* tolerance = new QSpinBox(&optionsDialog);
        tolerance->setRange(1, 63);
        tolerance->setValue(motionTolerance);
        form->addRow(UILanguage::text("Motion tolerance"), tolerance);
        auto* ok = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &optionsDialog);
        form->addRow(ok);
        QObject::connect(ok, &QDialogButtonBox::accepted, &optionsDialog, &QDialog::accept);
        QObject::connect(ok, &QDialogButtonBox::rejected, &optionsDialog, &QDialog::reject);
        if (optionsDialog.exec() == QDialog::Accepted) {
            minimumStill = minimum->value();
            motionTolerance = tolerance->value();
        }
    });
    QObject::connect(importMotion, &QAction::triggered, &dialog, [&] {
        stopPlayback();
        const auto name = QFileDialog::getOpenFileName(&dialog, UILanguage::text("Import motion ranges"), suggestedMap,
                                                      UILanguage::text("Saved motion ranges (*.json)"));
        if (name.isEmpty()) return;
        try {
            QJsonObject oldRoi;
            auto ranges = MotionMap::load(name, sourceId, &oldRoi, false);
            if (oldRoi != roi && QMessageBox::question(&dialog, UILanguage::text("Changed analysis areas"),
                    UILanguage::text("Load the motion ranges for review with the current analysis areas?")) != QMessageBox::Yes)
                return;
            review.motion = std::move(ranges);
            review.automatic = false;
            motionTrack->select(-1);
                refreshModes();
            status->setText(UILanguage::text("Motion ranges imported."));
        } catch (const std::exception& error) {
            QMessageBox::warning(&dialog, UILanguage::text("Import motion ranges"), UILanguage::message(QString::fromUtf8(error.what())));
        }
    });
    QObject::connect(exportMotion, &QAction::triggered, &dialog, [&] {
        stopPlayback();
        if (review.automatic) {
            QMessageBox::information(&dialog, UILanguage::text("Export motion ranges"),
                UILanguage::text("Switch Original motion to Use marked ranges to export a manual motion map."));
            return;
        }
        const auto path = QFileDialog::getSaveFileName(&dialog, UILanguage::text("Export motion ranges"), suggestedMap,
                                                       UILanguage::text("Saved motion ranges (*.json)"));
        if (path.isEmpty()) return;
        const QString base = QFileInfo(path).fileName();
        if (base != "motion-intervals.json" && !base.endsWith(".motion-intervals.json")) {
            QMessageBox::warning(&dialog, UILanguage::text("Export motion ranges"),
                                 UILanguage::text("Use motion-intervals.json or a name ending in .motion-intervals.json."));
            return;
        }
        if (MotionMap::identity(source, duration) != sourceId || !MotionMap::save(path, sourceId, roi, review.motion))
            QMessageBox::warning(&dialog, UILanguage::text("Export motion ranges"), UILanguage::text("Cannot export the motion ranges. Check the source and destination."));
    });
    QObject::connect(scan, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        if (!review.motion.empty() && QMessageBox::question(&dialog, UILanguage::text("Find motion"),
                UILanguage::text("Replace the marked motion ranges with new suggestions?")) != QMessageBox::Yes)
            return;
        QString error;
        std::vector<Range> found;
        if (!autoScan(&dialog, source, mapped, duration, std::llround(minimumStill * second), motionTolerance, review, found, error)) {
            status->setText(UILanguage::message(error));
            return;
        }
        review.motion = std::move(found);
        review.automatic = false;
        motionTrack->select(-1);
        refreshModes();
        status->setText(UILanguage::text("Inspect the suggested ranges before applying."));
    });

    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(apply, &QPushButton::clicked, &dialog, [&] {
        stopPlayback();
        if (drawing || MotionMap::keptRanges(review, duration).empty()) return;
        if (MotionMap::identity(source, duration) != sourceId) {
            QMessageBox::warning(&dialog, UILanguage::text("Motion Review"), UILanguage::text("The source changed. Reopen Motion Review before applying."));
            return;
        }
        if (!MotionMap::saveReview(suggestedMap, sourceId, roi, review)) {
            QMessageBox::warning(&dialog, UILanguage::text("Motion Review"), UILanguage::text("Cannot save the review for this video."));
            return;
        }
        dialog.accept();
    });

    const auto exists = [](const QString& name) {
        return !name.isEmpty() && (QFileInfo::exists(MotionMap::reviewPath(name)) || QFileInfo::exists(name));
    };
    const bool hasSourceReview = QFileInfo::exists(MotionMap::reviewPath(suggestedMap));
    const auto saved = hasSourceReview || !exists(fallbackMap) ? suggestedMap : fallbackMap;
    if (exists(saved)) {
        try {
            QJsonObject oldRoi;
            auto stored = MotionMap::loadReview(saved, sourceId, &oldRoi, false);
            if (!stored.frameSize.isEmpty() && stored.frameSize != frameSize)
                throw std::runtime_error("Saved review dimensions differ from the source");
            if (oldRoi != roi) {
                status->setText(UILanguage::text("Analysis areas changed. Review the motion ranges before applying."));
                QMessageBox::information(&dialog, UILanguage::text("Changed analysis areas"), status->text());
            }
            stored.frameSize = frameSize;
            if (stored.cutMode == MotionMap::CutMode::KeepOnly) {
                stored.output = EditSegments::complement(stored.output, duration);
                stored.cutMode = MotionMap::CutMode::Exclude;
            }
            review = std::move(stored);
        } catch (const std::exception& error) {
            status->setText(UILanguage::text("Saved review unavailable. Applying will replace it."));
            QMessageBox::warning(&dialog, UILanguage::text("Motion Review"), UILanguage::message(QString::fromUtf8(error.what())));
        }
    }

    refreshModes();
    refreshFreezes(0);
    showWindow(0);
    seek(0);
    video->setFocus();
    const bool accepted = dialog.exec() == QDialog::Accepted;
    stopPlayback();
    transport.close();
    return accepted;
}
