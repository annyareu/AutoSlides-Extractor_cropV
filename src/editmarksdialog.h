#pragma once
#include "editmarksxml.h"
#include "uilanguage.h"
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QTextStream>
#include <QUrl>
#include <QVBoxLayout>
#include <optional>

namespace EditMarks {
class TextBox final : public QPlainTextEdit {
public:
    using QPlainTextEdit::QPlainTextEdit;
    void load(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, UILanguage::text("Import times"), file.errorString());
            return;
        }
        // Word documents, ZIPs and other binary files are not timing lists.
        const auto head = file.peek(8);
        if (!head.startsWith("PK\x03\x04") && !head.startsWith("\xd0\xcf\x11\xe0")) {
            QTextStream stream(&file); // UTF-8 by default, UTF-16/32 via BOM
            const auto body = stream.readAll();
            if (file.error() == QFile::NoError && !body.contains(QChar::Null)) {
                setPlainText(body);
                return;
            }
        }
        QMessageBox::warning(this, UILanguage::text("Import times"),
                             UILanguage::text("Choose a plain text file, SRT, EDL, SSP or XTL."));
    }
protected:
    bool canInsertFromMimeData(const QMimeData* data) const override
    {
        if (!data->hasUrls()) return QPlainTextEdit::canInsertFromMimeData(data);
        const auto urls = data->urls();
        return urls.size() == 1 && urls.first().isLocalFile() && QFileInfo(urls.first().toLocalFile()).isFile();
    }
    void insertFromMimeData(const QMimeData* data) override
    {
        if (!data->hasUrls()) QPlainTextEdit::insertFromMimeData(data);
        else if (canInsertFromMimeData(data)) load(data->urls().first().toLocalFile());
    }
};

inline QString summary(const Result& result, Time duration)
{
    using UILanguage::text;
    switch (result.error) {
    case Error::Empty: return text("Paste times or drop one file here.");
    case Error::Syntax: return text("Line %1. Use a range like S03:30-11:50.").arg(result.line);
    case Error::Action: return text("Line %1. Only EDL cuts (action 0) are supported.").arg(result.line);
    case Error::Bounds: return text("Line %1. Check the order and stay within 00:00 to %2.")
            .arg(result.line).arg(QString::fromStdString(timeText(duration)));
    case Error::NothingLeft: return text("The cuts remove the entire video. Change the times.");
    case Error::ConflictingMarks: return text("Conflicting marks. Check overlapping intervals and missing or contradictory actions.");
    case Error::XmlSchema: return text("Line %1. Unsupported or damaged SSP/XTL structure. Import one video's cut list.").arg(result.line);
    case Error::XmlSource: return text("Line %1. The project refers to a different video or multiple sources.").arg(result.line);
    case Error::XmlDuration: return text("The project duration does not match the current video.");
    case Error::XmlAction: return text("Line %1. This project contains an operation other than selecting parts of one video.").arg(result.line);
    case Error::None: break;
    }
    Time total = 0;
    for (auto r : result.kept) total += r.end - r.start;
    const auto first = result.kept.front();
    return text("Kept parts: %1. Total: %2. First part: %3 – %4.")
        .arg(qulonglong(result.kept.size())).arg(QString::fromStdString(timeText(total)))
        .arg(QString::fromStdString(timeText(first.start)), QString::fromStdString(timeText(first.end)));
}

