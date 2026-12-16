#include "uilanguage.h"
#include "reviewslidesdialog.h"
#include "trashmanager.h"
#include "trashmetadata.h"
#include "timelinemetadata.h"
#include "cropmanager.h"
#include "cropmetadata.h"
#include "cropimageview.h"
#include "autocropdetector.h"
#include "postprocessor.h"
#include "processingpipeline.h"
#include "configmanager.h"
#include "naturalsorter.h"
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QHash>
#include <QImage>
#include <QMenu>
#include <QMimeData>
#include <QProcess>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyle>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QMap>
#include <QVariant>
#include <QResizeEvent>
#include <QPixmap>
#include <QRegularExpression>
#include <QDebug>
#include <algorithm>

ReviewSlidesDialog::ReviewSlidesDialog(const QString& baseOutputDir,
                                       bool emptyTrashToSystemTrash,
                                       int jpegQuality,
                                       const AutoCropConfig& autoCropConfig,
                                       QWidget* parent)
    : QDialog(parent),
      m_baseOutputDir(baseOutputDir),
      m_emptyTrashToSystemTrash(emptyTrashToSystemTrash),
      m_jpegQuality(jpegQuality),
      m_autoCropConfig(autoCropConfig),
      m_thumbnailWidth(ReviewItemWidget::kDefaultThumbnailWidth),
      m_lastLaidOutColumns(0)
{
    setupUI();
    connectSignals();
    loadFolders();
}

ReviewSlidesDialog::~ReviewSlidesDialog() = default;

void ReviewSlidesDialog::setupUI()
{
    setWindowTitle(UILanguage::text("Slides Review"));
    resize(1010, 800);

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    // Each inner page already has its own QVBoxLayout with default margins;
    // letting this outer layout add another layer of margins on top doubles
    // the spacing around the page content (most visibly: the bottom row sits
    // higher than in dialogs without a QStackedWidget). Drop the outer margins
    // so the page layout is the sole source of dialog-edge padding.
    mainLayout->setContentsMargins(0, 0, 0, 0);

    m_stack = new QStackedWidget(this);

    setupFoldersPage();
    setupImagesPage();
    setupViewerPage();

    m_stack->addWidget(m_foldersPage);
    m_stack->addWidget(m_imagesPage);
    m_stack->addWidget(m_viewerPage);
    m_stack->setCurrentIndex(0);

    mainLayout->addWidget(m_stack);
}

void ReviewSlidesDialog::setupFoldersPage()
{
    m_foldersPage = new QWidget(this);
    QVBoxLayout* layout = new QVBoxLayout(m_foldersPage);

    QHBoxLayout* topLayout = new QHBoxLayout();
    QLabel* heading = new QLabel(UILanguage::text("Folders"), m_foldersPage);
    heading->setStyleSheet("QLabel { font-size: 16px; font-weight: bold; }");
    topLayout->addWidget(heading);
    topLayout->addStretch();
    layout->addLayout(topLayout);

    m_folderTable = new QTableWidget(m_foldersPage);
    m_folderTable->setColumnCount(5);
    m_folderTable->setHorizontalHeaderLabels({"", UILanguage::text("Folder Name"), UILanguage::text("Extracted"), UILanguage::text("Removed"), ""});
    m_folderTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_folderTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_folderTable->setAlternatingRowColors(true);
    m_folderTable->verticalHeader()->setVisible(false);
    m_folderTable->setEditTriggers(QAbstractItemView::NoEditTriggers);

    QHeaderView* header = m_folderTable->horizontalHeader();
    header->setSectionResizeMode(F_SELECT, QHeaderView::Fixed);
    header->setSectionResizeMode(F_NAME, QHeaderView::Stretch);
    header->setSectionResizeMode(F_EXTRACTED, QHeaderView::Fixed);
    header->setSectionResizeMode(F_REMOVED, QHeaderView::Fixed);
    header->setSectionResizeMode(F_REVIEW, QHeaderView::Fixed);
    m_folderTable->setColumnWidth(F_SELECT, 40);
    m_folderTable->setColumnWidth(F_EXTRACTED, 90);
    m_folderTable->setColumnWidth(F_REMOVED, 90);
    m_folderTable->setColumnWidth(F_REVIEW, 90);

    layout->addWidget(m_folderTable);

    QHBoxLayout* buttonLayout = new QHBoxLayout();

    m_folderSelectionLabel = new QLabel(UILanguage::text("Selected: 0 folders"), m_foldersPage);
    buttonLayout->addWidget(m_folderSelectionLabel);

    m_toggleSelectFoldersButton = new QPushButton(UILanguage::text("Select All"), m_foldersPage);
    buttonLayout->addWidget(m_toggleSelectFoldersButton);

    buttonLayout->addStretch();

    m_foldersRefreshButton = new QPushButton(UILanguage::text("Refresh"), m_foldersPage);
    buttonLayout->addWidget(m_foldersRefreshButton);

    m_closeFoldersButton = new QPushButton(UILanguage::text("Close"), m_foldersPage);
    buttonLayout->addWidget(m_closeFoldersButton);

    m_deleteFolderButton = new QPushButton(UILanguage::text("Delete Folder"), m_foldersPage);
    m_deleteFolderButton->setEnabled(false);
    m_deleteFolderButton->setToolTip(UILanguage::text("Move the selected folders and their trash entries to the system trash"));
    buttonLayout->addWidget(m_deleteFolderButton);

    m_emptyTrashFoldersButton = new QPushButton(UILanguage::text("Empty Trash"), m_foldersPage);
    m_emptyTrashFoldersButton->setEnabled(false);
    m_emptyTrashFoldersButton->setToolTip(m_emptyTrashToSystemTrash ? UILanguage::text("Move the selected folders' trash to the system recycle bin") : UILanguage::text("Permanently delete the selected folders' trashed files"));
    buttonLayout->addWidget(m_emptyTrashFoldersButton);

    layout->addLayout(buttonLayout);
}

