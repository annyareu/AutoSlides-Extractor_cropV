#include "scenario.h"
#include "clirunner.h"
#include "settingsstore.h"
#include "analysisregions.h"
#include "mlclassifier.h"
#include "videoexporter.h"
#include <QCoreApplication>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <stdexcept>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}
namespace {
void require(bool ok,const QString& message){if(!ok)throw std::runtime_error(message.toUtf8().constData());}
void emitLine(QString event,QJsonObject values={}){
    values.insert("event",event);values.insert("v",1);
    values.insert("ts",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    auto line=QJsonDocument(values).toJson(QJsonDocument::Compact);line+='\n';
    std::fwrite(line.constData(),1,size_t(line.size()),stdout);std::fflush(stdout);
}
QByteArray read(const QString& path){QFile f(path);require(f.open(QIODevice::ReadOnly),"Cannot read "+path);return f.readAll();}
QJsonObject json(const QString& path){
    QJsonParseError err;auto doc=QJsonDocument::fromJson(read(path),&err);
    require(err.error==QJsonParseError::NoError&&doc.isObject(),"Invalid JSON "+path+": "+err.errorString());
    return doc.object();
}
void save(const QString& path,const QJsonObject& object){
    QSaveFile f(path);auto bytes=QJsonDocument(object).toJson();
    require(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size()&&f.commit(),"Cannot save "+path);
}
QString sha(const QByteArray& b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());}
QString fileHash(const QString& path){
    QFile f(path);require(f.open(QIODevice::ReadOnly),"Cannot hash "+path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    require(hash.addData(&f),"Cannot hash "+path);return QString::fromLatin1(hash.result().toHex());
}
QStringList files(const QString& path){
    QStringList out;QDirIterator it(path,QDir::Files|QDir::Hidden|QDir::System,QDirIterator::Subdirectories);
    const QDir root(path);while(it.hasNext()){auto p=it.next();require(!QFileInfo(p).isSymLink(),"Symlink in result: "+p);out.append(root.relativeFilePath(p));}
    out.sort();return out;
}
QString fingerprint(const QString& path){
    QFileInfo f(path);require(f.exists()&&!f.isSymLink(),"Missing or linked result "+path);
    if(f.isFile())return fileHash(path);
    require(f.isDir(),"Unknown result type "+path);
    QJsonArray manifest;for(auto p:files(path))manifest.append(QJsonArray{p,fileHash(QDir(path).filePath(p))});
    require(!manifest.isEmpty(),"Empty result directory "+path);
    return sha(QJsonDocument(manifest).toJson(QJsonDocument::Compact));
}
void copyDir(const QString& from,const QString& to){
    require(QDir().mkpath(to),"Cannot create "+to);
    for(const auto& name:files(from)){
        const auto dest=QDir(to).filePath(name);
        require(QDir().mkpath(QFileInfo(dest).absolutePath())&&QFile::copy(QDir(from).filePath(name),dest),"Cannot copy "+name);
    }
}
QString makeDir(const QString& root,const QString& prefix){
    require(QDir().mkpath(root),"Cannot create output root "+root);
    const auto name=prefix+"-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    require(QDir(root).mkdir(name),"Cannot create run directory");
    return QDir(root).absoluteFilePath(name);
}
bool below(const QString& parent,const QString& file){
    const auto p=QFileInfo(parent).canonicalFilePath(),f=QFileInfo(file).canonicalFilePath();
    if(p.isEmpty()||f.isEmpty())return false;
#ifdef Q_OS_WIN
    return f.startsWith(p+"/",Qt::CaseInsensitive);
#else
    return f.startsWith(p+"/");
#endif
}
bool videoReadable(const QString& path){
    AVFormatContext* context=nullptr;
    if(avformat_open_input(&context,path.toUtf8().constData(),nullptr,nullptr)<0)return false;
    bool ok=avformat_find_stream_info(context,nullptr)>=0&&context->duration>0;
    int stream=av_find_best_stream(context,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);
    ok=ok&&stream>=0;
    AVPacket* packet=av_packet_alloc();
    bool sample=false;int ret=0;
    if(packet&&ok)while((ret=av_read_frame(context,packet))>=0){
        if(packet->stream_index==stream)sample=true;
        av_packet_unref(packet);
    }
    av_packet_free(&packet);avformat_close_input(&context);
    return ok&&sample&&ret==AVERROR_EOF;
}
bool verifyOutput(const QString& path,const QString& type){
    if(type=="slides"){
        return QFileInfo(path).isDir()&&VideoExporter::hasTimeline(path)&&!VideoExporter::slideImagesInOrder(path).isEmpty();
    }
    QFileInfo f(path);if(!f.isFile()||f.size()<=0)return false;
    if(type=="video")return videoReadable(path);
    if(type=="pdf"){QFile p(path);return p.open(QIODevice::ReadOnly)&&p.read(5)=="%PDF-";}
    if(type=="json"){QJsonParseError err;QJsonDocument::fromJson(read(path),&err);return err.error==QJsonParseError::NoError;}
    return type=="file";
}
QSet<QString> flags(const QString& kind){
    if(kind=="extract")return {"--video-decoder","--video-decoder-fallback","--ssim-threshold","--enable-downsampling","--downsample-width","--downsample-height","--chunk-size","--jpeg-quality"};
    if(kind=="postprocess")return {"--phash-redundant","--phash-exclusion","--phash-exclusion-hashes","--hamming-threshold","--ml-classify","--ml-model","--ml-execution-provider","--ml-provider-fallback","--ml-not-slide-high","--ml-not-slide-low","--ml-maybe-slide-high","--ml-maybe-slide-low","--ml-slide-max","--ml-delete-maybe-slides","--ml-autocrop-maybe","--ml-postcrop-dedup"};
    if(kind=="video")return {"--video-smart-copy","--video-auto-motion","--motion-map","--video-height","--video-crf","--video-repeat","--video-audio","--video-audio-bitrate","--video-audio-channels","--video-audio-rate"};
    if(kind=="pdf")return {"--pdf-reduce-size","--pdf-aspect","--pdf-height","--pdf-jpeg-quality"};
    return {};
}
const QSet<QString> switches={"--phash-redundant","--phash-exclusion","--ml-classify","--ml-autocrop-maybe","--ml-postcrop-dedup","--video-smart-copy","--video-auto-motion"};
QString checkArgs(const QJsonArray& args,const QString& kind){
    for(auto v:args)if(!v.isString())return "args must contain strings";
    if(kind=="external")return {};
    const auto allowed=flags(kind);
    for(qsizetype i=0;i<args.size();++i){
        auto flag=args.at(i).toString();if(!allowed.contains(flag))return "Unsupported argument "+flag;
        if(!switches.contains(flag)){if(++i>=args.size()||args.at(i).toString().startsWith("--"))return "Missing value for "+flag;}
    }
    return {};
}
QStringList arguments(const QJsonArray& arr){QStringList a;for(auto v:arr)a.append(v.toString());return a;}
QString preflight(const QJsonArray& arr,const QString& kind){
    if(kind=="external")return {};
    QStringList a={QCoreApplication::applicationFilePath(),"--video","scenario-input.mp4","--output","scenario-output"};
    if(kind=="video")a<<"--export-video";if(kind=="pdf")a<<"--export-pdf";a+=arguments(arr);
    for(qsizetype i=0;i+1<a.size();++i)if(a.at(i)=="--ml-model"||a.at(i)=="--motion-map"){
        const auto v=a.at(i+1);if(!v.isEmpty()&&!QFileInfo::exists(v))return "Missing input file: "+v;
    }
    CliRunner cli;return cli.validateStage(a);
}
std::atomic<bool> interrupted{false};
void sig(int){interrupted.store(true);}
bool cancel(const QString& token){return interrupted.load()||(!token.isEmpty()&&QFileInfo::exists(token));}
QString substitute(QString s,const QString& video,const QString& run,const QString& attempt,const QJsonObject& paths){
    s.replace("${video}",video);s.replace("${run}",run);s.replace("${step}",attempt);
    for(auto it=paths.begin();it!=paths.end();++it)s.replace("${"+it.key()+"}",it.value().toString());
    require(!s.contains("${"),"Unknown scenario variable: "+s);return s;
}
QJsonObject outputInfo(const QString& path,const QString& type){return {{"path",path},{"type",type},{"sha256",fingerprint(path)}};}
bool cached(const QJsonObject& state){
    if(state.value("status")!="completed"&&state.value("status")!="completed_with_warnings")return false;
    const auto outputs=state.value("outputs").toArray();if(outputs.isEmpty())return false;
    try{for(auto v:outputs){auto o=v.toObject();const auto p=o.value("path").toString();
        if(!verifyOutput(p,o.value("type").toString())||fingerprint(p)!=o.value("sha256").toString())return false;}}catch(...){return false;}
    return true;
}
QJsonObject step(QString id,QString kind,QJsonArray args={},QString input={}){
    QJsonObject o{{"id",id},{"kind",kind},{"args",args},{"timeoutSec",14400}};
    if(!input.isEmpty())o.insert("input",input);return o;
}
QJsonObject profile(QString id,QString name,QJsonArray steps){
    return {{"version",1},{"id",id},{"name",name},{"description",name},{"steps",steps}};
}
}
QList<QJsonObject> ASEScenario::profiles(){
    auto extract=step("extract","extract",QJsonArray{"--video-decoder","Auto"});
    auto cpuExtract=step("extract","extract",QJsonArray{"--video-decoder","CPU"});
    auto ml=step("classify","postprocess",QJsonArray{"--ml-classify","--ml-execution-provider","CPU","--ml-delete-maybe-slides","false"},"extract");
    auto hybrid=step("hybrid","video",QJsonArray{"--video-smart-copy","--video-auto-motion","--video-height","0","--video-audio","copy"},"classify");
    return {profile("slides","Extract slides",QJsonArray{extract}),
        profile("slides-pdf","Extract slides and PDF",QJsonArray{extract,step("pdf","pdf",{},"extract")}),
        profile("smart-auto","Slides + independent automatic motion + Smart Copy",QJsonArray{extract,step("hybrid","video",QJsonArray{"--video-smart-copy","--video-auto-motion","--video-height","0","--video-audio","copy"},"extract")}),
        profile("local-ml-smart","Local ML (CPU) + conservative Smart Copy",QJsonArray{cpuExtract,ml,hybrid}),
        profile("reviewed","Smart Copy using reviewed source motion map",QJsonArray{extract,step("hybrid","video",QJsonArray{"--video-smart-copy","--video-height","0","--video-audio","copy"},"extract")})};
}
QString ASEScenario::validate(const QJsonObject& scenario,bool allowExternal){
    static const QRegularExpression idPattern("^[A-Za-z0-9_-]{1,60}$");
    if(scenario.value("version").toInt()!=1||!idPattern.match(scenario.value("id").toString()).hasMatch()||scenario.value("name").toString().trimmed().isEmpty())return "Scenario version=1, ID and name are required";
    if(!scenario.value("steps").isArray()||scenario.value("steps").toArray().isEmpty())return "Scenario has no steps";
    QSet<QString> seen,slideSteps;
    for(auto v:scenario.value("steps").toArray()){
        if(!v.isObject())return "Step is not an object";auto s=v.toObject();
        auto id=s.value("id").toString(),kind=s.value("kind").toString(),input=s.value("input").toString();
        if(!idPattern.match(id).hasMatch()||seen.contains(id))return "Invalid or duplicate step ID: "+id;
        if(!QStringList({"extract","postprocess","video","pdf","external"}).contains(kind))return id+": unsupported kind "+kind;
        if((kind=="postprocess"||kind=="video"||kind=="pdf")&&!slideSteps.contains(input))return id+": input must name an earlier slide-producing step";
        if(!input.isEmpty()&&!seen.contains(input))return id+": invalid or forward input reference";
        if(!s.value("args").isArray())return id+": args array required";
        const auto err=checkArgs(s.value("args").toArray(),kind);if(!err.isEmpty())return id+": "+err;
        const auto invalid=preflight(s.value("args").toArray(),kind);if(!invalid.isEmpty())return id+": "+invalid;
        if(s.contains("optional")&&!s.value("optional").isBool())return id+": optional must be boolean";
        int timeout=s.value("timeoutSec").toInt(14400);if(timeout<1||timeout>86400)return id+": timeoutSec outside 1..86400";
        if(kind=="postprocess"){auto a=arguments(s.value("args").toArray());if(!a.contains("--ml-classify")&&!a.contains("--phash-redundant")&&!a.contains("--phash-exclusion")&&!a.contains("--phash-exclusion-hashes"))return id+": post-processing action required";}
        if(kind=="external"){
            if(!allowExternal)return id+": external executable requires explicit --allow-external";
            auto program=s.value("program").toString();if(!QDir::isAbsolutePath(program)||!QFileInfo(program).isFile())return id+": external program must be an existing absolute file";
            auto outputs=s.value("outputs").toArray();if(outputs.isEmpty())return id+": external step must declare outputs";
            for(auto o:outputs){auto p=o.toObject().value("path").toString(),t=o.toObject().value("type").toString();
                if(p.isEmpty()||QDir::isAbsolutePath(p)||QDir::cleanPath(p).startsWith("..")||!QStringList({"file","json","pdf","video","slides"}).contains(t))return id+": invalid external output path/type";}
        }
        if(s.contains("fallback")){
            auto f=s.value("fallback").toObject();auto codes=f.value("exitCodes").toArray();
            const auto reasons=f.value("reasonCodes").toArray();if(reasons.isEmpty())return id+": fallback requires explicit reasonCodes";
            for(auto reason:reasons)if(!reason.isString()||reason.toString().isEmpty())return id+": invalid fallback reason code";
            if(kind=="external"||!f.value("args").isArray()||codes.isEmpty())return id+": invalid fallback";
            const auto err=checkArgs(f.value("args").toArray(),kind);if(!err.isEmpty())return id+": fallback "+err;
            const auto invalid=preflight(f.value("args").toArray(),kind);if(!invalid.isEmpty())return id+": fallback "+invalid;
            for(auto c:codes)if(c.toInt()<3||c.toInt()>7)return id+": fallback may only name explicit operation failure codes 3..7";
        }
        if(kind=="extract"||kind=="postprocess")slideSteps.insert(id);seen.insert(id);
    }
    return {};
}
int ASEScenario::runCli(const QStringList& argv){
    QCommandLineParser p;p.addHelpOption();
    QCommandLineOption caps("capabilities","Describe stable scenario and CLI capabilities.");
    QCommandLineOption profileOpt("scenario-profile","Run a built-in scenario by ID.","id");
    QCommandLineOption scenarioOpt("scenario","Run a version-1 JSON scenario.","file");
    QCommandLineOption validateOpt("validate-scenario","Validate a scenario file.","file");
    QCommandLineOption videoOpt("video","Source video.","path"),outOpt("output","Output directory.","dir"),
        resumeOpt("resume","Resume an existing run directory.","dir"),roiOpt("analysis-regions","Analysis regions JSON.","file");
    QCommandLineOption allow("allow-external","Explicitly allow declared local external executables.");
    QCommandLineOption tokenOpt("cancel-file","Create this file to cancel.","path");
    QCommandLineOption jsonOpt("json","Emit NDJSON (always enabled for scenarios).");
    for(const auto& opt:{caps,profileOpt,scenarioOpt,validateOpt,videoOpt,outOpt,resumeOpt,roiOpt,allow,tokenOpt,jsonOpt})p.addOption(opt);
    QJsonObject report;QString reportPath;bool ownsReport=false;
    try{
        require(p.parse(argv),p.errorText());
        if(p.isSet(caps)){
            QJsonArray names;for(auto pr:profiles())names.append(pr.value("id"));
            QJsonArray compiledDevices,h264Devices,mlProviders;
            for(auto type=av_hwdevice_iterate_types(AV_HWDEVICE_TYPE_NONE);
                type!=AV_HWDEVICE_TYPE_NONE;type=av_hwdevice_iterate_types(type)){
                if(const auto* name=av_hwdevice_get_type_name(type))
                    compiledDevices.append(QString::fromUtf8(name));
            }
            if(const auto* decoder=avcodec_find_decoder(AV_CODEC_ID_H264)){
                QStringList seen;
                for(int i=0;;++i){
                    const auto* cfg=avcodec_get_hw_config(decoder,i);if(!cfg)break;
                    if(!(cfg->methods&AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))continue;
                    const auto* name=av_hwdevice_get_type_name(cfg->device_type);
                    if(name&&!seen.contains(QString::fromUtf8(name))){
                        seen<<QString::fromUtf8(name);h264Devices.append(seen.last());
                    }
                }
            }
            QString ortVersion,providerError;
#ifdef ONNX_AVAILABLE
            try{
                ortVersion=QString::fromUtf8(OrtGetApiBase()->GetVersionString());
                for(const auto& provider:Ort::GetAvailableProviders())
                    mlProviders.append(QString::fromStdString(provider));
            }catch(const std::exception& e){providerError=QString::fromUtf8(e.what());}
#endif
            emitLine("capabilities",{{"scenarioVersion",1},{"appVersion",QCoreApplication::applicationVersion()},
                {"ffmpegVersion",QString::fromUtf8(av_version_info())},{"compiledVideoDevices",compiledDevices},
                {"h264HardwareDevices",h264Devices},{"onnxVersion",ortVersion},{"mlProviders",mlProviders},
                {"mlProviderQueryError",providerError},
                {"profiles",names},{"ml",MLClassifier::isAvailable()},{"video",VideoExporter::isAvailable()},{"opus",VideoExporter::isOpusAvailable()},
                {"automaticMotion",true},{"resume",true},{"external",true},{"cliEventVersion",1},
                {"videoDecoders",QJsonArray{"Auto","CPU","CUDA","D3D11VA","DXVA2","VAAPI","VDPAU","VideoToolbox"}},
                {"note","Compiled devices/providers are not proof that local hardware or inference works; strict real decode/inference probes are required."}});return 0;
        }
        QJsonObject scenario;
        if(p.isSet(profileOpt)){for(auto pr:profiles())if(pr.value("id")==p.value(profileOpt))scenario=pr;}
        else scenario=json(p.value(p.isSet(validateOpt)?validateOpt:scenarioOpt));
        const auto error=validate(scenario,p.isSet(allow));require(error.isEmpty(),error);
        if(p.isSet(validateOpt)){emitLine("scenario_valid",{{"id",scenario.value("id")}});return 0;}
        const QString video=QFileInfo(p.value(videoOpt)).canonicalFilePath();
        require(!video.isEmpty()&&QFileInfo(video).isFile(),"Source video missing");
        require(p.isSet(outOpt)||p.isSet(resumeOpt),"--output or --resume required");
        const QString run=p.isSet(resumeOpt)?QFileInfo(p.value(resumeOpt)).canonicalFilePath():makeDir(p.value(outOpt),"ASE-run");
        require(!run.isEmpty()&&QFileInfo(run).isDir(),"Run directory missing");
        QLockFile lock(QDir(run).filePath("run.lock"));lock.setStaleLockTime(0);require(lock.tryLock(0),"Run already active");
        const QString snapshot=QDir(run).filePath("scenario.json"),settings=QDir(run).filePath("settings.ini"),
            regions=QDir(run).filePath("analysis-regions.json");
        reportPath=QDir(run).filePath("run.json");
        QString token=p.value(tokenOpt);if(token.isEmpty())token=QDir(run).filePath("cancel-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".request");
        auto oldSig=std::signal(SIGINT,sig);auto oldTerm=std::signal(SIGTERM,sig);Q_UNUSED(oldSig);Q_UNUSED(oldTerm);
        const auto settingsPath=SettingsStore::filePath();
        const QString settingsHash=QFileInfo::exists(settingsPath)?fileHash(settingsPath):sha({});
        QJsonObject identity{{"video",video},{"videoSha256",fileHash(video)},
            {"scenarioSha256",sha(QJsonDocument(scenario).toJson(QJsonDocument::Compact))},
            {"exeSha256",fileHash(QCoreApplication::applicationFilePath())},{"settingsSha256",settingsHash},
            {"regionsSha256",p.isSet(roiOpt)?fileHash(p.value(roiOpt)):sha({})}};
        QJsonObject additional;
        for(auto v:scenario.value("steps").toArray()){
            auto st=v.toObject();if(st.value("kind")=="external"){auto a=st.value("program").toString();additional.insert(a,fileHash(a));}
            for(auto arr:{st.value("args").toArray(),st.value("fallback").toObject().value("args").toArray()}){
                auto a=arguments(arr);for(qsizetype i=0;i<a.size();++i){
                    if(i+1<a.size()&&(a.at(i)=="--ml-model"||a.at(i)=="--motion-map")&&!a.at(i+1).isEmpty()&&!a.at(i+1).startsWith(":/")){
                        auto file=QFileInfo(a.at(i+1)).absoluteFilePath();additional.insert(file,fileHash(file));
                    }
                }
            }
        }
        identity.insert("additionalFiles",additional);
        if(p.isSet(resumeOpt)){
            report=json(reportPath);require(report.value("identity").toObject()==identity,"Resume rejected: source, scenario, executable or settings content changed");
            require(sha(QJsonDocument(json(snapshot)).toJson(QJsonDocument::Compact))==identity.value("scenarioSha256").toString(),"Scenario snapshot changed");
            require(fileHash(settings)==settingsHash,"Settings snapshot changed");
            if(p.isSet(roiOpt))require(fileHash(regions)==identity.value("regionsSha256").toString(),"ROI snapshot changed");
        }else{
            save(snapshot,scenario);
            if(QFileInfo::exists(settingsPath))require(QFile::copy(settingsPath,settings),"Cannot snapshot settings");
            else {QFile f(settings);require(f.open(QIODevice::WriteOnly),"Cannot create empty settings snapshot");}
            if(p.isSet(roiOpt))require(QFile::copy(p.value(roiOpt),regions),"Cannot snapshot ROI");
            report={{"version",1},{"identity",identity},{"scenario",snapshot},{"run",run},{"status","running"},{"steps",QJsonObject{}}};save(reportPath,report);
        }
        ownsReport=true;
        emitLine("scenario_start",{{"run",run},{"report",reportPath},{"cancelFile",token}});
        QJsonObject states=report.value("steps").toObject(),paths;
        bool dirty=false,warnings=false;int exitCode=0;
        auto update=[&](const QString& id,QJsonObject state){
            states.insert(id,state);report.insert("steps",states);save(reportPath,report);
            state.insert("step",id);emitLine("scenario_step",state);
        };
        for(auto v:scenario.value("steps").toArray()){
            const auto st=v.toObject();const auto id=st.value("id").toString(),kind=st.value("kind").toString(),input=st.value("input").toString();
            if(cancel(token)){exitCode=130;update(id,{{"status","cancelled"}});break;}
            auto prev=states.value(id).toObject();
            if(!dirty&&cached(prev)){
                auto o=prev.value("outputs").toArray().first().toObject();paths.insert(id,o.value("path"));
                warnings=warnings||prev.value("status")=="completed_with_warnings";
                emitLine("scenario_step",{{"step",id},{"status","reused"},{"path",o.value("path")}});continue;
            }
            dirty=true;
            if(!input.isEmpty()&&!paths.contains(input)){
                update(id,{{"status","skipped"},{"reason","missing dependency "+input}});
                if(!st.value("optional").toBool()){exitCode=8;break;}warnings=true;continue;
            }
            bool success=false;QJsonObject state;QJsonArray attempts;
            for(int attempt=0;attempt<2;++attempt){
                auto fallback=st.value("fallback").toObject();auto args=arguments((attempt?fallback.value("args"):st.value("args")).toArray());
                if(attempt){warnings=true;emitLine("scenario_fallback",{{"step",id},{"reason",state.value("reason")},{"exitCode",state.value("exitCode")}});}
                const auto work=makeDir(run,id+"-attempt-"+QString::number(attempt+1));
                QString program=QCoreApplication::applicationFilePath(),slides;
                QStringList child;
                if(kind!="external"){
                    child={"--cli","--json","--video",video,"--output",work};
                    if(kind=="extract"){
                        child<<"--write-timeline";if(p.isSet(roiOpt))child<<"--analysis-regions"<<regions;
                    }else{
                        slides=QDir(work).filePath("slides_input");copyDir(paths.value(input).toString(),slides);child<<"--slides-dir"<<slides;
                        if(kind=="video")child<<"--export-video";else if(kind=="pdf")child<<"--export-pdf";
                    }
                }else program=st.value("program").toString();
                for(auto a:args)child<<substitute(a,video,run,work,paths);
                QProcess process;process.setProgram(program);process.setArguments(child);process.setWorkingDirectory(QDir::currentPath());
                if(kind=="external")process.setWorkingDirectory(work);
                const QString childToken=QDir(work).filePath("cancel.request");
                QProcessEnvironment env=QProcessEnvironment::systemEnvironment();env.insert("ASE_CANCEL_FILE",childToken);env.insert("ASE_SETTINGS_FILE",settings);process.setProcessEnvironment(env);
                QFile out(QDir(work).filePath("stdout.ndjson")),err(QDir(work).filePath("stderr.log"));
                require(out.open(QIODevice::WriteOnly)&&err.open(QIODevice::WriteOnly),"Cannot open step logs");
                update(id,{{"status","running"},{"attempt",attempt+1},{"work",work},{"program",program},{"args",QJsonArray::fromStringList(child)}});
                QElapsedTimer timer;timer.start();process.start();
                bool started=process.waitForStarted(10000),timedOut=false,cancelled=false;QByteArray pending;
                QJsonArray events;QByteArray errorTail;
                auto drain=[&]{
                    auto bytes=process.readAllStandardOutput();out.write(bytes);const auto errorBytes=process.readAllStandardError();err.write(errorBytes);errorTail+=errorBytes;if(errorTail.size()>262144)errorTail=errorTail.right(262144);
                    pending+=bytes;while(pending.contains('\n')){
                        const auto end=pending.indexOf('\n');auto line=pending.left(end);pending.remove(0,end+1);
                        auto event=QJsonDocument::fromJson(line).object();if(event.isEmpty())continue;
                        const auto name=event.value("event").toString();
                        if(name!="frame_progress"&&name!="video_progress"&&name!="post_progress")events.append(event);
                        event.insert("step",id);emitLine("scenario_child",{{"step",id},{"data",event}});
                    }
                };
                qint64 stopping=-1;
                while(started&&process.state()!=QProcess::NotRunning){
                    process.waitForFinished(100);drain();
                    if(cancel(token)){cancelled=true;if(stopping<0)stopping=timer.elapsed();}
                    if(timer.elapsed()>qint64(st.value("timeoutSec").toInt(14400))*1000){timedOut=true;if(stopping<0)stopping=timer.elapsed();}
                    if(stopping>=0){
                        {QFile f(childToken);if(!f.exists())f.open(QIODevice::WriteOnly);}
                        if(timer.elapsed()-stopping>10000){process.terminate();if(!process.waitForFinished(2000)){process.kill();process.waitForFinished(2000);}}
                    }
                }
                drain();out.flush();err.flush();out.close();err.close();
                int rc=started&&process.exitStatus()==QProcess::NormalExit?process.exitCode():-1;
                if(!timedOut&&(rc==130||rc==143))cancelled=true;
                QJsonArray outputs;QString reason;bool stepWarning=attempt>0;
                try{
                    require(started,"Process failed to start: "+process.errorString());
                    require(!timedOut,"Step timed out");require(!cancelled,"Cancelled");require(rc==0,"Child exit "+QString::number(rc));
                    if(kind=="external"){
                        require(fileHash(video)==identity.value("videoSha256").toString(),"External process modified source video");
                        for(auto v:st.value("outputs").toArray()){
                            auto o=v.toObject();const auto path=QDir(work).filePath(o.value("path").toString()),type=o.value("type").toString();
                            require(below(work,path)&&verifyOutput(path,type),"Missing/invalid external output "+path);outputs.append(outputInfo(path,type));
                        }
                    }else{
                        QJsonObject done,artifact;bool mlStarted=false,mlFailed=false;
                        QString wanted=kind=="extract"?"slides_extracted":kind=="postprocess"?"post_complete":kind=="pdf"?"pdf_exported":"video_exported";
                        for(auto e:events){auto o=e.toObject();auto n=o.value("event").toString();if(n=="done")done=o;if(n==wanted)artifact=o;if(n=="ml_started")mlStarted=true;if(n=="ml_failed")mlFailed=true;}
                        require(!done.isEmpty()&&!artifact.isEmpty(),"Exit zero without required completion/artifact events");
                        if(kind=="postprocess"&&child.contains("--ml-classify"))require(mlStarted&&!mlFailed,"No successful local ML inference");
                        const auto path=(kind=="extract"||kind=="postprocess")?done.value("slidesDir").toString():artifact.value("path").toString();
                        const QString type=(kind=="extract"||kind=="postprocess")?"slides":kind;
                        require(below(work,path)&&verifyOutput(path,type),"Missing/invalid native output "+path);outputs.append(outputInfo(path,type));
                        if(kind=="video"&&child.contains("--video-auto-motion")){
                            const auto map=artifact.value("motionMap").toString();require(below(work,map)&&verifyOutput(map,"json"),"Automatic motion map missing");
                            const auto doc=json(map);require(doc.value("reviewed")==false&&doc.value("provenance")=="auto_conservative","Invalid automatic map provenance");
                            outputs.append(outputInfo(map,"json"));
                        }
                        if(done.value("status")=="completed_with_warnings")stepWarning=true;
                    }
                    warnings=warnings||stepWarning;success=true;
                }catch(const std::exception& e){reason=QString::fromUtf8(e.what());}
                state={{"status",success?(stepWarning?"completed_with_warnings":"completed"):(cancelled?"cancelled":"failed")},
                    {"exitCode",rc},{"reason",reason},{"work",work},{"program",program},{"args",QJsonArray::fromStringList(child)},
                    {"stdout",QDir(work).filePath("stdout.ndjson")},{"stderr",QDir(work).filePath("stderr.log")},{"outputs",outputs},{"events",events}};
                attempts.append(state);state.insert("attempts",attempts);update(id,state);
                if(success){paths.insert(id,outputs.first().toObject().value("path"));break;}
                if(cancelled||timedOut||cancel(token)){exitCode=cancelled?130:8;break;}
                bool retry=false;QString reasonCode;
                for(const auto& line:errorTail.split('\n')){auto e=QJsonDocument::fromJson(line).object();if(e.value("event")=="error"&&e.value("exitCode").toInt()==rc)reasonCode=e.value("reasonCode").toString();}
                if(!attempt&&!reasonCode.isEmpty()&&fallback.value("reasonCodes").toArray().contains(QJsonValue(reasonCode)))for(auto code:fallback.value("exitCodes").toArray())if(code.toInt()==rc)retry=true;
                if(!retry)break;
                emitLine("scenario_retry_authorized",{{"step",id},{"reasonCode",reasonCode},{"exitCode",rc}});
            }
            if(exitCode)break;
            if(!success){
                if(st.value("optional").toBool()){state.insert("status","skipped");update(id,state);warnings=true;}
                else {exitCode=8;break;}
            }
        }
        require(fileHash(video)==identity.value("videoSha256").toString(),"Source video changed during scenario");
        report.insert("status",exitCode==130?"cancelled":exitCode?"failed":warnings?"completed_with_warnings":"completed");
        report.insert("exitCode",exitCode);report.insert("outputs",paths);save(reportPath,report);
        emitLine("scenario_done",{{"status",report.value("status")},{"report",reportPath},{"outputs",paths},{"exitCode",exitCode}});
        return exitCode;
    }catch(const std::exception& e){
        const auto error=QString::fromUtf8(e.what());if(ownsReport&&!reportPath.isEmpty()&&!report.isEmpty()){report.insert("status","failed");report.insert("reason",error);try{save(reportPath,report);}catch(...){}}
        emitLine("scenario_error",{{"message",error},{"report",reportPath},{"exitCode",8}});return 8;
    }
}
