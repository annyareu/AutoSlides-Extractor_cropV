#include "mainwindow.h"
#include "uilanguage.h"
#include "scenario.h"
#include "motionreview.h"
#include "motionmap.h"
#include "settingsstore.h"
#include "postprocessor.h"
#include "reviewslidesdialog.h"
#include "pdfmakerdialog.h"
#include "trashmanager.h"
#include "cropimageview.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QMessageBox>
#include <QImage>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <algorithm>
#include <QApplication>
#include <QHeaderView>
#include <QTableWidgetItem>
#include <QFileInfo>
#include <QDir>
#include <QCloseEvent>
#include <QFrame>

namespace {
// Independent editor: no image files are created, cropped, or overwritten.
// The returned value belongs to one queue item, not the global settings.
bool editAnalysisRegions(QWidget* parent, const QString& videoPath, AnalysisRegions& regions)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(UILanguage::text("Select Analysis Areas"));
    dialog.resize(1040, 680);
    auto* layout = new QVBoxLayout(&dialog);
    auto* help = new QLabel(
        UILanguage::text("Drag a rectangle, then click Add Include or Add Exclude. "
        "Drag inside the selection to move it; drag its edges or handles to resize. "
        "Double-click an area in the list to edit it. Green is included; red is excluded. "
        "Without includes, the whole frame is analyzed except exclusions. "
        "Saved screenshots retain the full frame."), &dialog);
    help->setWordWrap(true);
    layout->addWidget(help);
    auto* previewRow = new QHBoxLayout;
    auto* time = new QDoubleSpinBox(&dialog);
    time->setRange(0, 7 * 24 * 3600);
    time->setDecimals(1);
    time->setValue(30.0);
    time->setSuffix(UILanguage::text(" s"));
    auto* fromVideo = new QPushButton(UILanguage::text("Frame from Video"), &dialog);
    auto* fromImage = new QPushButton(UILanguage::text("Load Screenshot (JPG / PNG)"), &dialog);
    previewRow->addWidget(new QLabel(UILanguage::text("Preview time:"), &dialog));
    previewRow->addWidget(time);
    previewRow->addWidget(fromVideo);
    previewRow->addWidget(fromImage);
    previewRow->addStretch();
    layout->addLayout(previewRow);

    auto* body = new QHBoxLayout;
    auto* view = new CropImageView(&dialog);
    view->setSelectionMode(true);
    body->addWidget(view, 1);
    auto* side = new QVBoxLayout;
    auto* list = new QListWidget(&dialog);
    list->setMinimumWidth(220);
    auto* addInclude = new QPushButton(UILanguage::text("Add Include Area"), &dialog);
    auto* addExclude = new QPushButton(UILanguage::text("Add Exclude Area"), &dialog);
    auto* edit = new QPushButton(UILanguage::text("Edit Selected Area"), &dialog);
    auto* discard = new QPushButton(UILanguage::text("Discard Selection / Edit"), &dialog);
    auto* remove = new QPushButton(UILanguage::text("Remove Selected Area"), &dialog);
    auto* clear = new QPushButton(UILanguage::text("Clear All (Full Frame)"), &dialog);
    side->addWidget(new QLabel(UILanguage::text("Analysis areas"), &dialog));
    side->addWidget(list, 1);
    side->addWidget(addInclude);
    side->addWidget(addExclude);
    side->addWidget(edit);
    side->addWidget(discard);
    side->addWidget(remove);
    side->addWidget(clear);
    body->addLayout(side);
    layout->addLayout(body, 1);
    auto* status = new QLabel(&dialog);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(UILanguage::text("Apply"));
    layout->addWidget(buttons);