void ReviewSlidesDialog::setupImagesPage()
{
    m_imagesPage = new QWidget(this);
    QVBoxLayout* layout = new QVBoxLayout(m_imagesPage);

    // Top bar: Back + folder title + filters
    QHBoxLayout* topLayout = new QHBoxLayout();

    m_backButton = new QPushButton(UILanguage::text("< Back"), m_imagesPage);
    topLayout->addWidget(m_backButton);

    m_openFolderButton = new QPushButton(style()->standardIcon(QStyle::SP_DirOpenIcon),
                                         UILanguage::text("Open Folder"), m_imagesPage);
    topLayout->addWidget(m_openFolderButton);

    topLayout->addWidget(new QLabel(UILanguage::text("Show:"), m_imagesPage));
    m_showFilterCombo = new QComboBox(m_imagesPage);
    m_showFilterCombo->addItem(UILanguage::text("Context"), static_cast<int>(ShowBoth));
    m_showFilterCombo->addItem(UILanguage::text("Extracted Only"), static_cast<int>(ShowExtractedOnly));
    m_showFilterCombo->addItem(UILanguage::text("Removed Only"), static_cast<int>(ShowRemovedOnly));
    topLayout->addWidget(m_showFilterCombo);

    topLayout->addWidget(new QLabel(UILanguage::text("Reason:"), m_imagesPage));
    m_methodFilterCombo = new QComboBox(m_imagesPage);
    m_methodFilterCombo->addItem(UILanguage::text("All Reasons"), "");
    m_methodFilterCombo->addItem(UILanguage::text("pHash - Duplicate"), "phash_duplicate");
    m_methodFilterCombo->addItem(UILanguage::text("pHash - Excluded"),  "phash_excluded");
    m_methodFilterCombo->addItem(UILanguage::text("ML - Not Slide"),    "ml_not_slide");
    m_methodFilterCombo->addItem(UILanguage::text("ML - May Be Slide"), "ml_maybe_slide");
    m_methodFilterCombo->addItem(UILanguage::text("Manual"),            "manual");
    topLayout->addWidget(m_methodFilterCombo);

    topLayout->addStretch();

    m_applyBaselineButton = new QPushButton(UILanguage::text("Apply Baseline"), m_imagesPage);
    m_applyBaselineButton->setVisible(false);
    m_applyBaselineButton->setToolTip(UILanguage::text("Apply the captured crop baseline to all selected extracted slides"));
    topLayout->addWidget(m_applyBaselineButton);

    m_autoCropSelectedButton = new QPushButton(UILanguage::text("Auto Crop"), m_imagesPage);
    m_autoCropSelectedButton->setEnabled(false);
    m_autoCropSelectedButton->setToolTip(
        UILanguage::text("Auto-detect and crop selected extracted (non-cropped) slides. "
        "Also restores and crops removed ML - May Be Slide items when a slide area is detected; "
        "items where no slide is detected are skipped."));
    topLayout->addWidget(m_autoCropSelectedButton);

    m_restoreCropSelectedButton = new QPushButton(UILanguage::text("Restore Crop"), m_imagesPage);
    m_restoreCropSelectedButton->setEnabled(false);
    m_restoreCropSelectedButton->setToolTip(
        UILanguage::text("Restore originals for all selected cropped slides (skips non-cropped slides)"));
    topLayout->addWidget(m_restoreCropSelectedButton);

    m_removeDuplicateButton = new QPushButton(UILanguage::text("Remove Duplicate"), m_imagesPage);
    m_removeDuplicateButton->setToolTip(
        UILanguage::text("Re-run pHash duplicate removal against this folder's extracted slides "
        "(useful after cropping introduces new visual duplicates)"));
    topLayout->addWidget(m_removeDuplicateButton);

    layout->addLayout(topLayout);

    // Grid in scroll area
    m_scrollArea = new QScrollArea(m_imagesPage);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_gridContainer = new QWidget();
    m_gridLayout = new QGridLayout(m_gridContainer);
    m_gridLayout->setSpacing(15);
    m_gridLayout->setAlignment(Qt::AlignTop | Qt::AlignLeft);

    m_scrollArea->setWidget(m_gridContainer);
    layout->addWidget(m_scrollArea);

    // Bottom button bar
    QHBoxLayout* buttonLayout = new QHBoxLayout();

    m_imageSelectionLabel = new QLabel(UILanguage::text("Selected: 0 items"), m_imagesPage);
    buttonLayout->addWidget(m_imageSelectionLabel);

    m_toggleSelectImagesButton = new QPushButton(UILanguage::text("Select All"), m_imagesPage);
    buttonLayout->addWidget(m_toggleSelectImagesButton);

    buttonLayout->addStretch();

    m_imagesRefreshButton = new QPushButton(UILanguage::text("Refresh"), m_imagesPage);
    m_imagesRefreshButton->setToolTip(UILanguage::text("Refresh screenshots and trash from disk (F5). Existing selections are kept."));
    buttonLayout->addWidget(m_imagesRefreshButton);

    m_closeImagesButton = new QPushButton(UILanguage::text("Close"), m_imagesPage);
    buttonLayout->addWidget(m_closeImagesButton);

    m_emptyTrashFolderButton = new QPushButton(UILanguage::text("Empty Trash"), m_imagesPage);
    m_emptyTrashFolderButton->setToolTip(m_emptyTrashToSystemTrash ? UILanguage::text("Move this folder's trash to the system recycle bin") : UILanguage::text("Permanently delete this folder's trashed files"));
    buttonLayout->addWidget(m_emptyTrashFolderButton);

    m_deleteButton = new QPushButton(UILanguage::text("Delete Selected"), m_imagesPage);
    m_deleteButton->setEnabled(false);
    m_deleteButton->setToolTip(UILanguage::text("Move selected extracted slides to the trash"));
    buttonLayout->addWidget(m_deleteButton);

    m_restoreButton = new QPushButton(UILanguage::text("Restore Selected"), m_imagesPage);
    m_restoreButton->setEnabled(false);
    m_restoreButton->setToolTip(UILanguage::text("Restore selected removed slides to their original folder"));
    buttonLayout->addWidget(m_restoreButton);

    m_thumbSizeSlider = new QSlider(Qt::Horizontal, m_imagesPage);
    m_thumbSizeSlider->setRange(ReviewItemWidget::kMinThumbnailWidth,
                                ReviewItemWidget::kMaxThumbnailWidth);
    m_thumbSizeSlider->setSingleStep(20);
    m_thumbSizeSlider->setPageStep(40);
    m_thumbSizeSlider->setValue(m_thumbnailWidth);
    m_thumbSizeSlider->setFixedWidth(120);
    m_thumbSizeSlider->setFixedHeight(m_restoreButton->sizeHint().height());
    m_thumbSizeSlider->setToolTip(UILanguage::text("Thumbnail size"));
    buttonLayout->addWidget(m_thumbSizeSlider);

    layout->addLayout(buttonLayout);
}

void ReviewSlidesDialog::setupViewerPage()
{
    m_viewerPage = new QWidget(this);
    QVBoxLayout* layout = new QVBoxLayout(m_viewerPage);

    // Top bar: Back + title
    QHBoxLayout* topLayout = new QHBoxLayout();
    m_viewerBackButton = new QPushButton(UILanguage::text("< Back"), m_viewerPage);
    topLayout->addWidget(m_viewerBackButton);

    m_viewerTitleLabel = new QLabel("", m_viewerPage);
    m_viewerTitleLabel->setStyleSheet("QLabel { font-size: 16px; font-weight: bold; }");
    topLayout->addWidget(m_viewerTitleLabel);

    topLayout->addStretch();
    layout->addLayout(topLayout);

    // Image view
    m_cropView = new CropImageView(m_viewerPage);
    layout->addWidget(m_cropView, 1);

    // Action bar
    QHBoxLayout* actionLayout = new QHBoxLayout();
    actionLayout->addStretch();

    m_cropButton = new QPushButton(UILanguage::text("Crop"), m_viewerPage);
    m_cropButton->setToolTip(UILanguage::text("Draw a crop rectangle on this slide"));
    actionLayout->addWidget(m_cropButton);

    m_autoCropButton = new QPushButton(UILanguage::text("Auto Crop"), m_viewerPage);
    m_autoCropButton->setToolTip(UILanguage::text("Detect the slide automatically and pre-fill the crop rectangle"));
    actionLayout->addWidget(m_autoCropButton);

    m_restoreCropButton = new QPushButton(UILanguage::text("Restore Crop"), m_viewerPage);
    m_restoreCropButton->setToolTip(UILanguage::text("Revert to the original (uncropped) image"));
    actionLayout->addWidget(m_restoreCropButton);

    m_recropButton = new QPushButton(UILanguage::text("Recrop"), m_viewerPage);
    m_recropButton->setToolTip(UILanguage::text("Re-edit the crop starting from the original image"));
    actionLayout->addWidget(m_recropButton);

    m_applyCropButton = new QPushButton(UILanguage::text("Apply Crop"), m_viewerPage);
    m_applyCropButton->setToolTip(UILanguage::text("Save the cropped image (replaces the live slide)"));
    actionLayout->addWidget(m_applyCropButton);

    m_cancelCropButton = new QPushButton(UILanguage::text("Cancel"), m_viewerPage);
    m_cancelCropButton->setToolTip(UILanguage::text("Cancel the crop selection"));
    actionLayout->addWidget(m_cancelCropButton);

    layout->addLayout(actionLayout);
}

void ReviewSlidesDialog::connectSignals()
{
    // A round trip through Explorer or an external editor can change either
    // the live folder or the application trash. Never write metadata on refresh.
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive && isVisible())
            QTimer::singleShot(0, this, &ReviewSlidesDialog::refreshAfterReturn);
    });
    auto* refresh = new QShortcut(QKeySequence(Qt::Key_F5), this);
    connect(refresh, &QShortcut::activated, this, [this] {
        if (m_stack->currentWidget() == m_foldersPage) onRefreshFolders();
        else if (m_stack->currentWidget() == m_imagesPage) onRefreshImages();
        else refreshAfterReturn();
    });
    auto* copy = new QShortcut(QKeySequence::Copy, this);
    connect(copy, &QShortcut::activated, this, [this] {
        if (m_stack->currentWidget() == m_imagesPage) copySelectedFiles();
        else if (m_stack->currentWidget() == m_viewerPage) copyImage(viewerPath());
    });
    m_cropView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_cropView, &QWidget::customContextMenuRequested, this, [this](const QPoint& point) {
        if (!m_viewerSelecting) showFileMenu(viewerPath(), m_cropView->mapToGlobal(point));
    });
    connect(m_openFolderButton, &QPushButton::clicked, this, [this] {
        const QString path = QDir(m_baseOutputDir).filePath(m_currentFolderName);
        const bool trashOnly = m_showFilterCombo->currentData().toInt() == ShowRemovedOnly;
        openPath(!trashOnly && QFileInfo(path).isDir() ? path : TrashManager::getTrashDirectory(m_baseOutputDir));
    });

    // Folders page
    connect(m_foldersRefreshButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onRefreshFolders);
    connect(m_folderTable, &QTableWidget::cellChanged, this, &ReviewSlidesDialog::onFolderCheckChanged);
    connect(m_toggleSelectFoldersButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onToggleSelectFolders);
    connect(m_emptyTrashFoldersButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onEmptyTrashFolders);
    connect(m_deleteFolderButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onDeleteSelectedFolders);
    connect(m_closeFoldersButton, &QPushButton::clicked, this, &QDialog::accept);

    // Images page
    connect(m_backButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onBackToFolders);
    connect(m_showFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ReviewSlidesDialog::onShowFilterChanged);
    connect(m_methodFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ReviewSlidesDialog::onMethodFilterChanged);
    connect(m_toggleSelectImagesButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onToggleSelectImages);
    connect(m_restoreButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onRestoreSelected);
    connect(m_deleteButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onDeleteSelected);
    connect(m_emptyTrashFolderButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onEmptyTrashCurrentFolder);
    connect(m_imagesRefreshButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onRefreshImages);
    connect(m_closeImagesButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_thumbSizeSlider, &QSlider::valueChanged,
            this, &ReviewSlidesDialog::onThumbnailSizeChanged);
    connect(m_applyBaselineButton, &QPushButton::clicked,
            this, &ReviewSlidesDialog::onApplyBaseline);
    connect(m_autoCropSelectedButton, &QPushButton::clicked,
            this, &ReviewSlidesDialog::onAutoCropSelected);
    connect(m_restoreCropSelectedButton, &QPushButton::clicked,
            this, &ReviewSlidesDialog::onRestoreCropSelected);
    connect(m_removeDuplicateButton, &QPushButton::clicked,
            this, &ReviewSlidesDialog::onRemoveDuplicates);

    // Viewer page
    connect(m_viewerBackButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onViewerBack);
    connect(m_cropButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onStartCrop);
    connect(m_recropButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onStartCrop);
    connect(m_applyCropButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onApplyCrop);
    connect(m_cancelCropButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onCancelCrop);
    connect(m_restoreCropButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onRestoreCrop);
    connect(m_autoCropButton, &QPushButton::clicked, this, &ReviewSlidesDialog::onAutoCrop);
}