inline std::optional<Result> importDialog(QWidget* parent, const QString& dir, Time duration, const QString& sourcePath={})
{
    using UILanguage::text;
    QDialog dialog(parent);
    dialog.setWindowTitle(text("Import times"));
    dialog.resize(625, 420);
    auto* layout = new QVBoxLayout(&dialog);
    auto* top = new QHBoxLayout;
    layout->addLayout(top);
    auto* open = new QPushButton(text("Open file…"), &dialog);
    auto* prompt = new QPushButton(text("Copy AI prompt"), &dialog);
    top->addWidget(open);
    top->addStretch();
    top->addWidget(prompt);
    auto* hint = new QLabel(text("Example: 00:03:30,000 --> 00:11:50,000 S. With SRT suffixes, only S keeps listed parts; "
                                "D or mixed S/D cuts D and keeps the rest. SSP, XTL, SRT and EDL accepted."), &dialog);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* input = new TextBox(&dialog);
    input->setPlaceholderText(text("Paste times or drop one file here."));
    input->setAcceptDrops(true);
    layout->addWidget(input, 1);
    auto* choices = new QHBoxLayout;
    layout->addLayout(choices);
    auto* label = new QLabel(text("For SRT or times without S/D"), &dialog);
    auto* keep = new QRadioButton(text("Keep only these parts"), &dialog);
    auto* cut = new QRadioButton(text("Cut these parts"), &dialog);
    keep->setChecked(true);
    choices->addWidget(label);
    choices->addWidget(keep);
    choices->addWidget(cut);
    auto* status = new QLabel(&dialog);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto* accept = buttons->addButton(text("Replace marks"), QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);
    Result result;
    auto update = [&] {
        const auto body=input->toPlainText();
        result = looksLikeSolveigXml(body) ? parseSolveigXml(body,duration,sourcePath)
                                           : parse(body.toStdString(),duration,keep->isChecked());
        const bool valid = result.error == Error::None;
        const bool choice = result.usesChoice || !valid;
        label->setEnabled(choice);
        keep->setEnabled(choice);
        cut->setEnabled(choice);
        status->setText(summary(result, duration));
        accept->setEnabled(valid);
    };
    QObject::connect(input, &QPlainTextEdit::textChanged, &dialog, update);
    QObject::connect(keep, &QRadioButton::toggled, &dialog, update);
    QObject::connect(open, &QPushButton::clicked, &dialog, [&] {
        auto path = QFileDialog::getOpenFileName(&dialog, text("Import times"), dir, text("All files (*)"));
        if (!path.isEmpty()) input->load(path);
    });
    QObject::connect(prompt, &QPushButton::clicked, &dialog, [&] {
        QApplication::clipboard()->setText(text(
            "Use the subtitles below to select the parts I request.\n"
            "Return only time ranges, one per line, in source order.\n"
            "00:03:30,000 --> 00:11:50,000 S\n"
            "End every line with S (keep) or D (cut). Only S keeps listed parts.\n"
            "D alone or mixed S/D cuts D and keeps everything else. Do not overlap S and D.\n"
            "Use original SRT timestamps without changing their precision. Omit subtitle text and comments.\n"
            "My request and subtitles follow."));
        prompt->setText(text("Prompt copied"));
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    input->setFocus();
    if (dialog.exec() != QDialog::Accepted || result.error != Error::None) return {};
    return result;
}

inline void saveDialog(QWidget* parent, const QString& dir, const QString& source,
                       const Ranges& marks, bool keep, Time duration,const std::vector<Time>& markers={})
{
    using UILanguage::text;
    const auto title = text("Save marks");
    const auto txt = text("Keep and cut times (*.txt)");
    const auto edl = text("EDL cuts (*.edl)");
    const auto base = QFileInfo(source).completeBaseName() + ".marks";
    QFileDialog chooser(parent, title, QDir(dir).filePath(base + ".txt"), txt + ";;" + edl);
    chooser.setAcceptMode(QFileDialog::AcceptSave);
    chooser.setDefaultSuffix("txt");
    QObject::connect(&chooser, &QFileDialog::filterSelected, &chooser, [&](const QString& filter) {
        const QString suffix = filter == edl ? "edl" : "txt";
        chooser.setDefaultSuffix(suffix);
        const auto files = chooser.selectedFiles();
        if (files.isEmpty()) return;
        const QFileInfo current(files.first());
        const auto ext = current.suffix().toLower();
        if ((ext == "txt" || ext == "edl") && ext != suffix)
            chooser.selectFile(current.completeBaseName() + "." + suffix);
    });
    if (chooser.exec() != QDialog::Accepted || chooser.selectedFiles().isEmpty()) return;
    auto path = chooser.selectedFiles().first();
    const auto ext = QFileInfo(path).suffix().toLower();
    if ((ext != "txt" && ext != "edl") || QFileInfo(path) == QFileInfo(source)) {
        QMessageBox::warning(parent, title, text("Choose a .txt or .edl file name."));
        return;
    }
    const auto data = QByteArray::fromStdString(format(marks, keep, duration, ext == "edl",markers));
    if (data.isEmpty()) {
        QMessageBox::information(parent, title, text("There are no cuts. Save as .txt to keep the whole video."));
        return;
    }
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit())
        QMessageBox::warning(parent, title, out.errorString());
}
} // namespace EditMarks