    AnalysisRegions draft = regions;
    QSize previewSize;
    QSize videoSize;
    int editingRow = -1;
    std::unique_ptr<HardwareDecoder> decoder;
    auto refresh = [&] {
        const int selectedRow = list->currentRow();
        list->clear();
        QVector<QRect> includes, excludes;
        auto fill = [&](const QVector<QRect>& source, QVector<QRect>& overlays, const QString& type) {
            for (int i = 0; i < source.size(); ++i) {
                const QRect& r = source[i];
                list->addItem(UILanguage::text("%1 %2: %3,%4; %5 x %6")
                    .arg(type).arg(i + 1).arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()));
                if (!previewSize.isEmpty()) overlays.append(draft.scaledRect(r, previewSize));
            }
        };
        fill(draft.includes, includes, UILanguage::text("Include"));
        fill(draft.exclusions, excludes, UILanguage::text("Exclude"));
        view->setAnalysisOverlays(includes, excludes, editingRow);
        if (selectedRow >= 0 && selectedRow < list->count()) list->setCurrentRow(selectedRow);
        addInclude->setEnabled(editingRow < 0);
        addExclude->setEnabled(editingRow < 0);
        remove->setEnabled(editingRow < 0);
        edit->setText(editingRow < 0 ? UILanguage::text("Edit Selected Area") : UILanguage::text("Save Area Changes"));
        status->setText(UILanguage::text("%1 include / %2 exclude. %3")
            .arg(draft.includes.size()).arg(draft.exclusions.size())
            .arg(draft.valid() ? (draft.active() ? UILanguage::text("Full screenshots will be saved.") : UILanguage::text("Full frame analysis."))
                               : UILanguage::text("Invalid selection: no pixels remain to analyze.")));
    };
    auto installPreview = [&](const QPixmap& pix) {
        if (pix.isNull()) return false;
        AnalysisRegions check;
        check.referenceSize = pix.size();
        check.includes.append(QRect(QPoint(0, 0), pix.size()));
        if ((!videoSize.isEmpty() && !check.matchesAspect(videoSize)) ||
            (draft.active() && !draft.matchesAspect(pix.size()))) {
            QMessageBox::warning(&dialog, UILanguage::text("Frame size mismatch"),
                                 UILanguage::text("Use a screenshot of the complete video frame, without player controls or cropped edges."));
            return false;
        }
        // Carry the current selection over to another preview of the same
        // full-frame geometry, including an edit that has not been saved yet.
        const QRect pending = view->selectionImageRect();
        AnalysisRegions oldCoordinates;
        oldCoordinates.referenceSize = previewSize;
        previewSize = pix.size();
        if (!draft.active()) draft.referenceSize = previewSize;
        view->setImage(pix);
        if (pending.isValid())
            view->setInitialSelection(oldCoordinates.scaledRect(pending, previewSize));
        refresh();
        return true;
    };
    auto loadVideo = [&](bool showError) {
        cv::Mat frame;
        QString error;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        {
            const auto restoreCursor = qScopeGuard([] { QApplication::restoreOverrideCursor(); });
            try {
                if (!decoder) {
                    auto candidate = std::make_unique<HardwareDecoder>();
                    if (!candidate->openVideo(videoPath.toUtf8().toStdString(), false, false)) {
                        error = QString::fromStdString(candidate->getLastError());
                    } else {
                        const auto& info = candidate->getVideoInfo();
                        videoSize = QSize(info.width, info.height);
                        if (info.duration > 0) time->setMaximum(std::max(0.0, info.duration - 0.1));
                        decoder = std::move(candidate);
                    }
                }
                if (decoder && !decoder->previewFrame(time->value(), frame))
                    error = QString::fromStdString(decoder->getLastError());
            } catch (const std::exception& e) {
                error = QString::fromUtf8(e.what());
            }
        }
        if (!frame.empty()) {
            const QImage image(frame.data, frame.cols, frame.rows,
                               static_cast<qsizetype>(frame.step), QImage::Format_BGR888);
            if (installPreview(QPixmap::fromImage(image.copy()))) return;
        }
        if (showError)
            QMessageBox::warning(&dialog, UILanguage::text("Preview unavailable"),
                UILanguage::text("Try another time or load a full-frame screenshot.\n") + UILanguage::message(error));
        else
            status->setText(UILanguage::text("Video preview unavailable. Try another time or load a full-frame screenshot."));
    };
    auto addArea = [&](bool include) {
        if (editingRow >= 0) return;
        if (previewSize.isEmpty() || !view->hasSelection()) {
            QMessageBox::information(&dialog, UILanguage::text("Select a rectangle"), UILanguage::text("Drag a rectangle on the preview first."));
            return;
        }
        if (!draft.active()) draft.referenceSize = previewSize;
        AnalysisRegions previewCoordinates;
        previewCoordinates.referenceSize = previewSize;
        const QRect r = previewCoordinates.scaledRect(view->selectionImageRect(), draft.referenceSize);
        if (!r.isValid()) return;
        if (include) draft.includes.append(r); else draft.exclusions.append(r);
        view->clearSelection();
        refresh();
    };
    QObject::connect(fromVideo, &QPushButton::clicked, &dialog, [&] { loadVideo(true); });
    QObject::connect(fromImage, &QPushButton::clicked, &dialog, [&] {
        const QString path = QFileDialog::getOpenFileName(&dialog, UILanguage::text("Select full-frame screenshot"), {},
                                                         UILanguage::text("Images (*.jpg *.jpeg *.png *.bmp *.webp)"));
        if (path.isEmpty()) return;
        QPixmap pix(path);
        if (pix.isNull()) {
            QMessageBox::warning(&dialog, UILanguage::text("Cannot load screenshot"), UILanguage::text("The selected file is not a readable image."));
            return;
        }
        pix.setDevicePixelRatio(1.0);
        installPreview(pix);
    });
    QObject::connect(addInclude, &QPushButton::clicked, &dialog, [&] { addArea(true); });
    QObject::connect(addExclude, &QPushButton::clicked, &dialog, [&] { addArea(false); });
    auto saveEdit = [&]() -> bool {
        if (editingRow < 0) return true;
        if (!view->hasSelection() || previewSize.isEmpty()) {
            QMessageBox::information(&dialog, UILanguage::text("Select a rectangle"), UILanguage::text("Adjust the selected area or discard the edit."));
            return false;
        }
        AnalysisRegions previewCoordinates;
        previewCoordinates.referenceSize = previewSize;
        const QRect updated = previewCoordinates.scaledRect(view->selectionImageRect(), draft.referenceSize);
        if (!updated.isValid()) return false;
        if (editingRow < draft.includes.size()) draft.includes[editingRow] = updated;
        else draft.exclusions[editingRow - draft.includes.size()] = updated;
        editingRow = -1;
        view->clearSelection();
        refresh();
        return true;
    };
    auto beginEdit = [&] {
        if (editingRow >= 0) { saveEdit(); return; }
        const int row = list->currentRow();
        if (row < 0 || previewSize.isEmpty()) return;
        if (view->hasSelection()) {
            QMessageBox::information(&dialog, UILanguage::text("Unassigned selection"),
                UILanguage::text("Add the current rectangle or discard it before editing another area."));
            return;
        }
        editingRow = row;
        const QRect r = row < draft.includes.size() ? draft.includes[row]
            : draft.exclusions[row - draft.includes.size()];
        view->setInitialSelection(draft.scaledRect(r, previewSize));
        refresh();
        status->setText(UILanguage::text("Move or resize the selected area, then click Save Area Changes or Apply."));
    };
    QObject::connect(edit, &QPushButton::clicked, &dialog, [&] { beginEdit(); });
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, [&](QListWidgetItem*) {
        if (editingRow < 0) beginEdit();
    });
    QObject::connect(discard, &QPushButton::clicked, &dialog, [&] {
        editingRow = -1;
        view->clearSelection();
        refresh();
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (editingRow >= 0) return;
        const int row = list->currentRow();
        if (row < 0) return;
        if (row < draft.includes.size()) draft.includes.removeAt(row);
        else draft.exclusions.removeAt(row - draft.includes.size());
        view->clearSelection();
        refresh();
    });
    QObject::connect(clear, &QPushButton::clicked, &dialog, [&] {
        editingRow = -1;
        draft.includes.clear();
        draft.exclusions.clear();
        view->clearSelection();
        refresh();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (!saveEdit()) return;
        if (view->hasSelection()) {
            QMessageBox::information(&dialog, UILanguage::text("Unassigned rectangle"),
                UILanguage::text("Click Add Include or Add Exclude for the current rectangle, or discard the selection."));
            return;
        }
        if (!draft.valid() || (!videoSize.isEmpty() && !draft.matchesAspect(videoSize))) {
            QMessageBox::warning(&dialog, UILanguage::text("Invalid analysis areas"), UILanguage::text("At least part of the full frame must remain included."));
            return;
        }
        dialog.accept();
    });
    // Show the dialog before decoding so there is visible feedback.
    refresh();
    QTimer::singleShot(0, &dialog, [&] { loadVideo(false); });
    if (dialog.exec() != QDialog::Accepted) return false;
    regions = draft;
    return true;
}
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    // Initialize backend components
    m_videoQueue = std::make_unique<VideoQueue>(this);
    m_processingThread = std::make_unique<ProcessingThread>(m_videoQueue.get(), this);
    m_configManager = std::make_unique<ConfigManager>(this);

    // Setup UI
    setupUI();

    // Load configuration
    loadConfiguration();

    // Connect signals
    connectSignals();

    // Setup UI update timer
    m_uiUpdateTimer = new QTimer(this);
    connect(m_uiUpdateTimer, &QTimer::timeout, this, &MainWindow::updateUI);
    m_uiUpdateTimer->start(500); // Update every 500ms

    // Initial UI update
    updateControlButtons();
    updateQueueTable();

    setWindowTitle("AutoSlides Extractor v2.3.1");
    for (auto* label : {m_analysisAreaLabel, m_mlModelInfoLabel,
                        m_frameExtractionPercentLabel, m_slideProcessingPercentLabel})
        label->setProperty("_aseDynamic", true);
    UILanguage::refresh(this);
    // Respect the actual layout (including font/DPI-dependent button heights),
    // rather than forcing a smaller window than its contents can occupy.
    ensurePolished();
    m_centralWidget->layout()->activate();
    setMinimumSize(minimumSizeHint().expandedTo(QSize(960, 700)));
    resize(QSize(960, 720).expandedTo(minimumSize()));
}

MainWindow::~MainWindow()
{
    if (m_processingThread && m_processingThread->isRunning()) {
        m_processingThread->stopProcessing();
        m_processingThread->wait(5000);
    }
}

void MainWindow::setupUI()
{
    m_centralWidget = new QWidget(this);
    setCentralWidget(m_centralWidget);

    // Main vertical layout
    QVBoxLayout* mainVerticalLayout = new QVBoxLayout(m_centralWidget);
    mainVerticalLayout->setSpacing(8);
    mainVerticalLayout->setContentsMargins(12, 12, 12, 12);

    // Horizontal layout for left and right panels (top section)
    m_mainLayout = new QHBoxLayout();
    m_mainLayout->setSpacing(8);

    // Setup left and right panels
    setupLeftPanel();
    setupRightPanel();

    mainVerticalLayout->addLayout(m_mainLayout, 0);  // No stretch - fixed height top section

    // Setup and add queue section (combined table - full width)
    setupQueueSection();
    mainVerticalLayout->addWidget(m_queueGroup, 1);  // Stretch factor to allow expansion

    // Setup and add progress section (full width, horizontal layout)
    setupProgressSection();
    mainVerticalLayout->addWidget(m_progressGroup, 0);  // No stretch - fixed height

    // Setup status section (full width at bottom)
    setupStatusSection();
    mainVerticalLayout->addWidget(m_statusGroup, 0);  // No stretch - keep status log at minimum height

    // Button groups must not be squeezed below their preferred height.
    // The existing scrollable queue and log may use less vertical space instead.
    for (auto* group : {m_outputGroup, m_videoInputGroup, m_controlGroup, m_postProcessingGroup, m_progressGroup})
        group->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
}