// ==================== Folder enumeration ====================

QStringList ReviewSlidesDialog::enumerateAllFolderNames() const
{
    QSet<QString> folderSet;

    QDir outputDir(m_baseOutputDir);
    QStringList diskFolders = outputDir.entryList(
        QStringList() << "slides_*",
        QDir::Dirs | QDir::NoDotAndDotDot
    );
    for (const QString& f : diskFolders) {
        folderSet.insert(f);
    }

    for (const TrashEntry& entry : m_allEntries) {
        QString folderName = folderNameForEntry(entry);
        if (!folderName.isEmpty()) {
            folderSet.insert(folderName);
        }
    }

    QStringList result = folderSet.values();
    NaturalSorter::sort(result);
    return result;
}

int ReviewSlidesDialog::countExtractedInFolder(const QString& folderPath) const
{
    QDir folder(folderPath);
    if (!folder.exists()) {
        return 0;
    }
    return folder.entryList(
        QStringList() << "slide_*.jpg" << "slide_*.jpeg" << "slide_*.png",
        QDir::Files
    ).count();
}

int ReviewSlidesDialog::countRemovedInFolder(const QString& folderName) const
{
    int count = 0;
    for (const TrashEntry& entry : m_allEntries) {
        if (folderNameForEntry(entry) == folderName) {
            count++;
        }
    }
    return count;
}

QString ReviewSlidesDialog::stripSlidesPrefix(const QString& folderName) const
{
    if (folderName.startsWith("slides_")) {
        return folderName.mid(7);
    }
    return folderName;
}

void ReviewSlidesDialog::loadFolders()
{
    loadTrashEntries();
    loadCropEntries();

    populateFolderTable();
}

void ReviewSlidesDialog::loadTrashEntries()
{
    const auto entries = TrashMetadata::getEntries(TrashManager::getTrashDirectory(m_baseOutputDir));
    m_allEntries.clear();
    QSet<QString> seen;
    // A stale metadata record is not a restorable file. Retain the record on
    // disk so returning a file from the system recycle bin works on refresh.
    for (auto it = entries.crbegin(); it != entries.crend(); ++it) {
        const QString& name = it->trashedFilename;
        if (seen.contains(name) || name.contains('/') || name.contains('\\')) continue;
        const QFileInfo file(it->getTrashedPath(m_baseOutputDir));
        const auto suffix = file.suffix().toLower();
        if (!file.isFile() || (suffix != "jpg" && suffix != "jpeg" && suffix != "png")) continue;
        seen.insert(name);
        m_allEntries.prepend(*it);
    }
}

void ReviewSlidesDialog::loadCropEntries()
{
    QString cropDir = CropManager::cropDirectory(m_baseOutputDir);
    m_allCropEntries = CropMetadata::getEntries(cropDir);
}

QString ReviewSlidesDialog::folderNameForEntry(const TrashEntry& entry)
{
    if (!entry.originalFolder.isEmpty()) {
        return entry.originalFolder;
    }
    return QString("slides_%1").arg(entry.videoName);
}

void ReviewSlidesDialog::rebuildCurrentFolderRemoved()
{
    m_currentFolderRemoved.clear();
    for (const TrashEntry& entry : m_allEntries) {
        if (folderNameForEntry(entry) == m_currentFolderName) {
            m_currentFolderRemoved.append(entry);
        }
    }
}

void ReviewSlidesDialog::reloadCurrentFolderItems(bool forceThumbnails)
{
    loadTrashEntries();
    loadCropEntries();
    rebuildCurrentFolderRemoved();
    loadFolderItems(true, forceThumbnails);
}

bool ReviewSlidesDialog::isLivePathCropped(const QString& livePath, CropEntry* outEntry) const
{
    QFileInfo info(livePath);
    QString liveFilename = info.fileName();
    QString liveFolder = info.dir().dirName();

    QRegularExpression re("^slide_(.+)_(\\d{3,})\\.jpg$");
    QRegularExpressionMatch match = re.match(liveFilename);
    if (!match.hasMatch()) return false;

    QString videoName = match.captured(1);
    QString slideIndex = match.captured(2);

    for (const CropEntry& e : m_allCropEntries) {
        if (e.videoName == videoName && e.slideIndex == slideIndex
            && (e.originalFolder == liveFolder || e.originalFolder.isEmpty())) {
            if (outEntry) *outEntry = e;
            return true;
        }
    }
    return false;
}

void ReviewSlidesDialog::populateFolderTable()
{
    m_folderTable->blockSignals(true);
    m_folderTable->setRowCount(0);

    QStringList folderNames = enumerateAllFolderNames();
    QDir outputDir(m_baseOutputDir);

    for (const QString& folderName : folderNames) {
        QString folderPath = outputDir.filePath(folderName);
        int extractedCount = countExtractedInFolder(folderPath);
        int removedCount = countRemovedInFolder(folderName);

        int row = m_folderTable->rowCount();
        m_folderTable->insertRow(row);

        QTableWidgetItem* checkItem = new QTableWidgetItem();
        checkItem->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        checkItem->setCheckState(Qt::Unchecked);
        checkItem->setData(Qt::UserRole, folderName);
        m_folderTable->setItem(row, F_SELECT, checkItem);

        QString displayName = stripSlidesPrefix(folderName);
        QTableWidgetItem* nameItem = new QTableWidgetItem(displayName);
        nameItem->setToolTip(folderPath);
        m_folderTable->setItem(row, F_NAME, nameItem);

        QTableWidgetItem* extractedItem = new QTableWidgetItem(QString::number(extractedCount));
        extractedItem->setTextAlignment(Qt::AlignCenter);
        m_folderTable->setItem(row, F_EXTRACTED, extractedItem);

        QTableWidgetItem* removedItem = new QTableWidgetItem(QString::number(removedCount));
        removedItem->setTextAlignment(Qt::AlignCenter);
        if (removedCount > 0) {
            removedItem->setForeground(QColor("#d32f2f"));
        }
        m_folderTable->setItem(row, F_REMOVED, removedItem);

        QPushButton* reviewButton = new QPushButton(UILanguage::text("Review"), m_folderTable);
        connect(reviewButton, &QPushButton::clicked, this, [this, row]() {
            onReviewFolder(row);
        });
        m_folderTable->setCellWidget(row, F_REVIEW, reviewButton);
    }

    m_folderTable->blockSignals(false);
    updateFolderSelectionLabel();

    // Remember which folder was last reviewed so navigating back lands on it.
    if (!m_currentFolderName.isEmpty()) {
        for (int i = 0; i < m_folderTable->rowCount(); ++i) {
            QTableWidgetItem* item = m_folderTable->item(i, F_SELECT);
            if (item && item->data(Qt::UserRole).toString() == m_currentFolderName) {
                m_folderTable->selectRow(i);
                m_folderTable->scrollToItem(item, QAbstractItemView::EnsureVisible);
                break;
            }
        }
    }
}

QStringList ReviewSlidesDialog::getCheckedFolderNames() const
{
    QStringList names;
    for (int i = 0; i < m_folderTable->rowCount(); ++i) {
        QTableWidgetItem* item = m_folderTable->item(i, F_SELECT);
        if (item && item->checkState() == Qt::Checked) {
            names.append(item->data(Qt::UserRole).toString());
        }
    }
    return names;
}

