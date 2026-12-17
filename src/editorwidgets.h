#pragma once
#include "editortimeline.h"
#include "editorpreview.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QFontMetrics>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QSlider>
#include <QSizePolicy>
#include <QStyle>
#include <QVBoxLayout>

namespace Editor {
// Builds the editor's visible controls. Dialog owns widget lifetimes;
// editor controller alone decides what user actions change.
struct Widgets {
    PreviewCanvas* video = nullptr;
    QWidget* controlPanel = nullptr;
    QPushButton* play = nullptr;
    QPushButton* back = nullptr;
    QPushButton* forward = nullptr;
    QLabel* timeLabel = nullptr;
    QLabel* visibleTimes = nullptr;
    QSlider* zoom = nullptr;
    std::vector<Time> spans{};
    QScrollBar* pan = nullptr;
    QWidget* tracks = nullptr;
    QLabel* cutStatus = nullptr;
    QPushButton* importMarks = nullptr;
    QPushButton* saveMarks = nullptr;
    QPushButton* resetMarks = nullptr;
    Timeline* cutTrack = nullptr;
    QPushButton* previous = nullptr;
    QPushButton* next = nullptr;
    QPushButton* addMarker = nullptr;
    QPushButton* deleteMarker = nullptr;
    QLabel* selectionLabel = nullptr;
    QPushButton* fragmentAction = nullptr;
    QPushButton* markerHelp = nullptr;
    QLabel* motionStatus = nullptr;
    QComboBox* motionMode = nullptr;
    QPushButton* scan = nullptr;
    QPushButton* motionActions = nullptr;
    Timeline* motionTrack = nullptr;
    QWidget* freezePanel = nullptr;
    QCheckBox* freezeEnabled = nullptr;
    QComboBox* freezeList = nullptr;
    QPushButton* freezeAdd = nullptr;
    QPushButton* freezeActions = nullptr;
    QWidget* drawingPanel = nullptr;
    QPushButton* finishDrawing = nullptr;
    QPushButton* cancelDrawing = nullptr;
    QPushButton* advanced = nullptr;
    QLabel* status = nullptr;
    QDialogButtonBox* buttons = nullptr;
    QPushButton* apply = nullptr;
    Widgets(QDialog& dialog,QSize frameSize,Time duration,MotionMap::Review& review) {
        auto* layout = new QVBoxLayout(&dialog);
        video = new PreviewCanvas(frameSize, &dialog);
        layout->addWidget(video, 1);
        auto button = [&](QHBoxLayout* row, const QString& text) {
            auto* result = new QPushButton(text, &dialog);
            result->setAutoDefault(false);
            row->addWidget(result);
            return result;
        };
        auto wrappingLabel = [](QLabel* label) {
            label->setWordWrap(true);
            // Text such as a timestamp or a translated status should wrap
            // inside its assigned space, not dictate the dialog's minimum width.
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        };
        controlPanel = new QWidget(&dialog);
        auto* playbackRow = new QHBoxLayout(controlPanel);
        playbackRow->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(controlPanel);
        play = button(playbackRow, UILanguage::text("Play"));
        play->setToolTip(UILanguage::text("Play / pause (Space)"));
        // Marker navigation belongs to the edit toolbar below, not here.
        back = button(playbackRow, QStringLiteral("◀"));
        forward = button(playbackRow, QStringLiteral("▶"));
        back->setAccessibleName(UILanguage::text("Previous keyframe (Left)"));
        forward->setAccessibleName(UILanguage::text("Next keyframe (Right)"));
        back->setMaximumWidth(38); forward->setMaximumWidth(38);
        play->setMinimumWidth(std::max(play->sizeHint().width(),
            QFontMetrics(play->font()).horizontalAdvance(UILanguage::text("Pause"))+24));
        back->setToolTip(UILanguage::text("Previous keyframe (Left)"));
        forward->setToolTip(UILanguage::text("Next keyframe (Right)"));
        playbackRow->addStretch();
        timeLabel = new QLabel(&dialog);
        timeLabel->setObjectName("sourcePlayhead");
        timeLabel->setToolTip(UILanguage::text("Playhead on the source timeline"));
        playbackRow->addWidget(timeLabel);
        auto* movingInstructions = new QLabel(UILanguage::text("Space: play / pause · Wheel: zoom"), &dialog);
        wrappingLabel(movingInstructions);
        auto* zoomRow = new QHBoxLayout;
        layout->addLayout(zoomRow);
        zoomRow->addWidget(movingInstructions, 1);
        // The ruler below labels the visible times as well. This label can
        // wrap rather than making the entire dialog wider on a deep zoom.
        visibleTimes = new QLabel(&dialog);
        wrappingLabel(visibleTimes);
        visibleTimes->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        zoomRow->addWidget(visibleTimes, 1);
        zoomRow->addWidget(new QLabel(UILanguage::text("Zoom"), &dialog));
        auto* zoomOut=button(zoomRow,QStringLiteral("−"));
        zoomOut->setMaximumWidth(40); zoomOut->setToolTip(UILanguage::text("Zoom out"));
        zoom = new QSlider(Qt::Horizontal,&dialog);
        zoom->setAccessibleName(UILanguage::text("Zoom"));
        zoom->setToolTip(UILanguage::text("Zoom the timeline around the current position. Use the mouse wheel over the timeline to zoom around the pointer."));
        zoom->setMaximumWidth(140);
        spans={duration};
        // Gradual doubling, not four coarse presets. A millisecond-wide window
        // is useful for placing boundaries; actual video frames still have their own timestamps.
        while(spans.back()>1000) spans.push_back(std::max<Time>(1000,spans.back()/2));
        zoom->setRange(0,int(spans.size())-1);
        zoomRow->addWidget(zoom);
        auto* zoomIn=button(zoomRow,QStringLiteral("+"));
        zoomIn->setMaximumWidth(40); zoomIn->setToolTip(UILanguage::text("Zoom in"));
        QObject::connect(zoomOut,&QPushButton::clicked,&dialog,[slider=zoom]{slider->setValue(slider->value()-1);});
        QObject::connect(zoomIn,&QPushButton::clicked,&dialog,[slider=zoom]{slider->setValue(slider->value()+1);});
        pan = new QScrollBar(Qt::Horizontal, &dialog);
        pan->setAccessibleName(UILanguage::text("Visible time range"));
        layout->addWidget(pan);
        pan->hide();
    
        tracks = new QWidget(&dialog);
        auto* trackLayout = new QVBoxLayout(tracks);
        trackLayout->setContentsMargins(0, 0, 0, 0);
        trackLayout->setSpacing(4);
        layout->addWidget(tracks);
        auto* cutHeader = new QHBoxLayout;
        trackLayout->addLayout(cutHeader);
        cutHeader->addWidget(new QLabel(UILanguage::text("<b>Final video</b>"), &dialog));
        cutStatus = new QLabel(&dialog);
        wrappingLabel(cutStatus);
        cutHeader->addWidget(cutStatus, 1);
        importMarks = button(cutHeader, UILanguage::text("Import…"));
        saveMarks = button(cutHeader, UILanguage::text("Save marks to file…"));
        resetMarks = button(cutHeader, UILanguage::text("Reset"));
        importMarks->setToolTip(UILanguage::text("Paste times or open a file to choose the parts to keep or cut."));
        saveMarks->setToolTip(UILanguage::text("Save final video marks to a separate file."));
        cutTrack = new Timeline(review.output, duration, QColor("#369268"), &dialog);
        cutTrack->setAccessibleName(UILanguage::text("Final video timeline"));
        cutTrack->points=&review.editMarkers;
        cutTrack->setToolTip(UILanguage::text("Click to select. Double-click to cut or restore. Drag a marker to move it."));
        // Keep the entire selected time range readable, even after wheel zoom.
        // Its width must not stretch the row of editing buttons.
        selectionLabel =new QLabel(&dialog);
        wrappingLabel(selectionLabel);
        selectionLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        trackLayout->addWidget(cutTrack);
        auto* markerRow = new QHBoxLayout;
        trackLayout->addLayout(markerRow);
        previous = button(markerRow, {});
        previous->setIcon(dialog.style()->standardIcon(QStyle::SP_MediaSkipBackward));
        previous->setMaximumWidth(38);
        previous->setAccessibleName(UILanguage::text("Previous mark"));
        next = button(markerRow, {});
        next->setIcon(dialog.style()->standardIcon(QStyle::SP_MediaSkipForward));
        next->setMaximumWidth(38);
        next->setAccessibleName(UILanguage::text("Next mark"));
        previous->setToolTip(UILanguage::text("Previous marker (Shift+Tab)"));
        next->setToolTip(UILanguage::text("Next marker (Tab)"));
        addMarker =button(markerRow, UILanguage::text("Add marker (M)"));
        deleteMarker =button(markerRow, UILanguage::text("Delete marker (Del)"));
        addMarker->setToolTip(UILanguage::text("Add a marker at the current position (M)"));
        deleteMarker->setToolTip(UILanguage::text("Delete the selected marker (Delete)"));
        markerRow->addStretch(1);
        // The second row already held the selected interval. Give its
        // contextual cut/keep action that space as well. Four marker controls
        // stay together and the longer Russian labels remain legible on a
        // smaller or high-DPI screen.
        auto* selectionRow = new QHBoxLayout;
        trackLayout->addLayout(selectionRow);
        selectionRow->addWidget(selectionLabel, 1);
        fragmentAction =button(selectionRow,UILanguage::text("Cut fragment (D)"));
        QPixmap scissors(20,20);scissors.fill(Qt::transparent);
        {
            QPainter p(&scissors);p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(fragmentAction->palette().buttonText().color(),1.7,Qt::SolidLine,Qt::RoundCap));
            p.drawEllipse(QRectF(2,12,6,6));p.drawEllipse(QRectF(12,12,6,6));
            p.drawLine(QPointF(6,12),QPointF(16,2));p.drawLine(QPointF(14,12),QPointF(4,2));
        }
        fragmentAction->setIcon(QIcon(scissors));
        markerHelp =button(selectionRow,UILanguage::text("Keys (F1)"));
    