void MainWindow::setupLeftPanel()
{
    m_leftPanel = new QWidget(this);
    m_leftLayout = new QVBoxLayout(m_leftPanel);
    m_leftLayout->setSpacing(8);
    m_leftLayout->setContentsMargins(0, 0, 0, 0);

    // Simplified vertical layout - fixed height sections only
    setupOutputDirectorySection();  // Output directory - fixed height
    setupVideoInputSection();       // Add Videos + Remove button - fixed height
    setupControlSection();          // Start/Pause/Reset + Settings/PDF/Trash buttons - fixed height

    // Add stretch to push everything to the top and align with right panel
    m_leftLayout->addStretch(1);

    // Copyright label centered in the remaining space
    QLabel* copyrightLabel = new QLabel(
        "Copyright (c) bit-admin. <a href=\"https://github.com/bit-admin/AutoSlides-Extractor\">GitHub Repo</a>",
        m_leftPanel);
    copyrightLabel->setOpenExternalLinks(true);
    copyrightLabel->setAlignment(Qt::AlignCenter);
    copyrightLabel->setStyleSheet("color: #888; font-size: 11px;");
    m_leftLayout->addWidget(copyrightLabel);

    m_leftLayout->addStretch(1);

    m_mainLayout->addWidget(m_leftPanel, 1);  // Allow left panel to expand
}

void MainWindow::setupRightPanel()
{
    m_rightPanel = new QWidget(this);
    m_rightLayout = new QVBoxLayout(m_rightPanel);
    m_rightLayout->setSpacing(8);
    m_rightLayout->setContentsMargins(0, 0, 0, 0);

    setupPostProcessingSection();  // Fixed height

    // Add stretch to push everything to the top and align with left panel
    m_rightLayout->addStretch(1);

    m_mainLayout->addWidget(m_rightPanel, 1);  // Allow right panel to expand
}

void MainWindow::setupOutputDirectorySection()
{
    m_outputGroup = new QGroupBox("Output Directory", m_leftPanel);
    QHBoxLayout* layout = new QHBoxLayout(m_outputGroup);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(8);

    m_outputDirEdit = new QLineEdit(m_leftPanel);
    m_outputDirBrowseButton = new QPushButton("Browse", m_leftPanel);
    m_outputDirBrowseButton->setFixedWidth(70);

    layout->addWidget(m_outputDirEdit, 1);
    layout->addWidget(m_outputDirBrowseButton);
    auto* language = new QPushButton(m_outputGroup);
    language->setObjectName("uiLanguage");
    const auto setLanguageCaption = [language] {
        language->setText(UILanguage::russian() ? QStringLiteral("English") : QStringLiteral("Русский"));
    };
    setLanguageCaption();
    connect(language, &QPushButton::clicked, this, [this, setLanguageCaption] {
        const bool saved = UILanguage::toggle();
        setLanguageCaption();
        UILanguage::refresh(this);
        updateControlButtons();
        updateMLModelInfo();
        updateQueueTable();
        m_statusText->clear();
        for (const auto& line : m_statusHistory)
            m_statusText->append(UILanguage::message(line));
        if (!saved)
            QMessageBox::warning(this, UILanguage::text("Cannot change language"),
                UILanguage::text("Check translations/ru.json and write access to settings.ini."));
    });
    layout->addWidget(language);

    m_leftLayout->addWidget(m_outputGroup, 0);  // No vertical stretch - fixed height
}

void MainWindow::setupVideoInputSection()
{
    m_videoInputGroup = new QGroupBox("Video Input", m_leftPanel);
    auto* layout = new QVBoxLayout(m_videoInputGroup);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(8);
    auto* videoRow = new QHBoxLayout;
    m_addVideosButton = new QPushButton("Add Videos", m_leftPanel);
    m_removeVideoButton = new QPushButton("Remove Selected", m_leftPanel);
    videoRow->addWidget(m_addVideosButton, 1);
    videoRow->addWidget(m_removeVideoButton, 1);
    layout->addLayout(videoRow);
    auto* areaRow = new QHBoxLayout;
    m_analysisAreaButton = new QPushButton("Set Analysis Areas...", m_leftPanel);
    m_analysisAreaLabel = new QLabel("Select a video", m_leftPanel);
    areaRow->addWidget(m_analysisAreaButton);
    areaRow->addWidget(m_analysisAreaLabel, 1);
    layout->addLayout(areaRow);
    auto* modeRow=new QHBoxLayout;
    modeRow->addWidget(new QLabel("On Start",m_videoInputGroup));
    m_captureMode=new QComboBox(m_videoInputGroup);
    m_captureMode->setObjectName("captureMode");
    m_captureMode->addItems({"Slides only","Auto Motion Capture","Apply saved edits"});
    m_captureMode->setToolTip("Per video. Auto creates slides and a screen MP4 from the source, ignoring saved edits. "
        "Apply saved edits includes cuts and freezes. Uncut sound is copied. Cuts use AAC. "
        "Slides only skips the MP4. Changing a finished job queues a fresh output folder.");
    modeRow->addWidget(m_captureMode,1);
    layout->addLayout(modeRow);
    auto* actions=new QHBoxLayout;
    m_videoEditor=new QPushButton("Video Editor...",m_videoInputGroup);
    m_videoEditor->setToolTip("Choose clips, motion and frozen areas. Apply to use them on Start.");
    actions->addWidget(m_videoEditor);
    connect(m_captureMode,&QComboBox::activated,this,[this](int index){
        if(m_processingThread->isRunning())return;
        const int row=m_queueTable->currentRow();
        auto* video=m_videoQueue->getVideo(row);
        if(!video)return;
        if(index==int(CaptureMode::Reviewed) &&
           !QFileInfo::exists(MotionMap::preferredReview(video->filePath,video->outputDirectory))){
            updateControlButtons();
            m_videoEditor->click();
            return;
        }
        video->captureMode=CaptureMode(index);
        queueNewPass(row);
        const QStringList modes{"Slides only", "Auto Motion Capture", "Apply saved edits"};
        logMessage(video->fileName + " — " + modes.value(index));
    });
    connect(m_videoEditor,&QPushButton::clicked,this,[this]{
        if(m_processingThread->isRunning())return;
        const int row=m_queueTable->currentRow();
        auto* video=m_videoQueue->getVideo(row);
        if(!video)return;
        const auto target=MotionMap::sidecar(video->filePath);
        const auto fallback=MotionMap::preferredReview(video->filePath,video->outputDirectory);
        const auto report=video->outputDirectory.isEmpty() ? QString() :
            QDir(video->outputDirectory).filePath(QFileInfo(video->filePath).completeBaseName()+".screen.mp4.capture.json");
        if(runMotionReview(this,video->filePath,video->analysisRegions,target,fallback,report)){
            video->captureMode=CaptureMode::Reviewed;
            queueNewPass(row);
            logMessage("Edits attached to "+video->fileName+
                ". Start creates a new MP4. Choose Auto Motion Capture to ignore edits.");
        }
    });
    auto* scenarios=new QPushButton("Scenarios...",m_videoInputGroup);
    actions->addWidget(scenarios);
    layout->addLayout(actions);
    connect(scenarios,&QPushButton::clicked,this,[this]{
        if(m_processingThread->isRunning())return;
        auto* video=m_videoQueue->getVideo(m_queueTable->currentRow());
        if(!video){QMessageBox::information(this,UILanguage::text("Scenarios"),UILanguage::text("Select a video first."));return;}
        ASEScenario::dialog(this,video->filePath,m_outputDirEdit->text(),video->analysisRegions);
    });
    m_leftLayout->addWidget(m_videoInputGroup, 0);  // No vertical stretch - fixed height
}