void ReviewSlidesDialog::updateFolderSelectionLabel()
{
    int n = getCheckedFolderNames().count();
    m_folderSelectionLabel->setText(UILanguage::text("Selected: %1 folders").arg(n));
    m_emptyTrashFoldersButton->setEnabled(n > 0);
    m_deleteFolderButton->setEnabled(n > 0);

    const int rowCount = m_folderTable->rowCount();
    const bool allChecked = (rowCount > 0 && n == rowCount);
    m_toggleSelectFoldersButton->setText(allChecked ? UILanguage::text("Deselect All") : UILanguage::text("Select All"));
}

// ==================== Folders-page slots ====================

void ReviewSlidesDialog::onFolderCheckChanged(int row, int column)
{
    Q_UNUSED(row);
    if (column == F_SELECT) {
        updateFolderSelectionLabel();
    }
}

void ReviewSlidesDialog::onToggleSelectFolders()
{
    const int rowCount = m_folderTable->rowCount();
    int checkedCount = 0;
    for (int i = 0; i < rowCount; ++i) {
        QTableWidgetItem* item = m_folderTable->item(i, F_SELECT);
        if (item && item->checkState() == Qt::Checked) ++checkedCount;
    }
    const Qt::CheckState newState = (rowCount > 0 && checkedCount == rowCount)
                                        ? Qt::Unchecked : Qt::Checked;
    m_folderTable->blockSignals(true);
    for (int i = 0; i < rowCount; ++i) {
        QTableWidgetItem* item = m_folderTable->item(i, F_SELECT);
        if (item) {
            item->setCheckState(newState);
        }
    }
    m_folderTable->blockSignals(false);
    updateFolderSelectionLabel();
}

void ReviewSlidesDialog::onRefreshFolders()
{
    const QStringList checked = getCheckedFolderNames();
    const int scroll = m_folderTable->verticalScrollBar()->value();
    loadFolders();
    const QSignalBlocker blocker(m_folderTable);
    for (int row = 0; row < m_folderTable->rowCount(); ++row) {
        auto* item = m_folderTable->item(row, F_SELECT);
        if (checked.contains(item->data(Qt::UserRole).toString()))
            item->setCheckState(Qt::Checked);
    }
    m_folderTable->verticalScrollBar()->setValue(scroll);
    updateFolderSelectionLabel();
}

void ReviewSlidesDialog::onRefreshImages()
{
    if (m_currentFolderName.isEmpty()) return;

    reloadCurrentFolderItems(true);
}

QString ReviewSlidesDialog::viewerPath() const
{
    return m_viewerIsExtracted ? m_viewerLivePath : m_viewerTrashedPath;
}

bool ReviewSlidesDialog::viewerFileChanged() const
{
    const QFileInfo file(viewerPath());
    return !file.isFile() || file.size() != m_viewerFileSize ||
           file.lastModified().toMSecsSinceEpoch() != m_viewerModifiedMs;
}

void ReviewSlidesDialog::refreshAfterReturn()
{
    if (!isVisible()) return;
    if (m_stack->currentWidget() == m_foldersPage) {
        onRefreshFolders();
    } else if (m_stack->currentWidget() == m_imagesPage) {
        reloadCurrentFolderItems();
    } else if (!QFileInfo(viewerPath()).isFile()) {
        // Do not let a pending crop recreate an externally deleted file.
        setViewerCropMode(false);
        onViewerBack();
        emit statusMessage(UILanguage::text("Slide removed outside the application. The list has been refreshed."));
    } else if (!m_viewerSelecting || viewerFileChanged()) {
        if (m_viewerSelecting) {
            setViewerCropMode(false);
            const auto message = UILanguage::text("This image changed on disk. Select the crop again.");
            QToolTip::showText(mapToGlobal(rect().center()), message, this);
            emit statusMessage(message);
        }
        loadCropEntries();
        m_viewerIsCropped = m_viewerIsExtracted && isLivePathCropped(m_viewerLivePath);
        refreshViewerImage();
        updateViewerButtons();
    }
}

void ReviewSlidesDialog::fileUnavailable(const QString& path)
{
    const QString message = UILanguage::text("File not found: %1. Refreshing from disk.").arg(QFileInfo(path).fileName());
    emit statusMessage(message);
    QToolTip::showText(mapToGlobal(rect().center()), message, this);
    QTimer::singleShot(0, this, &ReviewSlidesDialog::refreshAfterReturn);
}

void ReviewSlidesDialog::openPath(const QString& path, bool reveal)
{
    const QFileInfo file(path);
    if (!file.exists()) {
        fileUnavailable(path);
        return;
    }
    const QString absolute = file.absoluteFilePath();
    if (reveal) {
#ifdef Q_OS_WIN
        if (QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(absolute)})) return;
#elif defined(Q_OS_MACOS)
        if (QProcess::startDetached("/usr/bin/open", {"-R", absolute})) return;
#endif
    }
    const QString target = reveal ? file.absolutePath() : absolute;
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(target))) {
        const auto message = UILanguage::text("Could not open %1. Check the default application.").arg(target);
        QToolTip::showText(mapToGlobal(rect().center()), message, this);
        emit statusMessage(message);
    }
}

void ReviewSlidesDialog::copySelectedFiles()
{
    QStringList paths;
    for (auto* item : getCheckedItems()) paths << item->getImagePath();
    copyFiles(paths);
}

void ReviewSlidesDialog::copyFiles(const QStringList& paths)
{
    QList<QUrl> urls;
    for (const auto& path : paths) {
        const QFileInfo file(path);
        if (file.isFile()) urls << QUrl::fromLocalFile(file.absoluteFilePath());
    }
    if (!urls.isEmpty()) {
        auto* data = new QMimeData;
        data->setUrls(urls);
        QApplication::clipboard()->setMimeData(data);
    }
    if (urls.size() != paths.size())
        QTimer::singleShot(0, this, &ReviewSlidesDialog::refreshAfterReturn);
    QString message = paths.isEmpty() ? UILanguage::text("Select slides to copy first.")
                                      : UILanguage::text("Copied %1 file(s).").arg(urls.size());
    if (urls.size() < paths.size()) message += UILanguage::text(" Missing: %1.").arg(paths.size() - urls.size());
    emit statusMessage(message);
    QToolTip::showText(mapToGlobal(QPoint(width() / 2, height() - 50)), message, this);
}

void ReviewSlidesDialog::copyImage(const QString& path)
{
    if (!QFileInfo(path).isFile()) {
        fileUnavailable(path);
        return;
    }
    const QImage image(path);
    if (image.isNull()) {
        const auto message = UILanguage::text("Cannot read image: %1").arg(QFileInfo(path).fileName());
        QToolTip::showText(mapToGlobal(rect().center()), message, this);
        emit statusMessage(message);
        return;
    }
    QApplication::clipboard()->setImage(image);
    emit statusMessage(UILanguage::text("Full-resolution image copied to the clipboard."));
}

void ReviewSlidesDialog::showFileMenu(const QString& path, const QPoint& globalPosition)
{
    if (!QFileInfo(path).isFile()) {
        fileUnavailable(path);
        return;
    }
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(UILanguage::text("Open Image"), this, [this, path] { openPath(path); });
    menu->addAction(UILanguage::text("Show in Folder"), this, [this, path] { openPath(path, true); });
    menu->addSeparator();
    // A right click must not silently change which items Delete would affect.
    QStringList paths;
    const bool grid = m_stack->currentWidget() == m_imagesPage;
    if (grid) {
        for (auto* item : getCheckedItems()) paths << item->getImagePath();
    }
    const bool selected = paths.contains(path);
    if (!selected) paths = QStringList{path};
    const auto copyText = paths.size() > 1 ? UILanguage::text("Copy %1 Selected Files").arg(paths.size())
                                           : UILanguage::text("Copy File");
    menu->addAction(copyText + (selected ? "\tCtrl+C" : ""), this, [this, paths] { copyFiles(paths); });
    menu->addAction(grid ? UILanguage::text("Copy Image") : UILanguage::text("Copy Image\tCtrl+C"), this, [this, path] { copyImage(path); });
    menu->popup(globalPosition);
}

void ReviewSlidesDialog::onEmptyTrashFolders()
{
    QStringList selected = getCheckedFolderNames();
    if (selected.isEmpty()) {
        return;
    }

    QString action = m_emptyTrashToSystemTrash ? UILanguage::text("moving to system trash") : UILanguage::text("deleting");
    emit statusMessage(UILanguage::text("Emptying trash for %1 folder(s) (%2)...")
                       .arg(selected.size())
                       .arg(action));

    int totalRemoved = 0;
    for (const QString& folderName : selected) {
        totalRemoved += TrashManager::emptyApplicationTrashForFolder(
            m_baseOutputDir, folderName, m_emptyTrashToSystemTrash);
    }

    if (totalRemoved > 0) {
        emit statusMessage(UILanguage::text("Emptied trash: %1 image(s) %2")
                           .arg(totalRemoved)
                           .arg(m_emptyTrashToSystemTrash ? UILanguage::text("moved to system trash") : UILanguage::text("deleted")));
        emit trashEmptied();
    } else {
        emit statusMessage(UILanguage::text("No items removed from trash"));
    }

    loadFolders();
}

