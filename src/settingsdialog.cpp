#include "uilanguage.h"
#include "settingsdialog.h"
#include "settingsstore.h"
#include <QProcess>
#include "clitab.h"
#include "autocroptab.h"
#include "processingtab.h"
#include "postprocessingtab.h"
#include "mlclassificationtab.h"
#include <QApplication>
#include <QDir>
#include <QInputDialog>
#include <QHeaderView>
#include <QFileInfo>
#include <QMessageBox>
#include <QMenu>
#include <QPlainTextEdit>
#include <QFontDatabase>
#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QUrl>

SettingsDialog::SettingsDialog(const AppConfig& config, ConfigManager* configManager, int initialTab, QWidget *parent)
    : QDialog(parent), m_config(config), m_originalConfig(config), m_configManager(configManager)
{
    setWindowTitle(UILanguage::text("Settings"));
    setModal(true);
    resize(590, 700);

    setupUI();
    updateUIFromConfig();
    m_postProcessingTab->setExclusionList(m_configManager->loadExclusionList());

    // Set initial tab
    if (m_tabWidget && initialTab >= 0 && initialTab < m_tabWidget->count()) {
        m_tabWidget->setCurrentIndex(initialTab);
    }
}

AppConfig SettingsDialog::getConfig() const
{
    return m_config;
}

QList<ExclusionEntry> SettingsDialog::getExclusionList() const
{
    return m_postProcessingTab->exclusionList();
}

void SettingsDialog::setupUI()
{
    m_mainLayout = new QVBoxLayout(this);
    m_mainLayout->setSpacing(8);
    m_mainLayout->setContentsMargins(12, 12, 12, 12);

    // Create scroll area for the entire content
    QScrollArea* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    // Create tab widget inside scroll area
    m_tabWidget = new QTabWidget();
    scrollArea->setWidget(m_tabWidget);
    m_mainLayout->addWidget(scrollArea, 1);  // stretch factor 1 to take available space

    // Setup tabs
    setupProcessingTab();
    setupPostProcessingTab();
    setupMLClassificationTab();
    setupAutoCropTab();
    setupCLITab();

    auto* fileRow = new QHBoxLayout;
    auto* fileButton = new QPushButton(UILanguage::text("INI file"), this);
    fileButton->setAutoDefault(false);
    auto* fileMenu = new QMenu(fileButton);
    fileButton->setMenu(fileMenu);
    auto* open = fileMenu->addAction(UILanguage::text("Open INI"));
    open->setToolTip(UILanguage::text("Open the current settings file in the default editor."));
    auto* reload = fileMenu->addAction(UILanguage::text("Reload INI"));
    reload->setToolTip(UILanguage::text("Apply the changes saved in the current settings file."));
    fileMenu->addSeparator();
    auto* importIni = fileMenu->addAction(UILanguage::text("Import INI..."));
    auto* exportIni = fileMenu->addAction(UILanguage::text("Export INI..."));
    exportIni->setToolTip(UILanguage::text("Save a copy of the active INI file. Apply dialog changes first."));
    fileRow->addWidget(fileButton, 0, Qt::AlignTop);
    auto* settingsPath = new QLabel(QString("%1 · %2").arg(
        UILanguage::text(SettingsStore::modeName()), QDir::toNativeSeparators(ConfigManager::settingsFilePath())), this);
    settingsPath->setTextFormat(Qt::PlainText);
    settingsPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    settingsPath->setWordWrap(true);
    fileRow->addWidget(settingsPath, 1);
    m_mainLayout->addLayout(fileRow);
    connect(open, &QAction::triggered, this, &SettingsDialog::onOpenSettingsFile);
    connect(reload, &QAction::triggered, this, &SettingsDialog::onReloadSettingsFile);
    connect(importIni, &QAction::triggered, this, &SettingsDialog::onImportSettings);
    connect(exportIni, &QAction::triggered, this, &SettingsDialog::onExportSettings);

    // === DIALOG BUTTONS ===
    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_applyButton = new QPushButton(UILanguage::text("Apply"), this);
    m_restoreDefaultsButton = new QPushButton(UILanguage::text("Restore Defaults"), this);
    m_buttonBox->addButton(m_applyButton, QDialogButtonBox::ApplyRole);
    m_buttonBox->addButton(m_restoreDefaultsButton, QDialogButtonBox::ResetRole);

    m_mainLayout->addWidget(m_buttonBox);

    // Connect signals
    connect(m_buttonBox, &QDialogButtonBox::accepted, this, &SettingsDialog::onOkClicked);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &SettingsDialog::onCancelClicked);
    connect(m_applyButton, &QPushButton::clicked, this, &SettingsDialog::onApplyClicked);
    connect(m_restoreDefaultsButton, &QPushButton::clicked, this, &SettingsDialog::onRestoreDefaultsClicked);
}