        auto* motionHeader = new QHBoxLayout;
        trackLayout->addLayout(motionHeader);
        motionHeader->addWidget(new QLabel(UILanguage::text("<b>Original motion</b>"), &dialog));
        motionStatus = new QLabel(&dialog);
        wrappingLabel(motionStatus);
        motionHeader->addWidget(motionStatus, 1);
        auto* motionDetails=button(motionHeader,UILanguage::text("Adjust motion…"));
        auto* motionOptions = new QWidget(tracks);
        auto* motionOptionsRow = new QHBoxLayout(motionOptions);
        motionOptionsRow->setContentsMargins(0,0,0,0);
        trackLayout->addWidget(motionOptions);
        motionMode = new QComboBox(&dialog);
        motionMode->addItems({UILanguage::text("Automatic"), UILanguage::text("Use marked ranges")});
        motionMode->setAccessibleName(UILanguage::text("Original motion selection"));
        motionMode->setToolTip(UILanguage::text("Marked ranges retain the original motion. Elsewhere, only detected screen changes are shown."));
        motionOptionsRow->addWidget(motionMode,1);
        scan = button(motionOptionsRow, UILanguage::text("Find motion"));
        motionActions = button(motionOptionsRow, UILanguage::text("Ranges"));
        motionActions->setAccessibleName(UILanguage::text("Original motion range actions"));
        motionOptions->hide();
        motionDetails->setCheckable(true);
        QObject::connect(motionDetails,&QPushButton::toggled,motionOptions,&QWidget::setVisible);
        motionTrack = new Timeline(review.motion, duration, QColor("#3e7ec9"), &dialog);
        motionTrack->setAccessibleName(UILanguage::text("Original motion timeline"));
        trackLayout->addWidget(motionTrack);
    