void ReviewSlidesDialog::onDeleteSelectedFolders()
{
    QStringList selected = getCheckedFolderNames();
    if (selected.isEmpty()) {
        return;
    }

    emit statusMessage(UILanguage::text("Deleting %1 folder(s) to system trash...").arg(selected.size()));

    int trashItemsMoved = 0;
    int cropItemsMoved = 0;
    int foldersMoved = 0;
    int folderFailures = 0;

    QDir outputDir(m_baseOutputDir);

    for (const QString& folderName : selected) {
        // Move the corresponding trash entries (and their metadata) to the system trash first
        trashItemsMoved += TrashManager::emptyApplicationTrashForFolder(
            m_baseOutputDir, folderName, true /* moveToSystemTrash */);

        // Move the corresponding crop-backup entries (and their metadata) to system trash
        cropItemsMoved += CropManager::clearCropsForFolder(
            m_baseOutputDir, folderName, true /* moveToSystemTrash */);

        // Move the live folder itself if it still exists on disk
        QString folderPath = outputDir.filePath(folderName);
        if (QFileInfo::exists(folderPath)) {
            if (QFile::moveToTrash(folderPath)) {
                foldersMoved++;
            } else {
                folderFailures++;
                qWarning() << "ReviewSlidesDialog: Failed to move folder to system trash:" << folderPath;
            }
        }

        // If we just removed the folder we last reviewed, drop the saved selection.
        if (m_currentFolderName == folderName) {
            m_currentFolderName.clear();
        }
    }

    if (folderFailures == 0) {
        emit statusMessage(UILanguage::text("Moved %1 folder(s), %2 trash item(s), %3 crop backup(s) to system trash")
                           .arg(foldersMoved).arg(trashItemsMoved).arg(cropItemsMoved));
    } else {
        emit statusMessage(UILanguage::text("Moved %1 folder(s) (%2 failed), %3 trash item(s), %4 crop backup(s) to system trash")
                           .arg(foldersMoved).arg(folderFailures).arg(trashItemsMoved).arg(cropItemsMoved));
    }

    if (trashItemsMoved > 0 || foldersMoved > 0) {
        emit trashEmptied();
    }

    loadFolders();
}

void ReviewSlidesDialog::onReviewFolder(int row)
{
    QTableWidgetItem* item = m_folderTable->item(row, F_SELECT);
    if (!item) return;

    QString folderName = item->data(Qt::UserRole).toString();
    enterImagesPage(folderName);
}

// ==================== Images page ====================

void ReviewSlidesDialog::enterImagesPage(const QString& folderName)
{
    m_currentFolderName = folderName;
    setWindowTitle(UILanguage::text("Slides Review — %1").arg(stripSlidesPrefix(folderName)));

    m_stack->setCurrentIndex(1);
    reloadCurrentFolderItems();
}

void ReviewSlidesDialog::clearImageGrid()
{
    for (ReviewItemWidget* widget : m_itemWidgets) {
        m_gridLayout->removeWidget(widget);
        delete widget;
    }
    m_itemWidgets.clear();
}

void ReviewSlidesDialog::loadFolderItems(bool keepSelection, bool forceThumbnails)
{
    QSet<QString> selected;
    QHash<QString, ReviewItemWidget*> reusable;
    const int scroll = keepSelection ? m_scrollArea->verticalScrollBar()->value() : 0;
    for (auto* widget : m_itemWidgets) {
        m_gridLayout->removeWidget(widget);
        if (keepSelection && widget->isChecked()) selected.insert(widget->getImagePath());
        if (widget->state() == ReviewItemWidget::Extracted)
            reusable.insert(widget->getImagePath(), widget);
        else
            delete widget; // The reason and timestamp may have changed.
    }
    m_itemWidgets.clear();

    int showFilter = m_showFilterCombo->currentData().toInt();
    QString methodFilter = m_methodFilterCombo->currentData().toString();

    QDir outputDir(m_baseOutputDir);
    QString folderPath = outputDir.filePath(m_currentFolderName);

    // Merge extracted + removed into a single list keyed by the original
    // slide filename so they interleave in slide-index order regardless of state.
    struct UnifiedItem {
        QString sortKey;
        bool extracted;
        QString imagePath;
        TrashEntry entry;
    };
    QList<UnifiedItem> items;

    if (showFilter != ShowRemovedOnly) {
        QDir folder(folderPath);
        if (folder.exists()) {
            QStringList images = folder.entryList(
                QStringList() << "slide_*.jpg" << "slide_*.jpeg" << "slide_*.png",
                QDir::Files
            );
            for (const QString& imageName : images) {
                items.append({imageName, true, folder.filePath(imageName), TrashEntry()});
            }
        }
    }

    if (showFilter != ShowExtractedOnly) {
        for (const TrashEntry& entry : m_currentFolderRemoved) {
            if (!methodFilter.isEmpty() && entry.category != methodFilter) {
                continue;
            }
            QString sortKey = QString("slide_%1_%2.jpg").arg(entry.videoName, entry.slideIndex);
            items.append({sortKey, false, QString(), entry});
        }
    }

    std::sort(items.begin(), items.end(), [](const UnifiedItem& a, const UnifiedItem& b) {
        return NaturalSorter::lessThan(a.sortKey, b.sortKey);
    });

    for (const UnifiedItem& item : items) {
        auto* w = item.extracted ? reusable.take(item.imagePath) : nullptr;
        if (w) {
            const QSignalBlocker blocker(w);
            w->setChecked(selected.contains(item.imagePath));
            w->refreshThumbnail(forceThumbnails);
            const bool cropped = isLivePathCropped(item.imagePath);
            if (cropped != w->isCropped()) w->setCropped(cropped);
            m_itemWidgets.append(w);
            continue;
        }
        w = item.extracted ? new ReviewItemWidget(item.imagePath, m_gridContainer)
                           : new ReviewItemWidget(item.entry, m_baseOutputDir, m_gridContainer);
        w->setChecked(selected.contains(w->getImagePath()));
        w->setThumbnailWidth(m_thumbnailWidth);
        if (item.extracted && isLivePathCropped(item.imagePath)) w->setCropped(true);
        w->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(w, &QWidget::customContextMenuRequested, this, [this, w](const QPoint& point) {
            showFileMenu(w->getImagePath(), w->mapToGlobal(point));
        });
        connect(w, &ReviewItemWidget::selectionChanged,
                this, &ReviewSlidesDialog::onItemSelectionChanged);
        connect(w, &ReviewItemWidget::viewClicked, this, [this, w]() {
            enterViewerPage(w);
        });
        connect(w, &ReviewItemWidget::setBaselineClicked, this, [this, w]() {
            onSetBaselineFromItem(w);
        });
        m_itemWidgets.append(w);
    }

    qDeleteAll(reusable);
    m_lastLaidOutColumns = 0;
    relayoutGrid();
    m_gridLayout->activate();
    m_scrollArea->verticalScrollBar()->setValue(scroll);
    const bool showFolder = showFilter != ShowRemovedOnly && QFileInfo(folderPath).isDir();
    m_openFolderButton->setText(showFolder ? UILanguage::text("Open Folder") : UILanguage::text("Open Trash"));
    m_openFolderButton->setToolTip(showFolder
        ? UILanguage::text("Open the screenshots folder. Right-click a slide to locate its exact file.")
        : UILanguage::text("Open the application trash shared by all videos. Right-click a slide to locate its exact file."));
    m_openFolderButton->setEnabled(showFolder || !m_currentFolderRemoved.isEmpty());
    m_emptyTrashFolderButton->setEnabled(!m_currentFolderRemoved.isEmpty());
    setWindowTitle(UILanguage::text("Slides Review — %1 — %2 extracted, %3 in trash")
                       .arg(stripSlidesPrefix(m_currentFolderName))
                       .arg(countExtractedInFolder(folderPath)).arg(m_currentFolderRemoved.size()));

    m_methodFilterCombo->setEnabled(showFilter != ShowExtractedOnly);

    updateImageSelectionLabel();
    updateImageActionButtons();
}

int ReviewSlidesDialog::computeColumns() const
{
    int viewport = m_scrollArea->viewport()->width();
    int spacing = m_gridLayout->spacing();
    QMargins m = m_gridLayout->contentsMargins();
    int avail = viewport - m.left() - m.right();
    int itemWidth = m_thumbnailWidth + 20;
    if (itemWidth <= 0) {
        return 2;
    }
    int n = (avail + spacing) / (itemWidth + spacing);
    return std::max(2, n);
}