void SettingsDialog::setupProcessingTab()
{
    m_processingTab = new ProcessingTab();
    m_tabWidget->addTab(m_processingTab, UILanguage::text("Processing"));
}

void SettingsDialog::setupPostProcessingTab()
{
    m_postProcessingTab = new PostProcessingTab();
    connect(m_postProcessingTab, &PostProcessingTab::statusMessage, this, &SettingsDialog::statusMessage);
    m_tabWidget->addTab(m_postProcessingTab, UILanguage::text("Post-Processing (pHash)"));
}

void SettingsDialog::setupMLClassificationTab()
{
#ifdef ONNX_AVAILABLE
    m_mlClassificationTab = new MLClassificationTab();
    m_tabWidget->addTab(m_mlClassificationTab, UILanguage::text("Post-Processing (ML)"));
#endif
}

void SettingsDialog::setupAutoCropTab()
{
    m_autoCropTab = new AutoCropTab();
    connect(m_autoCropTab, &AutoCropTab::statusMessage, this, &SettingsDialog::statusMessage);
    m_tabWidget->addTab(m_autoCropTab, UILanguage::text("Auto Crop"));
}

void SettingsDialog::setupCLITab()
{
    m_cliTab = new CliTab();
    connect(m_cliTab, &CliTab::statusMessage, this, &SettingsDialog::statusMessage);
    m_tabWidget->addTab(m_cliTab, UILanguage::text("CLI"));
}

void SettingsDialog::updateUIFromConfig()
{
    // Processing settings (SSIM / downsampling / chunk / output)
    m_processingTab->load(m_config);

    // Post-processing settings
    m_postProcessingTab->load(m_config);

    // ML Classification settings
#ifdef ONNX_AVAILABLE
    if (m_mlClassificationTab) {
        m_mlClassificationTab->load(m_config);
    }
#endif

    // Auto-crop settings
    if (m_autoCropTab) {
        m_autoCropTab->load(m_config.autoCrop);
    }
}

void SettingsDialog::updateConfigFromUI()
{
    // Processing settings (SSIM / downsampling / chunk / output)
    m_processingTab->store(m_config);

    // Post-processing settings
    m_postProcessingTab->store(m_config);

    // ML Classification settings
#ifdef ONNX_AVAILABLE
    if (m_mlClassificationTab) {
        m_mlClassificationTab->store(m_config);
    }
#endif

    // Auto-crop settings
    if (m_autoCropTab) {
        m_autoCropTab->store(m_config.autoCrop);
    }
}

bool SettingsDialog::applySettings()
{
    updateConfigFromUI();
    if (!m_configManager->saveConfig(m_config) ||
        !m_configManager->saveExclusionList(m_postProcessingTab->exclusionList())) {
        QMessageBox::warning(this, UILanguage::text("Settings"), UILanguage::text("Cannot save settings to:\n") +
                             ConfigManager::settingsFilePath() +
                             UILanguage::text("\nIf the file was changed manually, use Reload INI before applying."));
        return false;
    }
    m_originalConfig = m_config;
    emit configApplied();
    return true;
}

void SettingsDialog::onOkClicked()
{
    if (applySettings())
        accept();
}