void MainWindow::setupControlSection()
{
    m_controlGroup = new QGroupBox("Control", m_leftPanel);
    QVBoxLayout* mainLayout = new QVBoxLayout(m_controlGroup);
    mainLayout->setContentsMargins(8, 6, 8, 6);
    mainLayout->setSpacing(6);

    // Row 1: Start, Pause, Reset
    QHBoxLayout* row1Layout = new QHBoxLayout();
    row1Layout->setSpacing(8);

    m_startButton = new QPushButton("Start", m_leftPanel);
    m_pauseButton = new QPushButton("Pause", m_leftPanel);
    m_resetButton = new QPushButton("Reset", m_leftPanel);

    row1Layout->addWidget(m_startButton, 1);
    row1Layout->addWidget(m_pauseButton, 1);
    row1Layout->addWidget(m_resetButton, 1);

    mainLayout->addLayout(row1Layout);

    // Divider between rows
    QFrame* divider = new QFrame(m_leftPanel);
    divider->setFrameShape(QFrame::HLine);
    divider->setFrameShadow(QFrame::Sunken);
    mainLayout->addWidget(divider);

    // Row 2: Settings, PDF Maker, Slides Review
    QHBoxLayout* row2Layout = new QHBoxLayout();
    row2Layout->setSpacing(8);

    m_settingsButton = new QPushButton("Settings", m_leftPanel);
    m_settingsButton->setToolTip("Open settings dialog");
    m_pdfMakerButton = new QPushButton("Slides Export", m_leftPanel);
    m_pdfMakerButton->setToolTip("Browse slide folders and create PDF");
    m_reviewSlidesButton = new QPushButton("Slides Review", m_leftPanel);
    m_reviewSlidesButton->setToolTip("Review extracted and removed slides per folder");

    row2Layout->addWidget(m_settingsButton, 1);
    row2Layout->addWidget(m_pdfMakerButton, 1);
    row2Layout->addWidget(m_reviewSlidesButton, 1);

    mainLayout->addLayout(row2Layout);

    m_leftLayout->addWidget(m_controlGroup, 0);  // No vertical stretch - fixed height
}

void MainWindow::setupQueueSection()
{
    m_queueGroup = new QGroupBox("Processing Queue", m_centralWidget);
    QVBoxLayout* layout = new QVBoxLayout(m_queueGroup);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);

    m_queueTable = new QTableWidget(m_centralWidget);
    m_queueTable->setColumnCount(7);
    QStringList headers = {"Filename", "Status", "Time (s)", "Extracted", "- pHash", "- ML", "Saved"};
    m_queueTable->setHorizontalHeaderLabels(headers);
    m_queueTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_queueTable->setAlternatingRowColors(true);

    // Enable scrolling for the table
    m_queueTable->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_queueTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    // Optimize column widths for full-width table
    QHeaderView* header = m_queueTable->horizontalHeader();
    header->setSectionResizeMode(COL_FILENAME, QHeaderView::Stretch);  // Filename: flexible
    header->setSectionResizeMode(COL_STATUS, QHeaderView::Fixed);      // Status: fixed width
    header->setSectionResizeMode(COL_TIME, QHeaderView::Fixed);        // Time: fixed width
    header->setSectionResizeMode(COL_EXTRACTED, QHeaderView::Fixed);   // Extracted: fixed width
    header->setSectionResizeMode(COL_PHASH, QHeaderView::Fixed);       // - pHash: fixed width
    header->setSectionResizeMode(COL_ML, QHeaderView::Fixed);          // - ML: fixed width
    header->setSectionResizeMode(COL_SAVED, QHeaderView::Fixed);       // Saved: fixed width

    // Column widths
    m_queueTable->setColumnWidth(COL_STATUS, 120);     // Status: 120px
    m_queueTable->setColumnWidth(COL_TIME, 70);        // Time: 70px
    m_queueTable->setColumnWidth(COL_EXTRACTED, 75);   // Extracted: 75px
    m_queueTable->setColumnWidth(COL_PHASH, 60);       // - pHash: 60px
    m_queueTable->setColumnWidth(COL_ML, 50);          // - ML: 50px
    m_queueTable->setColumnWidth(COL_SAVED, 75);       // Saved: 55px

    m_queueTable->setMinimumHeight(qMax(70, header->sizeHint().height() +
        2 * m_queueTable->verticalHeader()->defaultSectionSize() + 2 * m_queueTable->frameWidth()));

    layout->addWidget(m_queueTable);
}

void MainWindow::setupProgressSection()
{
    m_progressGroup = new QGroupBox("Progress", m_centralWidget);
    QHBoxLayout* mainLayout = new QHBoxLayout(m_progressGroup);
    mainLayout->setContentsMargins(8, 6, 8, 6);
    mainLayout->setSpacing(16);

    // Left side: Frame Extraction Progress
    QVBoxLayout* frameLayout = new QVBoxLayout();
    frameLayout->setSpacing(3);

    m_frameExtractionLabel = new QLabel("Frame Extraction", m_centralWidget);
    m_frameExtractionProgressBar = new QProgressBar(m_centralWidget);
    m_frameExtractionProgressBar->setRange(0, 100);
    m_frameExtractionProgressBar->setValue(0);
    m_frameExtractionProgressBar->setMaximumHeight(14);
    m_frameExtractionPercentLabel = new QLabel("0%", m_centralWidget);
    m_frameExtractionPercentLabel->setMinimumWidth(35);

    frameLayout->addWidget(m_frameExtractionLabel);
    QHBoxLayout* frameProgressLayout = new QHBoxLayout();
    frameProgressLayout->setSpacing(6);
    frameProgressLayout->addWidget(m_frameExtractionProgressBar);
    frameProgressLayout->addWidget(m_frameExtractionPercentLabel);
    frameLayout->addLayout(frameProgressLayout);

    mainLayout->addLayout(frameLayout, 1);

    // Right side: Slide Detection Progress
    QVBoxLayout* slideLayout = new QVBoxLayout();
    slideLayout->setSpacing(3);

    m_slideProcessingLabel = new QLabel("Slide Detection", m_centralWidget);
    m_slideProcessingProgressBar = new QProgressBar(m_centralWidget);
    m_slideProcessingProgressBar->setRange(0, 100);
    m_slideProcessingProgressBar->setValue(0);
    m_slideProcessingProgressBar->setMaximumHeight(14);
    m_slideProcessingPercentLabel = new QLabel("0%", m_centralWidget);
    m_slideProcessingPercentLabel->setMinimumWidth(35);

    slideLayout->addWidget(m_slideProcessingLabel);
    QHBoxLayout* slideProgressLayout = new QHBoxLayout();
    slideProgressLayout->setSpacing(6);
    slideProgressLayout->addWidget(m_slideProcessingProgressBar);
    slideProgressLayout->addWidget(m_slideProcessingPercentLabel);
    slideLayout->addLayout(slideProgressLayout);

    mainLayout->addLayout(slideLayout, 1);
}

void MainWindow::logMessage(const QString& message)
{
    m_statusHistory.append(message);
    m_statusText->append(UILanguage::message(message));
}

void MainWindow::setupStatusSection()
{
    m_statusGroup = new QGroupBox("Status Log", m_centralWidget);
    QVBoxLayout* layout = new QVBoxLayout(m_statusGroup);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);

    m_statusText = new QTextEdit(m_centralWidget);
    m_statusText->setMinimumHeight(qMax(60, 3 * m_statusText->fontMetrics().lineSpacing() +
        2 * m_statusText->frameWidth() + 8));
    m_statusText->setReadOnly(true);

    layout->addWidget(m_statusText);

    // Don't add to left layout anymore - will be added to main layout below panels
}