void ReviewSlidesDialog::relayoutGrid()
{
    int columns = computeColumns();
    if (columns == m_lastLaidOutColumns && !m_itemWidgets.isEmpty() &&
        m_gridLayout->itemAt(0) != nullptr) {
        return;
    }
    m_lastLaidOutColumns = columns;

    for (ReviewItemWidget* w : m_itemWidgets) {
        m_gridLayout->removeWidget(w);
    }

    int row = 0;
    int col = 0;
    for (ReviewItemWidget* w : m_itemWidgets) {
        m_gridLayout->addWidget(w, row, col);
        col++;
        if (col >= columns) { col = 0; row++; }
    }
}

void ReviewSlidesDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);
    if (m_stack && m_stack->currentIndex() == 1 && !m_itemWidgets.isEmpty()) {
        relayoutGrid();
    }
}

void ReviewSlidesDialog::onThumbnailSizeChanged(int value)
{
    m_thumbnailWidth = value;
    for (ReviewItemWidget* w : m_itemWidgets) {
        w->setThumbnailWidth(value);
    }
    m_lastLaidOutColumns = 0;
    relayoutGrid();
}

void ReviewSlidesDialog::applyImageFilters()
{
    loadFolderItems();
}

QList<ReviewItemWidget*> ReviewSlidesDialog::getCheckedItems() const
{
    QList<ReviewItemWidget*> checked;
    for (ReviewItemWidget* w : m_itemWidgets) {
        if (w->isChecked()) {
            checked.append(w);
        }
    }
    return checked;
}

void ReviewSlidesDialog::updateImageSelectionLabel()
{
    int n = getCheckedItems().count();
    m_imageSelectionLabel->setText(UILanguage::text("Selected: %1 / %2").arg(n).arg(m_itemWidgets.size()));
    m_imageSelectionLabel->setToolTip(UILanguage::text("Ctrl+C copies selected files. Right-click a slide to copy the image."));

    const int total = m_itemWidgets.count();
    const bool allChecked = (total > 0 && n == total);
    m_toggleSelectImagesButton->setText(allChecked ? UILanguage::text("Deselect All") : UILanguage::text("Select All"));
}

void ReviewSlidesDialog::updateImageActionButtons()
{
    int extractedChecked = 0;
    int removedChecked = 0;
    int removedMaybeSlide = 0;       // ml_maybe_slide removed items (auto-crop eligible)
    int removedOtherChecked = 0;     // any removed item with a different category
    for (ReviewItemWidget* w : m_itemWidgets) {
        if (!w->isChecked()) continue;
        if (w->state() == ReviewItemWidget::Extracted) {
            extractedChecked++;
        } else {
            removedChecked++;
            if (w->getEntry().category == "ml_maybe_slide") {
                removedMaybeSlide++;
            } else {
                removedOtherChecked++;
            }
        }
    }
    m_deleteButton->setEnabled(extractedChecked > 0);
    m_restoreButton->setEnabled(removedChecked > 0);
    const bool extractedOnly = (extractedChecked > 0 && removedChecked == 0);
    // Auto Crop: enable iff every checked item is either Extracted or removed ml_maybe_slide,
    // and at least one item is checked.
    const bool autoCropOk = (removedOtherChecked == 0) &&
                            ((extractedChecked + removedMaybeSlide) > 0);
    m_autoCropSelectedButton->setEnabled(autoCropOk);
    m_restoreCropSelectedButton->setEnabled(extractedOnly);
    updateBaselineButtonState();
}

// ==================== Images-page slots ====================

void ReviewSlidesDialog::onBackToFolders()
{
    // Keep m_currentFolderName set so populateFolderTable can re-select the row.
    m_currentFolderRemoved.clear();
    clearImageGrid();
    resetBaselineState();
    loadFolders();
    m_stack->setCurrentIndex(0);
    setWindowTitle(UILanguage::text("Slides Review"));
}

void ReviewSlidesDialog::onShowFilterChanged()
{
    applyImageFilters();
}

void ReviewSlidesDialog::onMethodFilterChanged()
{
    applyImageFilters();
}

void ReviewSlidesDialog::onToggleSelectImages()
{
    const int total = m_itemWidgets.count();
    int checkedCount = 0;
    for (ReviewItemWidget* w : m_itemWidgets) {
        if (w->isChecked()) ++checkedCount;
    }
    const bool selectAll = !(total > 0 && checkedCount == total);
    for (ReviewItemWidget* w : m_itemWidgets) {
        const QSignalBlocker blocker(w);
        w->setChecked(selectAll);
    }
    onItemSelectionChanged();
}

void ReviewSlidesDialog::onItemSelectionChanged()
{
    updateImageSelectionLabel();
    updateImageActionButtons();
}

void ReviewSlidesDialog::onRestoreSelected()
{
    QList<ReviewItemWidget*> checked = getCheckedItems();

    int successCount = 0;
    int failCount = 0;
    int skipped = 0;
    QStringList failedFiles;

    for (ReviewItemWidget* w : checked) {
        if (w->state() != ReviewItemWidget::Removed) {
            skipped++;
            continue;
        }
        QString trashedFilename = w->getTrashedFilename();
        const TrashEntry& entry = w->getEntry();
        const QString originalPath = entry.getOriginalPath(m_baseOutputDir);
        if (TrashManager::restoreFromApplicationTrash(trashedFilename, m_baseOutputDir)) {
            successCount++;
            // Restore resolution to canonical for any matching capture event
            TimelineMetadata::markRestore(
                QFileInfo(originalPath).absolutePath(),
                QFileInfo(originalPath).fileName());
        } else {
            failCount++;
            failedFiles.append(trashedFilename);
        }
    }

    if (successCount == 0 && failCount == 0) {
        emit statusMessage(UILanguage::text("No removed items selected to restore"));
        return;
    }

    if (failCount == 0) {
        emit statusMessage(UILanguage::text("Restored %1 image(s)").arg(successCount));
    } else {
        const auto message = UILanguage::text("Restored %1 image(s). %2 left in trash. Check the original folder and file names.")
                                 .arg(successCount).arg(failCount);
        emit statusMessage(message);
        QToolTip::showText(m_restoreButton->mapToGlobal(QPoint()), message, this);
        qWarning() << "ReviewSlidesDialog: Failed to restore" << failCount << "files:" << failedFiles;
    }

    if (successCount > 0) {
        emit filesRestored(successCount);
    }

    // Reload trash data and rebuild current folder grid
    reloadCurrentFolderItems();
}

void ReviewSlidesDialog::onDeleteSelected()
{
    QList<ReviewItemWidget*> checked = getCheckedItems();

    int successCount = 0;
    int failCount = 0;
    int skipped = 0;

    for (ReviewItemWidget* w : checked) {
        if (w->state() != ReviewItemWidget::Extracted) {
            skipped++;
            continue;
        }
        QString imagePath = w->getImagePath();
        if (TrashManager::moveToApplicationTrash(imagePath, m_baseOutputDir, "manual", "manual", "User deleted")) {
            successCount++;
            TimelineMetadata::markGap(
                QFileInfo(imagePath).absolutePath(),
                QFileInfo(imagePath).fileName(),
                QStringLiteral("manual_trash"));
        } else {
            failCount++;
            qWarning() << "ReviewSlidesDialog: Failed to move to trash:" << imagePath;
        }
    }

    if (successCount == 0 && failCount == 0) {
        emit statusMessage(UILanguage::text("No extracted items selected to delete"));
        return;
    }

    if (failCount == 0) {
        emit statusMessage(UILanguage::text("Deleted %1 image(s)").arg(successCount));
    } else {
        emit statusMessage(UILanguage::text("Deleted %1 image(s), %2 failed").arg(successCount).arg(failCount));
    }

    if (successCount > 0) {
        emit filesDeleted(successCount);
    }

    reloadCurrentFolderItems();
}

void ReviewSlidesDialog::onEmptyTrashCurrentFolder()
{
    if (m_currentFolderName.isEmpty()) return;

    if (m_currentFolderRemoved.isEmpty()) {
        emit statusMessage(UILanguage::text("No removed items in this folder"));
        return;
    }

    QString action = m_emptyTrashToSystemTrash ? UILanguage::text("moving to system trash") : UILanguage::text("deleting");
    emit statusMessage(UILanguage::text("Emptying trash for this folder (%1)...").arg(action));

    int removed = TrashManager::emptyApplicationTrashForFolder(
        m_baseOutputDir, m_currentFolderName, m_emptyTrashToSystemTrash);

    if (removed > 0) {
        emit statusMessage(UILanguage::text("Emptied trash: %1 image(s) %2")
                           .arg(removed)
                           .arg(m_emptyTrashToSystemTrash ? UILanguage::text("moved to system trash") : UILanguage::text("deleted")));
        emit trashEmptied();
    } else {
        emit statusMessage(UILanguage::text("No items removed from trash"));
    }

    reloadCurrentFolderItems();
}

// ==================== Viewer page ====================