void SettingsDialog::onCancelClicked()
{
    m_config = m_originalConfig; // Restore original config
    reject();
}

void SettingsDialog::onApplyClicked()
{
    applySettings();
}

void SettingsDialog::onRestoreDefaultsClicked()
{
    if (QMessageBox::question(this, UILanguage::text("Restore Defaults"),
            UILanguage::text("Reset all saved settings, including export options and the exclusion list?")) != QMessageBox::Yes)
        return;
    if (!m_configManager->clearSettings()) {
        QMessageBox::warning(this, UILanguage::text("Settings"), UILanguage::text("Cannot reset the settings file."));
        return;
    }
    // Create default config
    AppConfig defaultConfig;
    m_config = defaultConfig;

    // Restore default exclusion list
    m_postProcessingTab->setExclusionList(PostProcessor::getDefaultExclusionList());

    // All tabs' defaults are applied via updateUIFromConfig() below
    // (m_config was already reset to defaults above).
    updateUIFromConfig();

    // Save the defaults and update the live configuration.
    applySettings();
}

void SettingsDialog::onImportSettings()
{
    const QString path = QFileDialog::getOpenFileName(this, UILanguage::text("Import settings"),
        QFileInfo(ConfigManager::settingsFilePath()).absolutePath(), UILanguage::text("INI settings (*.ini)"));
    if (path.isEmpty())
        return;
    if (QMessageBox::question(this, UILanguage::text("Import settings"),
            UILanguage::text("Replace the saved settings with the selected INI file?")) != QMessageBox::Yes)
        return;
    if (!m_configManager->importSettings(path)) {
        QMessageBox::warning(this, UILanguage::text("Settings"), UILanguage::text("Cannot import this settings file."));
        return;
    }
    m_config = m_configManager->loadConfig();
    m_originalConfig = m_config;
    m_postProcessingTab->setExclusionList(m_configManager->loadExclusionList());
    updateUIFromConfig();
    emit configApplied();
}

void SettingsDialog::onExportSettings()
{
    const QString path = QFileDialog::getSaveFileName(this, UILanguage::text("Export saved settings"),
        QDir::home().filePath("AutoSlides-settings.ini"), UILanguage::text("INI settings (*.ini)"));
    if (!path.isEmpty() && !m_configManager->exportSettings(path))
        QMessageBox::warning(this, UILanguage::text("Settings"), UILanguage::text("Cannot export the settings file."));
}

void SettingsDialog::onOpenSettingsFile()
{
    const QString path = ConfigManager::settingsFilePath();
    // Create only the last loaded/default settings, not unsaved dialog edits.
    if (!QFileInfo(path).isFile() &&
        (!m_configManager->saveConfig(m_originalConfig) || !QFileInfo(path).isFile())) {
        QMessageBox::warning(this, UILanguage::text("Settings"), UILanguage::text("Cannot create settings file:\n") + path);
        return;
    }
    // Same semantics as PowerShell Invoke-Item -LiteralPath.
    bool opened = QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#ifdef Q_OS_WIN
    if (!opened) opened = QProcess::startDetached("notepad.exe", QStringList{QDir::toNativeSeparators(path)});
#endif
    if (!opened) QMessageBox::warning(this, UILanguage::text("Settings"), UILanguage::text("Cannot open settings file:\n") + path);
}

void SettingsDialog::onReloadSettingsFile()
{
    if (QMessageBox::question(this, UILanguage::text("Reload INI"),
            UILanguage::text("Read the current settings file and discard unsaved changes in this dialog?")) != QMessageBox::Yes)
        return;
    if (!m_configManager->canReloadSettings()) {
        QMessageBox::warning(this, UILanguage::text("Settings"), UILanguage::text("Cannot read this settings file or its format is unsupported."));
        return;
    }
    m_config = m_configManager->loadConfig();
    m_originalConfig = m_config;
    m_postProcessingTab->setExclusionList(m_configManager->loadExclusionList());
    updateUIFromConfig();
    emit configApplied();
}