void MainWindow::setupPostProcessingSection()
{
    m_postProcessingGroup = new QGroupBox("Post-Processing", m_rightPanel);
    m_postProcessingGroup->setMinimumHeight(180);  // Ensure enough height for all content
    QVBoxLayout* layout = new QVBoxLayout(m_postProcessingGroup);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(8);

    // First row: Enable Post-Processing, Manual Post-Processing
    QHBoxLayout* topButtonLayout = new QHBoxLayout();
    topButtonLayout->setSpacing(8);

    m_enablePostProcessingCheckBox = new QCheckBox("Enable Post-Processing", m_rightPanel);
    m_enablePostProcessingCheckBox->setChecked(true);
    topButtonLayout->addWidget(m_enablePostProcessingCheckBox);

    topButtonLayout->addStretch();

    m_manualPostProcessingButton = new QPushButton("Manual Post-Processing", m_rightPanel);
    m_manualPostProcessingButton->setToolTip("Manually post-process a folder of images");
    topButtonLayout->addWidget(m_manualPostProcessingButton);

    layout->addLayout(topButtonLayout);

    // Separator
    QFrame* line = new QFrame(m_rightPanel);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    layout->addWidget(line);

    // Delete redundant checkbox with help text
    m_deleteRedundantCheckBox = new QCheckBox("Delete Redundant Slides with pHash", m_rightPanel);
    m_deleteRedundantCheckBox->setChecked(true);
    layout->addWidget(m_deleteRedundantCheckBox);

    QLabel* redundantHelpLabel = new QLabel("Remove duplicate slides by keeping only the first occurrence.", m_rightPanel);
    redundantHelpLabel->setWordWrap(true);
    redundantHelpLabel->setStyleSheet("color: #666; font-size: 11px; margin-left: 20px;");
    layout->addWidget(redundantHelpLabel);

    // Compare with excluded list checkbox with help text
    m_compareExcludedCheckBox = new QCheckBox("Compare with pHash Excluded List", m_rightPanel);
    m_compareExcludedCheckBox->setChecked(true);
    layout->addWidget(m_compareExcludedCheckBox);

    QLabel* excludedHelpLabel = new QLabel("Remove slides matching predefined exclusion patterns.", m_rightPanel);
    excludedHelpLabel->setWordWrap(true);
    excludedHelpLabel->setStyleSheet("color: #666; font-size: 11px; margin-left: 20px;");
    layout->addWidget(excludedHelpLabel);

    // ML Classification separator
    QFrame* mlLine = new QFrame(m_rightPanel);
    mlLine->setFrameShape(QFrame::HLine);
    mlLine->setFrameShadow(QFrame::Sunken);
    layout->addWidget(mlLine);

    // ML Classification checkbox with help text
    m_enableMLClassificationCheckBox = new QCheckBox("Enable ML Classification", m_rightPanel);
#ifdef ONNX_AVAILABLE
    m_enableMLClassificationCheckBox->setChecked(true);
#else
    m_enableMLClassificationCheckBox->setChecked(false);
    m_enableMLClassificationCheckBox->setEnabled(false);
    m_enableMLClassificationCheckBox->setToolTip("ONNX Runtime not available - ML classification disabled");
#endif
    layout->addWidget(m_enableMLClassificationCheckBox);

    QLabel* mlHelpLabel = new QLabel("Use AI model to classify and remove non-slide images. AI can make mistakes.", m_rightPanel);
    mlHelpLabel->setWordWrap(true);
    mlHelpLabel->setStyleSheet("color: #666; font-size: 11px; margin-left: 20px;");
    layout->addWidget(mlHelpLabel);

    // Configuration instructions
    QLabel* mlConfigLabel = new QLabel("You can download the latest model from: "
                                       "<a href=\"https://github.com/bit-admin/slide-classifier/releases\">GitHub Release</a>",
                                       m_rightPanel);
    mlConfigLabel->setWordWrap(true);
    mlConfigLabel->setOpenExternalLinks(true);
    mlConfigLabel->setStyleSheet("color: #555; font-size: 11px; margin-left: 20px;");
    layout->addWidget(mlConfigLabel);

    // Model info label
    m_mlModelInfoLabel = new QLabel(m_rightPanel);
    m_mlModelInfoLabel->setWordWrap(true);
    m_mlModelInfoLabel->setStyleSheet("color: #888; font-size: 10px; margin-left: 20px; font-style: italic;");
    layout->addWidget(m_mlModelInfoLabel);
    updateMLModelInfo();

    m_rightLayout->addWidget(m_postProcessingGroup, 0);  // No vertical stretch - fixed height
}

void MainWindow::connectSignals()
{
    // Video input signals
    connect(m_addVideosButton, &QPushButton::clicked, this, &MainWindow::onAddVideosClicked);
    connect(m_removeVideoButton, &QPushButton::clicked, this, &MainWindow::onRemoveVideoClicked);
    connect(m_analysisAreaButton, &QPushButton::clicked, this, &MainWindow::onSetAnalysisAreaClicked);
    connect(m_queueTable, &QTableWidget::currentCellChanged, this, [this](int, int, int, int) { updateControlButtons(); });

    // Output directory signals
    connect(m_outputDirBrowseButton, &QPushButton::clicked, this, &MainWindow::onOutputDirBrowseClicked);
    connect(m_outputDirEdit, &QLineEdit::textChanged, this, &MainWindow::saveConfiguration);

    // Control signals
    connect(m_startButton, &QPushButton::clicked, this, &MainWindow::onStartClicked);
    connect(m_pauseButton, &QPushButton::clicked, this, &MainWindow::onPauseClicked);
    connect(m_resetButton, &QPushButton::clicked, this, &MainWindow::onResetClicked);
    connect(m_settingsButton, &QPushButton::clicked, this, &MainWindow::onSettingsClicked);
    connect(m_pdfMakerButton, &QPushButton::clicked, this, &MainWindow::onPdfMakerClicked);
    connect(m_reviewSlidesButton, &QPushButton::clicked, this, &MainWindow::onReviewSlidesClicked);

    // Processing thread signals
    connect(m_processingThread.get(), &ProcessingThread::processingStarted, this, &MainWindow::onProcessingStarted);
    connect(m_processingThread.get(), &ProcessingThread::processingPaused, this, &MainWindow::onProcessingPaused);
    connect(m_processingThread.get(), &ProcessingThread::processingStopped, this, &MainWindow::onProcessingStopped);
    connect(m_processingThread.get(), &ProcessingThread::videoProcessingStarted, this, &MainWindow::onVideoProcessingStarted);
    connect(m_processingThread.get(), &ProcessingThread::videoProcessingCompleted, this, &MainWindow::onVideoProcessingCompleted);
    connect(m_processingThread.get(), &ProcessingThread::videoProcessingError, this, &MainWindow::onVideoProcessingError);
    connect(m_processingThread.get(), &ProcessingThread::frameExtractionProgress, this, &MainWindow::onFrameExtractionProgress);
    connect(m_processingThread.get(), &ProcessingThread::ssimCalculationProgress, this, &MainWindow::onSSIMCalculationProgress);
    connect(m_processingThread.get(), &ProcessingThread::slideDetectionProgress, this, &MainWindow::onSlideDetectionProgress);
    connect(m_processingThread.get(), &ProcessingThread::videoInfoLogged, this, &MainWindow::onVideoInfoLogged);

    // Video queue signals
    connect(m_videoQueue.get(), &VideoQueue::videoAdded, this, &MainWindow::onVideoAdded);
    connect(m_videoQueue.get(), &VideoQueue::videoRemoved, this, &MainWindow::onVideoRemoved);
    connect(m_videoQueue.get(), &VideoQueue::statusChanged, this, &MainWindow::onStatusChanged);
    connect(m_videoQueue.get(), &VideoQueue::statisticsUpdated, this, &MainWindow::onStatisticsUpdated);
    connect(m_videoQueue.get(), &VideoQueue::queueCleared, this, &MainWindow::onQueueCleared);

    // Post-processing signals
    connect(m_enablePostProcessingCheckBox, &QCheckBox::toggled, this, &MainWindow::onEnablePostProcessingToggled);
    connect(m_deleteRedundantCheckBox, &QCheckBox::toggled, this, &MainWindow::saveConfiguration);
    connect(m_compareExcludedCheckBox, &QCheckBox::toggled, this, &MainWindow::saveConfiguration);
#ifdef ONNX_AVAILABLE
    connect(m_enableMLClassificationCheckBox, &QCheckBox::toggled, this, &MainWindow::saveConfiguration);
#endif
    connect(m_manualPostProcessingButton, &QPushButton::clicked, this, &MainWindow::onManualPostProcessingClicked);
}