        freezePanel = new QWidget(&dialog);
        auto* freezeRow = new QHBoxLayout(freezePanel);
        freezeRow->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(freezePanel);
        freezeAdd = button(freezeRow, UILanguage::text("Freeze selected fragment…"));
        freezeAdd->setToolTip(UILanguage::text("Select a fragment on the final video timeline, then draw the area to freeze."));
        freezeEnabled = new QCheckBox(UILanguage::text("Freeze selected areas"), &dialog);
        freezeEnabled->setToolTip(UILanguage::text("Hold the selected part of the picture from the start of its interval. Audio keeps playing."));
        freezeRow->addWidget(freezeEnabled);
        freezeList = new QComboBox(&dialog);
        freezeList->setAccessibleName(UILanguage::text("Frozen area time intervals"));
        freezeList->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        freezeList->setMinimumContentsLength(18);
        freezeRow->addWidget(freezeList, 1);
        freezeActions = button(freezeRow, UILanguage::text("Area actions"));
        freezeRow->addStretch();
    
        drawingPanel = new QWidget(&dialog);
        auto* drawingRow = new QHBoxLayout(drawingPanel);
        drawingRow->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(drawingPanel);
        auto* drawingInstructions = new QLabel(UILanguage::text("Check the suggested area or draw a rectangle."), &dialog);
        wrappingLabel(drawingInstructions);
        drawingRow->addWidget(drawingInstructions, 1);
        finishDrawing = button(drawingRow, UILanguage::text("Use this area"));
        cancelDrawing = button(drawingRow, UILanguage::text("Cancel selection"));
        drawingPanel->hide();
    
        auto* footer = new QHBoxLayout;
        layout->addLayout(footer);
        advanced = button(footer, UILanguage::text("More options"));
        status = new QLabel(&dialog);
        status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        status->setWordWrap(true);
        footer->addWidget(status, 1);
        buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
        apply = buttons->addButton(UILanguage::text("Save and apply (Ctrl+S)"), QDialogButtonBox::AcceptRole);
        footer->addWidget(buttons);
        apply->setToolTip(UILanguage::text("Save the final video ranges, motion mode and frozen areas for this source."));
    
    }
};
}