void ReviewSlidesDialog::enterViewerPage(ReviewItemWidget* item)
{
    if (!item) return;
    if (!QFileInfo(item->getImagePath()).isFile()) {
        fileUnavailable(item->getImagePath());
        return;
    }

    m_viewerSelecting = false;

    if (item->state() == ReviewItemWidget::Extracted) {
        m_viewerIsExtracted = true;
        m_viewerLivePath = item->getImagePath();
        m_viewerTrashedPath.clear();

        QFileInfo info(m_viewerLivePath);
        m_viewerTitleLabel->setText(info.fileName());
        setWindowTitle(UILanguage::text("Slides Review — %1 — %2")
                       .arg(stripSlidesPrefix(m_currentFolderName), info.fileName()));
        m_viewerIsCropped = isLivePathCropped(m_viewerLivePath);
    } else {
        m_viewerIsExtracted = false;
        m_viewerLivePath.clear();
        const TrashEntry& entry = item->getEntry();
        m_viewerTrashedPath = entry.getTrashedPath(m_baseOutputDir);
        m_viewerTitleLabel->setText(UILanguage::text("%1 (Removed)").arg(entry.getDisplayName()));
        setWindowTitle(UILanguage::text("Slides Review — %1 — %2 (Removed)")
                       .arg(stripSlidesPrefix(m_currentFolderName), entry.getDisplayName()));
        m_viewerIsCropped = false;
    }

    refreshViewerImage();
    updateViewerButtons();
    m_stack->setCurrentIndex(2);
}

void ReviewSlidesDialog::refreshViewerImage()
{
    const QFileInfo file(viewerPath());
    m_viewerFileSize = file.size();
    m_viewerModifiedMs = file.lastModified().toMSecsSinceEpoch();
    m_cropView->setImage(QPixmap::fromImage(QImage(file.filePath())));
    m_cropView->setSelectionMode(false);
}

void ReviewSlidesDialog::setViewerCropMode(bool selecting)
{
    m_viewerSelecting = selecting;
    m_cropView->setSelectionMode(selecting);
    if (!selecting) {
        m_cropView->clearSelection();
    }
    updateViewerButtons();
}

void ReviewSlidesDialog::updateViewerButtons()
{
    bool extracted = m_viewerIsExtracted;
    bool cropped = m_viewerIsCropped;
    bool selecting = m_viewerSelecting;

    // Selecting state: only Apply / Cancel are visible. Back is hidden during selection
    // to prevent accidental data loss; user must explicitly Cancel.
    m_cropButton->setVisible(extracted && !cropped && !selecting);
    m_autoCropButton->setVisible(extracted && !selecting);
    m_restoreCropButton->setVisible(extracted && cropped && !selecting);
    m_recropButton->setVisible(extracted && cropped && !selecting);
    m_applyCropButton->setVisible(extracted && selecting);
    m_cancelCropButton->setVisible(extracted && selecting);

    m_viewerBackButton->setEnabled(!selecting);
}

void ReviewSlidesDialog::onViewerBack()
{
    if (m_viewerSelecting) return; // Should not be reachable when selecting (button disabled).
    // Refresh metadata + folder grid so any thumbnail changes (cropped image + badge) show up.
    m_stack->setCurrentIndex(1);
    reloadCurrentFolderItems();
}

void ReviewSlidesDialog::onStartCrop()
{
    if (!m_viewerIsExtracted) return;

    setViewerCropMode(true);

    // For recrop, pre-populate the previous selection rect.
    if (m_viewerIsCropped) {
        CropEntry entry;
        if (isLivePathCropped(m_viewerLivePath, &entry)) {
            // Show the original (uncropped) image so the user can see the full
            // canvas while re-selecting.
            QString backupPath = entry.getBackupPath(m_baseOutputDir);
            if (QFile::exists(backupPath)) {
                QPixmap backup(backupPath);
                if (!backup.isNull()) {
                    m_cropView->setImage(backup);
                    m_cropView->setSelectionMode(true);
                }
            }
            m_cropView->setInitialSelection(entry.cropRect());
        }
    }
}

void ReviewSlidesDialog::onApplyCrop()
{
    if (!m_viewerIsExtracted || !m_viewerSelecting) return;
    if (viewerFileChanged()) {
        refreshAfterReturn();
        return;
    }

    if (!m_cropView->hasSelection()) {
        emit statusMessage(UILanguage::text("Draw a crop rectangle before applying"));
        return;
    }

    QRect rect = m_cropView->selectionImageRect();
    if (!CropManager::applyCrop(m_viewerLivePath, m_baseOutputDir, rect, m_jpegQuality)) {
        emit statusMessage(UILanguage::text("Failed to apply crop"));
        return;
    }

    emit statusMessage(UILanguage::text("Cropped %1 to %2x%3")
                       .arg(QFileInfo(m_viewerLivePath).fileName())
                       .arg(rect.width()).arg(rect.height()));

    // Reload crop metadata so isLivePathCropped() reflects the new state.
    loadCropEntries();
    m_viewerIsCropped = true;

    // Show the cropped live file in the viewer.
    setViewerCropMode(false);
    refreshViewerImage();
    updateViewerButtons();
}

void ReviewSlidesDialog::onCancelCrop()
{
    if (!m_viewerSelecting) return;
    setViewerCropMode(false);
    // If we were recropping we showed the backup image — restore the live view.
    refreshViewerImage();
    updateViewerButtons();
}

void ReviewSlidesDialog::onRestoreCrop()
{
    if (!m_viewerIsExtracted || !m_viewerIsCropped) return;

    CropEntry entry;
    if (!isLivePathCropped(m_viewerLivePath, &entry)) {
        emit statusMessage(UILanguage::text("No crop entry to restore"));
        return;
    }

    if (!CropManager::restoreCrop(entry.backupFilename, m_baseOutputDir)) {
        emit statusMessage(UILanguage::text("Failed to restore original"));
        return;
    }

    emit statusMessage(UILanguage::text("Restored original for %1").arg(entry.getDisplayName()));

    loadCropEntries();
    m_viewerIsCropped = false;
    refreshViewerImage();
    updateViewerButtons();
}

void ReviewSlidesDialog::onAutoCrop()
{
    if (!m_viewerIsExtracted) return;

    // Choose the source path: if the slide is already cropped, run detection
    // against the original backup (so the user can re-select from the full
    // canvas); otherwise run against the live image.
    QString sourcePath = m_viewerLivePath;
    QPixmap sourcePixmap;
    if (m_viewerIsCropped) {
        CropEntry entry;
        if (isLivePathCropped(m_viewerLivePath, &entry)) {
            const QString backupPath = entry.getBackupPath(m_baseOutputDir);
            if (QFile::exists(backupPath)) {
                sourcePath = backupPath;
                sourcePixmap.load(backupPath);
            }
        }
    }

    if (!m_autoCropDetector) {
        m_autoCropDetector = std::make_unique<AutoCropDetector>(m_autoCropConfig);
    } else {
        m_autoCropDetector->updateConfig(m_autoCropConfig);
    }

    AutoCropResult result = m_autoCropDetector->detect(sourcePath);

    // Show the same image we ran detection against, then enter selection mode.
    if (m_viewerIsCropped && !sourcePixmap.isNull()) {
        m_cropView->setImage(sourcePixmap);
    }
    setViewerCropMode(true);

    if (result.isValid()) {
        m_cropView->setInitialSelection(result.bbox);
        const char* backendName =
            (result.backend == AutoCropResult::Backend::Canny) ? "canny" :
            (result.backend == AutoCropResult::Backend::Yolo)  ? "yolo"  : "none";
        emit statusMessage(UILanguage::text("Auto crop: %1 detected %2x%3 (%4 ms) — review and click Apply Crop")
                           .arg(QString::fromLatin1(backendName))
                           .arg(result.bbox.width())
                           .arg(result.bbox.height())
                           .arg(QString::number(result.durationMs, 'f', 0)));
    } else {
        QString detail = result.errorMessage.isEmpty()
            ? UILanguage::text("no slide detected — draw manually")
            : UILanguage::text("detection failed: %1").arg(UILanguage::message(result.errorMessage));
        emit statusMessage(UILanguage::text("Auto crop: %1").arg(detail));
    }
}

// ==================== Crop baseline ====================

void ReviewSlidesDialog::onSetBaselineFromItem(ReviewItemWidget* item)
{
    if (!item || item->state() != ReviewItemWidget::Extracted || !item->isCropped()) return;

    CropEntry entry;
    if (!isLivePathCropped(item->getImagePath(), &entry)) return;

    QPixmap backupPix(entry.getBackupPath(m_baseOutputDir));
    if (backupPix.isNull()) return;

    m_baselineActive = true;
    m_baselineRectImagePx = entry.cropRect();
    m_baselineSourceSize = backupPix.size();
    m_baselineSourceLabel = entry.getDisplayName();

    item->setChecked(false);
    m_applyBaselineButton->setVisible(true);
    emit statusMessage(UILanguage::text("Baseline captured from %1 — select other extracted slides and click Apply Baseline")
                       .arg(m_baselineSourceLabel));
}