void MainWindow::loadConfiguration()
{
    m_config = m_configManager->loadConfig();
    const QSignalBlocker outputBlock(m_outputDirEdit);
    const QSignalBlocker postBlock(m_enablePostProcessingCheckBox);
    const QSignalBlocker redundantBlock(m_deleteRedundantCheckBox);
    const QSignalBlocker excludedBlock(m_compareExcludedCheckBox);
#ifdef ONNX_AVAILABLE
    const QSignalBlocker mlBlock(m_enableMLClassificationCheckBox);
#endif
    // Update output directory in main window
    m_outputDirEdit->setText(m_config.outputDirectory);

    // Update post-processing checkboxes
    m_enablePostProcessingCheckBox->setChecked(m_config.enablePostProcessing);
    m_deleteRedundantCheckBox->setChecked(m_config.deleteRedundant);
    m_compareExcludedCheckBox->setChecked(m_config.compareExcluded);

#ifdef ONNX_AVAILABLE
    m_enableMLClassificationCheckBox->setChecked(m_config.enableMLClassification);
#endif

    // Update ML model info
    updateMLModelInfo();

    // Update checkbox enabled states without writing partially loaded values.
    const bool enabled = m_config.enablePostProcessing;
    m_deleteRedundantCheckBox->setEnabled(enabled);
    m_compareExcludedCheckBox->setEnabled(enabled);
#ifdef ONNX_AVAILABLE
    m_enableMLClassificationCheckBox->setEnabled(enabled);
#endif
    if (!QFileInfo::exists(ConfigManager::settingsFilePath()))
        saveConfiguration();
}

void MainWindow::saveConfiguration()
{
    // Save output directory from main window
    m_config.outputDirectory = m_outputDirEdit->text();

    // Save post-processing settings
    m_config.enablePostProcessing = m_enablePostProcessingCheckBox->isChecked();
    m_config.deleteRedundant = m_deleteRedundantCheckBox->isChecked();
    m_config.compareExcluded = m_compareExcludedCheckBox->isChecked();

#ifdef ONNX_AVAILABLE
    m_config.enableMLClassification = m_enableMLClassificationCheckBox->isChecked();
#endif

    if (!m_configManager->saveConfig(m_config))
        logMessage("Cannot save settings: " + ConfigManager::settingsFilePath());
}


void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_processingThread && m_processingThread->isProcessing()) {
        m_processingThread->forceStop();
        m_processingThread->wait(5000);
    }
    saveConfiguration();
    event->accept();
}

// Slot implementations
void MainWindow::onAddVideosClicked()
{
    if (m_processingThread->isRunning()) return;
    QStringList fileNames = QFileDialog::getOpenFileNames(this,
        UILanguage::text("Select Video Files"),
        QString(),
        UILanguage::text("Video Files (*.mp4 *.avi *.mov *.mkv *.wmv *.flv *.webm);;All Files (*)"));

    for (const QString& fileName : fileNames) {
        int index = m_videoQueue->addVideo(fileName);
        if (index >= 0) {
            logMessage(QString("Added video: %1").arg(QFileInfo(fileName).fileName()));
            m_queueTable->setCurrentCell(index, COL_FILENAME);
            m_queueTable->selectRow(index);
        } else {
            logMessage(QString("Failed to add video: %1").arg(QFileInfo(fileName).fileName()));
        }
    }
}

void MainWindow::onRemoveVideoClicked()
{
    if (m_processingThread->isRunning()) return;
    int currentRow = m_queueTable->currentRow();
    if (currentRow >= 0) {
        VideoQueueItem* video = m_videoQueue->getVideo(currentRow);
        if (video) {
            QString fileName = video->fileName;
            if (m_videoQueue->removeVideo(currentRow)) {
                logMessage(QString("Removed video: %1").arg(fileName));
            } else {
                logMessage(QString("Cannot remove video (currently processing): %1").arg(fileName));
            }
        }
    }
}

void MainWindow::queueNewPass(int row)
{
    auto* video=m_videoQueue->getVideo(row);
    if(!video || m_processingThread->isRunning())return;
    if(isCompletedStatus(video->status) || video->status==ProcessingStatus::Error) {
        video->errorMessage.clear();
        video->decodeReport.clear();
        video->movedToTrash=video->movedByPHash=video->movedByML=0;
        video->extractedSlides=0;
        video->startTime={};video->endTime={};video->processingTimeSeconds=0;
        m_videoQueue->updateStatus(row,ProcessingStatus::Queued);
        logMessage("Queued a new pass. Existing results will stay in "+video->outputDirectory);
    }
    updateControlButtons();
}

void MainWindow::onSetAnalysisAreaClicked()
{
    if (m_processingThread->isRunning()) return;
    const int row = m_queueTable->currentRow();
    auto* video = m_videoQueue->getVideo(row);
    if (!video) return;
    AnalysisRegions areas = video->analysisRegions;
    if (!editAnalysisRegions(this, video->filePath, areas)) return;
    video->analysisRegions = areas;
    queueNewPass(row);
    logMessage(QString("Analysis areas for %1: %2 include, %3 exclude")
                        .arg(video->fileName).arg(areas.includes.size()).arg(areas.exclusions.size()));
    updateControlButtons();
}

void MainWindow::onStartClicked()
{
    if (m_processingThread->isRunning() || m_videoQueue->isEmpty()) {
        return;
    }

    // Reset any error videos back to queued status for retry
    m_videoQueue->resetErrorVideos();

    // Save output directory and update processing thread with current config
    saveConfiguration();
    QSettings exportSettings(SettingsStore::filePath(), QSettings::IniFormat);
    exportSettings.beginGroup("export/video");
    for(int row=0;row<m_videoQueue->size();++row){
        auto* video=m_videoQueue->getVideo(row);
        video->captureCrf=std::clamp(exportSettings.value("crf",20).toInt(),0,51);
        video->captureRepeat=std::max(0,exportSettings.value("repeatSeconds",120).toInt());
    }
    m_processingThread->updateConfig(m_config);
    m_processingThread->startProcessing();
    updateControlButtons();
}

void MainWindow::onPauseClicked()
{
    m_processingThread->forceStop();
}

void MainWindow::onResetClicked()
{
    if (m_processingThread->isRunning()) {
        return;
    }

    m_videoQueue->clearCompleted();
    logMessage("Queue reset - cleared completed and error items");

    // Update queue table to reflect cleared items
    updateQueueTable();
}

void MainWindow::onOutputDirBrowseClicked()
{
    QString dir = QFileDialog::getExistingDirectory(this,
        UILanguage::text("Select Output Directory"),
        m_outputDirEdit->text());

    if (!dir.isEmpty()) {
        m_outputDirEdit->setText(dir);
    }
}

void MainWindow::onSettingsClicked()
{
    SettingsDialog dialog(m_config, m_configManager.get(), 0, this);
    connect(&dialog, &SettingsDialog::statusMessage, this, [this](const QString& message) {
        logMessage(message);
    });
    connect(&dialog, &SettingsDialog::configApplied, this, [this]() {
        loadConfiguration();
        m_processingThread->updateConfig(m_config);
        logMessage("Settings updated");
    });
    dialog.exec();
}

// Processing thread slots
void MainWindow::onProcessingStarted()
{
    logMessage("Processing started");
    updateControlButtons();
}

void MainWindow::onProcessingPaused()
{
    logMessage("Processing paused");
    updateControlButtons();
}

void MainWindow::onProcessingStopped()
{
    logMessage("Processing stopped");
    updateControlButtons();
    resetProgressBars(-1);
}

void MainWindow::onVideoProcessingStarted(int videoIndex)
{
    VideoQueueItem* video = m_videoQueue->getVideo(videoIndex);
    if (video) {
        logMessage(QString("Started processing: %1").arg(video->fileName));
        resetProgressBars(videoIndex);
    }
}

