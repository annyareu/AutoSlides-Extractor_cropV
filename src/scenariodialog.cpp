#include "uilanguage.h"
#include "scenario.h"
#include "analysisregions.h"
#include "settingsstore.h"
#include <QDialog>
#include <QComboBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFileDialog>
#include <QMessageBox>
#include <QDesktopServices>
#include <QUrl>
#include <QProcess>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QJsonDocument>
namespace {
class RunDialog:public QDialog{
public:QProcess* child=nullptr;QString token;
    void reject()override{
        if(child&&child->state()!=QProcess::NotRunning){QFile f(token);f.open(QIODevice::WriteOnly);return;}QDialog::reject();
    }
};
}
void ASEScenario::dialog(QWidget* parent,const QString& video,const QString& output,const AnalysisRegions& regions){
    RunDialog dlg;dlg.setParent(parent,Qt::Dialog);dlg.setWindowTitle(UILanguage::text("Scenarios"));dlg.resize(850,700);
    auto* layout=new QVBoxLayout(&dlg);auto* selected=new QLabel(UILanguage::text("Video: ")+video,&dlg);selected->setWordWrap(true);layout->addWidget(selected);
    auto* combo=new QComboBox(&dlg);layout->addWidget(combo);
    auto* pathLabel=new QLabel(&dlg);pathLabel->setWordWrap(true);layout->addWidget(pathLabel);
    auto* editor=new QPlainTextEdit(&dlg);layout->addWidget(editor,3);
    auto* row=new QHBoxLayout;layout->addLayout(row);
    auto button=[&](const QString& name,QHBoxLayout* r){auto* b=new QPushButton(name,&dlg);r->addWidget(b);return b;};
    auto* add=button(UILanguage::text("Add / open JSON"),row);auto* paste=button(UILanguage::text("Paste / edit"),row);auto* save=button(UILanguage::text("Save as new"),row);auto* show=button(UILanguage::text("Show file"),row);
    auto* status=new QLabel(UILanguage::text("Ready"),&dlg);status->setWordWrap(true);layout->addWidget(status);
    auto* log=new QPlainTextEdit(&dlg);log->setReadOnly(true);log->document()->setMaximumBlockCount(1000);layout->addWidget(log,2);
    auto* controls=new QHBoxLayout;layout->addLayout(controls);
    auto* run=button(UILanguage::text("Run new"),controls);auto* resume=button(UILanguage::text("Resume"),controls);auto* stop=button(UILanguage::text("Cancel"),controls);auto* report=button(UILanguage::text("Open report"),controls);stop->setEnabled(false);report->setEnabled(false);
    const auto library=QDir(QFileInfo(SettingsStore::filePath()).absolutePath()).filePath("scenarios");QDir().mkpath(library);
    const auto builtins=profiles();
    for(auto o:builtins)combo->addItem(UILanguage::text(o.value("name").toString()),QJsonDocument(o).toJson());
    for(const auto& name:QDir(library).entryList({"*.json"},QDir::Files)){
        const auto path=QDir(library).filePath(name);QFile f(path);if(f.open(QIODevice::ReadOnly))combo->addItem(name,path);
    }
    QString actualFile,lastReport;QTemporaryDir temp;
    auto load=[&]{
        actualFile.clear();auto data=combo->currentData();
        if(data.typeId()==QMetaType::QByteArray){editor->setPlainText(QString::fromUtf8(data.toByteArray()));pathLabel->setText(UILanguage::text("Built-in template (copy with Save as new)"));}
        else {actualFile=data.toString();QFile f(actualFile);if(f.open(QIODevice::ReadOnly))editor->setPlainText(QString::fromUtf8(f.readAll()));pathLabel->setText(actualFile);}
    };
    QObject::connect(combo,&QComboBox::currentIndexChanged,&dlg,[&](int){load();});load();
    QObject::connect(add,&QPushButton::clicked,&dlg,[&]{
        auto p=QFileDialog::getOpenFileName(&dlg,UILanguage::text("Add scenario"),library,UILanguage::text("Scenario (*.json)"));if(!p.isEmpty()){combo->addItem(QFileInfo(p).fileName(),p);combo->setCurrentIndex(combo->count()-1);}
    });
    QObject::connect(paste,&QPushButton::clicked,&dlg,[&]{editor->setFocus();});
    auto validateEditor=[&](bool external){
        QJsonParseError err;auto doc=QJsonDocument::fromJson(editor->toPlainText().toUtf8(),&err);QString reason=err.error==QJsonParseError::NoError&&doc.isObject()?validate(doc.object(),external):err.errorString();
        if(!reason.isEmpty()){QMessageBox::warning(&dlg,UILanguage::text("Scenario invalid"),UILanguage::message(reason));return QJsonObject{};}return doc.object();
    };
    auto writeJson=[&](QString path,QJsonObject doc){
        QSaveFile f(path);auto bytes=QJsonDocument(doc).toJson();return f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit();
    };
    QObject::connect(save,&QPushButton::clicked,&dlg,[&]{
        auto doc=validateEditor(true);if(doc.isEmpty())return;auto p=QFileDialog::getSaveFileName(&dlg,UILanguage::text("Save user scenario"),QDir(library).filePath(doc.value("id").toString()+".json"),UILanguage::text("Scenario (*.json)"));
        if(!p.isEmpty()){if(!writeJson(p,doc)){QMessageBox::warning(&dlg,UILanguage::text("Save"),UILanguage::text("Cannot save scenario"));return;}combo->addItem(QFileInfo(p).fileName(),p);combo->setCurrentIndex(combo->count()-1);}
    });
    QObject::connect(show,&QPushButton::clicked,&dlg,[&]{if(!actualFile.isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(actualFile));else status->setText(UILanguage::text("Built-in template: use Save as new to create a file."));});
    QObject::connect(report,&QPushButton::clicked,&dlg,[&]{if(!lastReport.isEmpty())QDesktopServices::openUrl(QUrl::fromLocalFile(lastReport));});
    auto* child=new QProcess(&dlg);dlg.child=child;dlg.token=temp.filePath("cancel.request");
    auto busy=[&](bool b){for(auto* w:{run,resume,add,paste,save,show})w->setEnabled(!b);combo->setEnabled(!b);editor->setReadOnly(b);stop->setEnabled(b);};
    QByteArray pending;
    auto drain=[&]{
        pending+=child->readAllStandardOutput();while(pending.contains('\n')){
            auto end=pending.indexOf('\n');auto line=pending.left(end);pending.remove(0,end+1);
            auto obj=QJsonDocument::fromJson(line).object();auto event=obj.value("event").toString();
            if(event=="scenario_start"||event=="scenario_done"){lastReport=obj.value("report").toString();report->setEnabled(!lastReport.isEmpty());}
            if(event=="scenario_step")status->setText(UILanguage::text(obj.value("step").toString())+": "+UILanguage::text(obj.value("status").toString()));
            if(event=="scenario_done")status->setText(UILanguage::text("Scenario: ")+UILanguage::text(obj.value("status").toString()));
            if(event=="scenario_error")status->setText(UILanguage::message(obj.value("message").toString()));
            log->appendPlainText(QString::fromUtf8(line));
        }
        auto e=child->readAllStandardError();if(!e.isEmpty())log->appendPlainText(QString::fromUtf8(e));
    };
    QObject::connect(child,&QProcess::readyReadStandardOutput,&dlg,drain);QObject::connect(child,&QProcess::readyReadStandardError,&dlg,drain);
    QObject::connect(child,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&dlg,[&](int rc,QProcess::ExitStatus){drain();busy(false);status->setText(status->text()+UILanguage::text(" (exit ")+QString::number(rc)+")");});
    QObject::connect(child,&QProcess::errorOccurred,&dlg,[&](QProcess::ProcessError e){if(e==QProcess::FailedToStart){busy(false);status->setText(child->errorString());}});
    QObject::connect(stop,&QPushButton::clicked,&dlg,[&]{QFile f(dlg.token);f.open(QIODevice::WriteOnly);status->setText(UILanguage::text("Cancellation requested..."));});
    auto launch=[&](bool resuming){
        auto doc=validateEditor(true);if(doc.isEmpty())return;
        bool external=false;for(auto v:doc.value("steps").toArray())external=external||v.toObject().value("kind")=="external";
        if(external&&QMessageBox::question(&dlg,UILanguage::text("External program"),UILanguage::text("This scenario runs declared local external executables. Allow?"))!=QMessageBox::Yes)return;
        if(!temp.isValid()){status->setText(UILanguage::text("Cannot create scenario staging"));return;}
        const auto spec=temp.filePath("scenario.json");if(!writeJson(spec,doc)){status->setText(UILanguage::text("Cannot snapshot scenario"));return;}
        QStringList args={"--cli","--scenario",spec,"--video",video,"--output",output,"--cancel-file",dlg.token};
        if(external)args<<"--allow-external";
        if(regions.active()){if(!regions.save(temp.path())){status->setText(UILanguage::text("Cannot snapshot analysis areas"));return;}args<<"--analysis-regions"<<AnalysisRegions::metadataPath(temp.path());}
        if(resuming){auto dir=QFileDialog::getExistingDirectory(&dlg,UILanguage::text("Resume run directory"),output);if(dir.isEmpty())return;args<<"--resume"<<dir;}
        QFile::remove(dlg.token);pending.clear();log->clear();lastReport.clear();report->setEnabled(false);busy(true);status->setText(UILanguage::text("Starting scenario..."));
        child->setProgram(QCoreApplication::applicationFilePath());child->setArguments(args);child->start();
    };
    QObject::connect(run,&QPushButton::clicked,&dlg,[&]{launch(false);});QObject::connect(resume,&QPushButton::clicked,&dlg,[&]{launch(true);});
    dlg.exec();
}