void ReviewSlidesDialog::onApplyBaseline()
{
    if (!m_baselineActive) return;

    QList<ReviewItemWidget*> targets;
    for (ReviewItemWidget* w : m_itemWidgets) {
        if (w->isChecked() && w->state() == ReviewItemWidget::Extracted && !w->isCropped()) {
            targets.append(w);
        }
    }
    if (targets.isEmpty()) {
        emit statusMessage(UILanguage::text("No extracted non-cropped slides selected"));
        return;
    }

    int successCount = 0;
    for (ReviewItemWidget* w : targets) {
        QString livePath = w->getImagePath();
        QPixmap targetPix(livePath);
        if (targetPix.isNull()) continue;

        QRect scaledRect = CropManager::scaleCropRect(
            m_baselineRectImagePx, m_baselineSourceSize, targetPix.size());
        if (scaledRect.isEmpty()) continue;

        if (CropManager::applyCrop(livePath, m_baseOutputDir, scaledRect, m_jpegQuality)) {
            successCount++;
        }
    }

    emit statusMessage(UILanguage::text("Applied baseline crop to %1 of %2 slides")
                       .arg(successCount).arg(targets.size()));

    loadCropEntries();
    resetBaselineState();
    loadFolderItems();
}

void ReviewSlidesDialog::onAutoCropSelected()
{
    QList<ReviewItemWidget*> targets;
    for (ReviewItemWidget* w : m_itemWidgets) {
        if (!w->isChecked()) continue;
        if (w->state() == ReviewItemWidget::Extracted) {
            if (!w->isCropped()) targets.append(w);
        } else if (w->getEntry().category == "ml_maybe_slide") {
            // Removed by ML as may_be_slide — eligible for "restore + auto crop on detection"
            targets.append(w);
        }
    }
    if (targets.isEmpty()) {
        emit statusMessage(UILanguage::text("No eligible slides selected (extracted non-cropped or removed ML - May Be Slide)"));
        return;
    }

    if (!m_autoCropDetector) {
        m_autoCropDetector = std::make_unique<AutoCropDetector>(m_autoCropConfig);
    } else {
        m_autoCropDetector->updateConfig(m_autoCropConfig);
    }

    int successCount = 0;
    int restoredCount = 0;
    int notDetectedCount = 0;
    int failedCount = 0;
    for (ReviewItemWidget* w : targets) {
        if (w->state() == ReviewItemWidget::Extracted) {
            const QString livePath = w->getImagePath();
            AutoCropResult result = m_autoCropDetector->detect(livePath);
            if (!result.isValid()) {
                notDetectedCount++;
                continue;
            }
            if (CropManager::applyCrop(livePath, m_baseOutputDir, result.bbox, m_jpegQuality)) {
                successCount++;
            } else {
                failedCount++;
            }
        } else {
            // Removed ml_maybe_slide: detect on trashed file; if found, restore then crop.
            const TrashEntry& entry = w->getEntry();
            const QString trashedPath = entry.getTrashedPath(m_baseOutputDir);
            AutoCropResult result = m_autoCropDetector->detect(trashedPath);
            if (!result.isValid()) {
                notDetectedCount++;
                continue;
            }
            const QString originalPath = entry.getOriginalPath(m_baseOutputDir);
            if (!TrashManager::restoreFromApplicationTrash(entry.trashedFilename, m_baseOutputDir)) {
                failedCount++;
                continue;
            }
            TimelineMetadata::markRestore(
                QFileInfo(originalPath).absolutePath(),
                QFileInfo(originalPath).fileName());
            if (!CropManager::applyCrop(originalPath, m_baseOutputDir, result.bbox, m_jpegQuality)) {
                // File is restored but crop failed — count as failed; user can crop manually.
                failedCount++;
                continue;
            }
            restoredCount++;
            successCount++;
        }
    }

    QString msg = UILanguage::text("Auto crop: cropped %1 of %2 selected").arg(successCount).arg(targets.size());
    if (restoredCount > 0) msg += UILanguage::text(" (%1 restored from trash)").arg(restoredCount);
    if (notDetectedCount > 0) msg += UILanguage::text(" (%1 skipped, no slide detected)").arg(notDetectedCount);
    if (failedCount > 0) msg += UILanguage::text(" (%1 failed to apply)").arg(failedCount);
    emit statusMessage(msg);

    // Reload trash metadata + current-folder removed list so any items that were
    // restored out of trash disappear from the grid (otherwise stale entries would
    // render as "no preview" alongside the new extracted thumbnails).
    reloadCurrentFolderItems();
}

void ReviewSlidesDialog::onRestoreCropSelected()
{
    QList<CropEntry> targets;
    for (ReviewItemWidget* w : m_itemWidgets) {
        if (!w->isChecked() || w->state() != ReviewItemWidget::Extracted || !w->isCropped()) continue;
        CropEntry entry;
        if (isLivePathCropped(w->getImagePath(), &entry)) {
            targets.append(entry);
        }
    }
    if (targets.isEmpty()) {
        emit statusMessage(UILanguage::text("No cropped slides selected"));
        return;
    }

    int successCount = 0;
    for (const CropEntry& entry : targets) {
        if (CropManager::restoreCrop(entry.backupFilename, m_baseOutputDir)) {
            successCount++;
        }
    }

    emit statusMessage(UILanguage::text("Restored %1 of %2 cropped slides")
                       .arg(successCount).arg(targets.size()));

    loadCropEntries();
    loadFolderItems();
}

void ReviewSlidesDialog::onRemoveDuplicates()
{
    if (m_currentFolderName.isEmpty()) {
        emit statusMessage(UILanguage::text("No folder open"));
        return;
    }

    // Pre-scan to short-circuit on empty folders and to report "X of N" counts.
    QDir folder(QDir(m_baseOutputDir).filePath(m_currentFolderName));
    QStringList names = folder.entryList(
        QStringList() << "slide_*.jpg" << "slide_*.jpeg" << "slide_*.png",
        QDir::Files);
    if (names.isEmpty()) {
        emit statusMessage(UILanguage::text("No extracted slides in this folder"));
        return;
    }

    // Hamming threshold is read fresh on each click so a Settings change while
    // the dialog is open takes effect immediately.
    ConfigManager cfg;
    const AppConfig appCfg = cfg.loadConfig();

    // Run only the pHash duplicate phase through the shared pipeline. ML stays
    // off, so the ML thresholds carried in appCfg are ignored.
    ProcessingPipeline pipeline;
    connect(&pipeline, &ProcessingPipeline::mlClassificationFailed, this,
            [this](const QString& message) { emit statusMessage(message); });
    ProcessingPipeline::Request request;
    request.imageDir = folder.absolutePath();
    request.deleteRedundant = true;
    request.compareExcluded = false;
    request.enableML = false;
    request.useApplicationTrash = true;
    request.baseOutputDir = m_baseOutputDir;
    PostProcessingResult result = pipeline.runPostProcessing(request, appCfg);

    emit statusMessage(UILanguage::text("Remove Duplicate: %1 of %2 slides moved to trash (Hamming ≤ %3)")
                       .arg(result.removedByPHash).arg(names.size()).arg(appCfg.hammingThreshold));

    // Reload trash metadata + current-folder removed list, then refresh the grid
    // so newly-trashed items appear and the extracted thumbnails disappear.
    reloadCurrentFolderItems();
}

void ReviewSlidesDialog::updateBaselineButtonState()
{
    if (m_baselineActive) {
        bool hasTargets = false;
        for (ReviewItemWidget* w : m_itemWidgets) {
            if (w->isChecked() && w->state() == ReviewItemWidget::Extracted && !w->isCropped()) {
                hasTargets = true;
                break;
            }
        }
        m_applyBaselineButton->setEnabled(hasTargets);
    }
}

void ReviewSlidesDialog::resetBaselineState()
{
    m_baselineActive = false;
    m_baselineRectImagePx = QRect();
    m_baselineSourceSize = QSize();
    m_baselineSourceLabel.clear();
    m_applyBaselineButton->setVisible(false);
    m_applyBaselineButton->setEnabled(true);
    updateBaselineButtonState();
}

void ReviewSlidesDialog::refreshWindowTitleForCurrentPage()
{
    if (m_stack->currentIndex() == 0) {
        setWindowTitle(UILanguage::text("Slides Review"));
    } else if (m_stack->currentIndex() == 1) {
        setWindowTitle(UILanguage::text("Slides Review — %1").arg(stripSlidesPrefix(m_currentFolderName)));
    }
    // Viewer page sets its own title with filename in enterViewerPage.
}

// ==================== Natural sorting (duplicated from PdfMakerDialog) ====================