void MainWindow::onVideoProcessingCompleted(int videoIndex, int slidesExtracted)
{
    VideoQueueItem* video = m_videoQueue->getVideo(videoIndex);
    if (video) {
        logMessage(QString("Completed: %1 (%2 slides extracted)")
                           .arg(video->fileName).arg(slidesExtracted));

        if(!video->decodeReport.isEmpty())logMessage("Decode warnings: "+video->decodeReport);
        // Perform post-processing if enabled
        if (m_config.enablePostProcessing) {
            performPostProcessing(videoIndex);
        }
    }
}

void MainWindow::onVideoProcessingError(int videoIndex, const QString& error)
{
    VideoQueueItem* video = m_videoQueue->getVideo(videoIndex);
    if (video) {
        logMessage(QString("Error processing %1: %2")
                           .arg(video->fileName).arg(error));
    }
}

void MainWindow::onFrameExtractionProgress(int videoIndex, double percentage)
{
    updateFrameExtractionProgress(videoIndex, percentage);
}

void MainWindow::onSSIMCalculationProgress(int videoIndex, int current, int total)
{
    double percentage = (total > 0) ? (double)current / total * 100.0 : 0.0;
    updateSlideProcessingProgress(videoIndex, percentage);
}

void MainWindow::onSlideDetectionProgress(int videoIndex, int current, int total)
{
    double percentage = (total > 0) ? (double)current / total * 100.0 : 0.0;
    updateSlideProcessingProgress(videoIndex, percentage);
}

void MainWindow::onVideoInfoLogged(int videoIndex, const QString& info)
{
    Q_UNUSED(videoIndex)
    logMessage(info);
}

// Video queue slots
void MainWindow::onVideoAdded(int index)
{
    if(auto* video=m_videoQueue->getVideo(index)){
        video->captureMode=QFileInfo::exists(MotionMap::reviewPath(MotionMap::sidecar(video->filePath)))
            ? CaptureMode::Reviewed : CaptureMode::Auto;
    }
    updateQueueTable();
    updateControlButtons();
}

void MainWindow::onVideoRemoved(int index)
{
    Q_UNUSED(index)
    updateQueueTable();
    updateControlButtons();
}

void MainWindow::onStatusChanged(int index, ProcessingStatus status)
{
    Q_UNUSED(index)
    Q_UNUSED(status)
    updateQueueTable();
}

void MainWindow::onStatisticsUpdated(int index)
{
    Q_UNUSED(index)
    updateQueueTable();
}

void MainWindow::onQueueCleared()
{
    updateQueueTable();
    updateControlButtons();
}

void MainWindow::updateUI()
{
    // This is called periodically to update the UI
    updateControlButtons();
}

void MainWindow::updateControlButtons()
{
    bool isProcessing = m_processingThread->isRunning();
    bool hasVideos = !m_videoQueue->isEmpty();
    bool hasQueuedVideos = (m_videoQueue->getNextToProcess() >= 0);

    m_startButton->setEnabled(!isProcessing && hasQueuedVideos);
    m_pauseButton->setEnabled(isProcessing);
    m_resetButton->setEnabled(!isProcessing && hasVideos);

    // Update remove button
    int currentRow = m_queueTable->currentRow();
    bool canRemove = false;
    if (currentRow >= 0) {
        VideoQueueItem* video = m_videoQueue->getVideo(currentRow);
        if (video) {
            ProcessingStatus status = video->status;
            canRemove = (status != ProcessingStatus::Processing);
        }
    }
    m_removeVideoButton->setEnabled(!isProcessing && canRemove);
    m_addVideosButton->setEnabled(!isProcessing);
    m_outputDirEdit->setEnabled(!isProcessing);
    m_outputDirBrowseButton->setEnabled(!isProcessing);
    m_settingsButton->setEnabled(!isProcessing);
    m_manualPostProcessingButton->setEnabled(!isProcessing);
    m_reviewSlidesButton->setEnabled(!isProcessing);
    m_pdfMakerButton->setEnabled(!isProcessing);
    m_enablePostProcessingCheckBox->setEnabled(!isProcessing);
    m_deleteRedundantCheckBox->setEnabled(!isProcessing && m_config.enablePostProcessing);
    m_compareExcludedCheckBox->setEnabled(!isProcessing && m_config.enablePostProcessing);
#ifdef ONNX_AVAILABLE
    m_enableMLClassificationCheckBox->setEnabled(!isProcessing && m_config.enablePostProcessing);
#endif
    const auto* selected = m_videoQueue->getVideo(currentRow);
    m_analysisAreaButton->setEnabled(!isProcessing && selected);
    m_videoEditor->setEnabled(!isProcessing && selected);
    m_captureMode->setEnabled(!isProcessing && selected);
    m_captureMode->setCurrentIndex(selected ? int(selected->captureMode) : -1);
    m_analysisAreaLabel->setText(!selected ? UILanguage::text("Select a video") :
        selected->analysisRegions.active()
            ? UILanguage::text("%1 include / %2 exclude").arg(selected->analysisRegions.includes.size())
                                               .arg(selected->analysisRegions.exclusions.size())
            : UILanguage::text("Full frame"));
}

void MainWindow::updateQueueTable()
{
    const auto& videos = m_videoQueue->getAllVideos();
    m_queueTable->setRowCount(static_cast<int>(videos.size()));

    for (int i = 0; i < static_cast<int>(videos.size()); ++i) {
        populateQueueRow(i, videos[i]);
    }

    // Note: Column widths are set in setupQueueSection() and should not be auto-resized
}

void MainWindow::populateQueueRow(int row, const VideoQueueItem& video)
{
    const bool ppEnabled = m_config.enablePostProcessing;
    const bool completed = (isCompletedStatus(video.status));

    // Post-processing counts only make sense once PP ran to completion.
    auto ppCount = [&](int value) -> QString {
        return (ppEnabled && completed) ? QString::number(value) : QStringLiteral("-");
    };

    const QString timeStr = (video.processingTimeSeconds > 0)
        ? QString::number(video.processingTimeSeconds, 'f', 1) : QStringLiteral("-");

    m_queueTable->setItem(row, COL_FILENAME, new QTableWidgetItem(video.fileName));
    m_queueTable->setItem(row, COL_STATUS, new QTableWidgetItem(UILanguage::text(VideoQueue::getStatusString(video.status))));
    m_queueTable->setItem(row, COL_TIME, new QTableWidgetItem(timeStr));
    m_queueTable->setItem(row, COL_EXTRACTED, new QTableWidgetItem(QString::number(video.extractedSlides)));
    m_queueTable->setItem(row, COL_PHASH, new QTableWidgetItem(ppCount(video.movedByPHash)));
    m_queueTable->setItem(row, COL_ML, new QTableWidgetItem(ppCount(video.movedByML)));
    m_queueTable->setItem(row, COL_SAVED, new QTableWidgetItem(ppCount(video.extractedSlides - video.movedToTrash)));

    const QColor rowColor = rowColorForStatus(video.status);
    for (int col = 0; col < m_queueTable->columnCount(); ++col) {
        if (m_queueTable->item(row, col)) {
            m_queueTable->item(row, col)->setBackground(rowColor);
        }
    }
}

QColor MainWindow::rowColorForStatus(ProcessingStatus status) const
{
    const QPalette pal = this->palette();
    // "Dark theme" when the window text is light.
    const bool darkTheme = pal.color(QPalette::WindowText).lightness() > 128;

    switch (status) {
        case ProcessingStatus::Queued:
            return pal.color(QPalette::AlternateBase);
        case ProcessingStatus::Processing:
            return darkTheme ? QColor(80, 80, 20) : QColor(255, 255, 200);  // yellow tint
        case ProcessingStatus::Completed:
            return darkTheme ? QColor(20, 80, 20) : QColor(200, 255, 200);  // green tint
        case ProcessingStatus::CompletedWithWarnings:
            return darkTheme ? QColor(80, 80, 20) : QColor(255, 255, 200);
        case ProcessingStatus::Error:
            return darkTheme ? QColor(80, 20, 20) : QColor(255, 200, 200);  // red tint
    }
    return pal.color(QPalette::AlternateBase);
}

void MainWindow::updateFrameExtractionProgress(int videoIndex, double percentage)
{
    // Update frame extraction progress
    if (percentage >= 0) {
        int intPercentage = static_cast<int>(percentage);
        // Only update if the integer percentage has changed to prevent shaking
        if (intPercentage != m_lastFrameExtractionProgress) {
            m_lastFrameExtractionProgress = intPercentage;
            m_frameExtractionProgressBar->setValue(intPercentage);
            m_frameExtractionPercentLabel->setText(QString("%1%").arg(intPercentage));
        }
    } else {
        m_lastFrameExtractionProgress = -1;
        m_frameExtractionProgressBar->setValue(0);
        m_frameExtractionPercentLabel->setText("0%");
    }
}

void MainWindow::updateSlideProcessingProgress(int videoIndex, double percentage)
{
    // Update slide processing progress
    if (percentage >= 0) {
        int intPercentage = static_cast<int>(percentage);
        // Only update if the integer percentage has changed to prevent shaking
        if (intPercentage != m_lastSlideProcessingProgress) {
            m_lastSlideProcessingProgress = intPercentage;
            m_slideProcessingProgressBar->setValue(intPercentage);
            m_slideProcessingPercentLabel->setText(QString("%1%").arg(intPercentage));
        }
    } else {
        m_lastSlideProcessingProgress = -1;
        m_slideProcessingProgressBar->setValue(0);
        m_slideProcessingPercentLabel->setText("0%");
    }
}

void MainWindow::resetProgressBars(int videoIndex)
{
    // Reset both progress bars
    m_lastFrameExtractionProgress = -1;
    m_lastSlideProcessingProgress = -1;
    m_frameExtractionProgressBar->setValue(0);
    m_frameExtractionPercentLabel->setText("0%");
    m_slideProcessingProgressBar->setValue(0);
    m_slideProcessingPercentLabel->setText("0%");
}

void MainWindow::updateMLModelInfo()
{
#ifdef ONNX_AVAILABLE
    QString modelPath = m_config.mlModelPath;
    QString modelName;

    if (modelPath.startsWith(":/")) {
        modelName = UILanguage::text("Built-in - MobileNetV4 (slide_classifier_mobilenetv4_v1.onnx)");
    } else {
        QFileInfo fileInfo(modelPath);
        modelName = UILanguage::text("Custom - ") + fileInfo.fileName();
    }

    m_mlModelInfoLabel->setText(UILanguage::text("Currently using: %1").arg(modelName));
#else
    m_mlModelInfoLabel->setText(UILanguage::text("ONNX Runtime not available - ML classification disabled"));
#endif
}

void MainWindow::connectPostProcessingLog(ProcessingPipeline& pipeline)
{
    // ML removals are surfaced individually; pHash removals stay quiet.
    connect(&pipeline, &ProcessingPipeline::imageMovedToTrash, this,
            [this](const QString& filePath, const QString& reason) {
        if (reason.startsWith("ML:")) {
            QFileInfo fileInfo(filePath);
            logMessage(QString("  ML removed: %1 - %2").arg(fileInfo.fileName()).arg(reason));
        }
    });
    connect(&pipeline, &ProcessingPipeline::mlClassificationStarted, this,
            [this](const QString& executionProvider) {
        logMessage(QString("ML Classification: Enabled (Using %1)").arg(executionProvider));
    });
    connect(&pipeline, &ProcessingPipeline::mlClassificationFailed, this,
            [this](const QString& errorMessage) {
        logMessage(QString("ML Classification: Failed - %1").arg(errorMessage));
    });
}

void MainWindow::performPostProcessing(int videoIndex)
{
    if (!m_config.enablePostProcessing) {
        return;
    }

    VideoQueueItem* video = m_videoQueue->getVideo(videoIndex);
    if (!video || video->outputDirectory.isEmpty()) {
        return;
    }

    logMessage(QString("Starting post-processing for: %1").arg(video->fileName));

    // Load exclusion list
    QList<ExclusionEntry> exclusionList = m_configManager->loadExclusionList();

    // Run post-processing through the shared pipeline
    ProcessingPipeline pipeline;
    connectPostProcessingLog(pipeline);

    ProcessingPipeline::Request request;
    request.imageDir = video->outputDirectory;
    request.deleteRedundant = m_config.deleteRedundant;
    request.compareExcluded = m_config.compareExcluded;
    request.enableML = m_config.enableMLClassification;
    request.exclusionList = exclusionList;
    request.useApplicationTrash = true;
    QDir videoParent(video->outputDirectory);
    videoParent.cdUp();
    request.baseOutputDir = videoParent.absolutePath();

    PostProcessingResult result = pipeline.runPostProcessing(request, m_config);

    // Update video statistics
    video->movedToTrash = result.totalRemoved;
    video->movedByPHash = result.removedByPHash;
    video->movedByML = result.removedByML;

    logMessage(QString("Post-processing complete: %1 images moved to trash (%2 by pHash, %3 by ML)")
        .arg(result.totalRemoved)
        .arg(result.removedByPHash)
        .arg(result.removedByML));

    // Update queue table with post-processing results
    updateQueueTable();
}

void MainWindow::onEnablePostProcessingToggled()
{
    bool enabled = m_enablePostProcessingCheckBox->isChecked();
    m_deleteRedundantCheckBox->setEnabled(enabled);
    m_compareExcludedCheckBox->setEnabled(enabled);
#ifdef ONNX_AVAILABLE
    m_enableMLClassificationCheckBox->setEnabled(enabled);
#endif
    saveConfiguration();
}

void MainWindow::onManualPostProcessingClicked()
{
    QString dir = QFileDialog::getExistingDirectory(this,
        UILanguage::text("Select Folder with Images"),
        m_outputDirEdit->text());

    if (dir.isEmpty()) {
        return;
    }

    logMessage(QString("Starting manual post-processing for: %1").arg(dir));

    // Load exclusion list
    QList<ExclusionEntry> exclusionList = m_configManager->loadExclusionList();

    // Run post-processing through the shared pipeline
    ProcessingPipeline pipeline;
    connectPostProcessingLog(pipeline);

    ProcessingPipeline::Request request;
    request.imageDir = dir;
    request.deleteRedundant = m_config.deleteRedundant;
    request.compareExcluded = m_config.compareExcluded;
    request.enableML = m_config.enableMLClassification;
    request.exclusionList = exclusionList;
    request.useApplicationTrash = true;
    request.baseOutputDir = m_config.outputDirectory;

    PostProcessingResult result = pipeline.runPostProcessing(request, m_config);

    logMessage(QString("Manual post-processing complete: %1 images moved to trash (%2 by pHash, %3 by ML)")
        .arg(result.totalRemoved)
        .arg(result.removedByPHash)
        .arg(result.removedByML));
}

void MainWindow::onReviewSlidesClicked()
{
    ReviewSlidesDialog dialog(m_config.outputDirectory, true /* emptyTrashToSystemTrash */,
                              m_config.jpegQuality, m_config.autoCrop, this);

    connect(&dialog, &ReviewSlidesDialog::statusMessage, this, [this](const QString& message) {
        logMessage(message);
    });

    connect(&dialog, &ReviewSlidesDialog::filesRestored, this, [this](int count) {
        logMessage(QString("Restored %1 file(s) from trash").arg(count));
    });

    connect(&dialog, &ReviewSlidesDialog::filesDeleted, this, [this](int count) {
        logMessage(QString("Deleted %1 file(s)").arg(count));
    });

    connect(&dialog, &ReviewSlidesDialog::trashEmptied, this, [this]() {
        logMessage("Trash emptied");
    });

    dialog.exec();
}

void MainWindow::onPdfMakerClicked()
{
    PdfMakerDialog dialog(m_config.outputDirectory, this);

    connect(&dialog, &PdfMakerDialog::statusMessage, this, [this](const QString& message) {
        logMessage(message);
    });

    dialog.exec();
}
