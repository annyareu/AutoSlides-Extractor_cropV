#pragma once
#include "editmarks.h"
#include <QDir>
#include <QStringList>
#include <QXmlStreamReader>
#include <optional>
#include <initializer_list>

// Import timings, never process files referenced by XML. Supported structures:
// single-source, single-output SolveigMM XTL (legacy timeline / v2) and SSP v3.
// XTL grammar: SolveigMM Video Splitter "Batch file structure".
namespace EditMarks {

inline bool looksLikeSolveigXml(QString text)
{
    text=text.trimmed();
    if (!text.isEmpty() && text.front()==QChar(0xfeff)) text.remove(0,1);
    return text.trimmed().startsWith('<');
}

namespace Detail {
inline QString cleanMediaPath(QString value)
{
    value.replace('\\','/');
    return QDir::cleanPath(value);
}
inline QString mediaName(const QString& path)
{
    return cleanMediaPath(path).section('/',-1);
}
inline bool sameMedia(const QString& a,const QString& b)
{
    // SolveigMM references are Windows paths. Windows paths are ordinarily
    // case-insensitive; do not assume the same for paths from other platforms.
    const auto aa=cleanMediaPath(a), bb=cleanMediaPath(b);
    const bool windows=(aa.size()>1 && aa[1]==':') || aa.startsWith("//") ||
                       (bb.size()>1 && bb[1]==':') || bb.startsWith("//");
    return aa.compare(bb,windows ? Qt::CaseInsensitive : Qt::CaseSensitive)==0;
}
inline Time xmlTime(const QString& value,QString format,Time duration)
{
    if (format.isEmpty()) format="time10ms";
    if (format=="100ns_units") {
        const auto bytes=value.toLatin1();
        if (!digits(View(bytes.constData(),size_t(bytes.size())))) return -1;
        bool ok=false;
        const auto units=value.toLongLong(&ok);
        if (!ok || units<0) return -1;
        return units/10 + (units%10>=5); // nearest microsecond; no overflow
    }
    if (format=="position") {
        if (value=="begin") return 0;
        if (value=="end") return duration;
        return -1;
    }
    if (format=="time10ms") {
        const auto bytes=value.toLatin1();
        // XTL's default is HH:MM:SS.mS. Legacy files can contain
        // HH:MM:SS:ff with two digits; this field means hundredths, not frames.
        auto str=bytes.toStdString();
        if (std::count(str.begin(),str.end(),':')==3) {
            auto pos=str.rfind(':');
            if (str.size()-pos!=3) return -1;
            str[pos]='.';
        }
        if (std::count(str.begin(),str.end(),':')!=2) return -1;
        if (auto dot=str.find_first_of(".,"); dot!=std::string::npos && str.size()-dot>3) return -1;
        return readTime(str);
    }
    return -1;
}
inline bool knownAttributes(const QXmlStreamAttributes& attrs,std::initializer_list<const char*> allowed)
{
    for(const auto& a:attrs) {
        if(!a.namespaceUri().isEmpty() || a.qualifiedName()!=a.name()) return false;
        if(std::none_of(allowed.begin(),allowed.end(),[&](const char* name){return a.name()==QLatin1String(name);}))
            return false;
    }
    return true;
}
inline bool unsupportedFlags(const QString& flags)
{
    // Other documented flags affect stream handling, not the selected
    // intervals. Audio silence would lose an explicit editing decision.
    for (const auto& flag:flags.split(',',Qt::SkipEmptyParts)) {
        const auto f=flag.trimmed();
        if (f!="interlaced_fields_alignment" && f!="mpeg2_padding" &&
            f!="keep_mpeg_closedcaptions" && f!="keep_mpeg2ts_pids" &&
            f!="singlethread_mpeg2encoder" && f!="write_rtp_hint_tracks" &&
            f!="keep_rtp_hint_tracks") return true;
    }
    return false;
}
} // namespace Detail

inline Result parseSolveigXml(const QString& text,Time duration,const QString& sourcePath={})
{
    QXmlStreamReader xml(text);
    auto fail=[&](Error error){
        Result r; r.error=error; r.line=int(xml.lineNumber()); return r;
    };
    if (duration<=0) return fail(Error::Bounds);
    // Keep an oversized or malicious document from monopolizing the UI thread.
    if (text.size()>16*1024*1024) return fail(Error::XmlSchema);

    QStringList stack;
    bool legacy=false,ssp=false,rootSeen=false;
    int timelines=0,groups=0,tracks=0,views=0,markerLists=0,
        viewTimelines=0,viewGroups=0,viewTracks=0,viewClips=0,libraries=0;
    QString inputMedia;
    Ranges clips;
    std::optional<Range> full;
    struct Marker {Time time;bool selected;};
    std::vector<Marker> markers;
    size_t elements=0;
    auto sameSource=[&](const QString& name){
        if(name.trimmed().isEmpty() || name.contains(QChar::Null)) return false;
        if(inputMedia.isEmpty()) inputMedia=name;
        if(!Detail::sameMedia(name,inputMedia)) return false;
        if(sourcePath.isEmpty()) return true;
        // Allow a project and source video to move together to another folder,
        // including a different drive. Only compare the media names here.
        const auto sourceName=Detail::mediaName(sourcePath);
        const auto projectName=Detail::mediaName(name);
        return !sourceName.isEmpty() && projectName.compare(sourceName,Qt::CaseInsensitive)==0;
    };

    while(!xml.atEnd()) {
        const auto token=xml.readNext();
        if(token==QXmlStreamReader::DTD || token==QXmlStreamReader::EntityReference ||
           token==QXmlStreamReader::ProcessingInstruction) return fail(Error::XmlSchema);
        if(token==QXmlStreamReader::Characters && !xml.isWhitespace()) return fail(Error::XmlSchema);
        if(token==QXmlStreamReader::StartElement) {
            if(++elements>200000 || !xml.namespaceUri().isEmpty() || !xml.prefix().isEmpty())
                return fail(Error::XmlSchema);
            stack.push_back(xml.name().toString());
            const auto a=xml.attributes();
            auto attr=[&](const char* key){return a.value(QLatin1String(key)).toString();};
            auto known=[&](std::initializer_list<const char*> attributes){return Detail::knownAttributes(a,attributes);};
            auto knownGroup=[&]{
                return known({"name","output","out_type","outdir","outmask","compatibility","mode"}) &&
                       (attr("mode").isEmpty() || attr("mode")=="cut" || attr("mode")=="trim");
            };
            auto knownTrack=[&]{return known({"video","audio","text","obey_sample_time","obey_sample_times",
                                              "accuracy","compatibility","flags"});};
            auto knownClip=[&]{return known({"src","index","video","audio","text","start","stop","timeFormat","flags"});};
            if(!rootSeen) {
                rootSeen=true;
                if(stack.front()=="timelines") {
                    const auto version=attr("version");
                    if(!known({"version"}) || (version!="2" && version!="3")) return fail(Error::XmlSchema);
                    ssp=version=="3";
                    continue;
                }
                if(stack.front()!="timeline" || !a.isEmpty()) return fail(Error::XmlSchema);
                legacy=true;
            }
            const auto path=(legacy ? "timelines/" : "")+stack.join('/');
            if(path=="timelines/timeline") {
                if(++timelines!=1 || !a.isEmpty()) return fail(Error::XmlSchema);
            } else if(path=="timelines/timeline/group") {
                if(++groups!=1 || !knownGroup()) return fail(Error::XmlSchema);
            } else if(path=="timelines/timeline/group/track") {
                if(++tracks!=1 || !knownTrack()) return fail(Error::XmlSchema);
                if(Detail::unsupportedFlags(attr("flags"))) return fail(Error::XmlAction);
            } else if(path=="timelines/timeline/group/track/clip" ||
                      (ssp && path=="timelines/timeline/view/timeline/group/track/clip")) {
                if(!knownClip()) return fail(Error::XmlSchema);
                if(!sameSource(attr("src"))) return fail(Error::XmlSource);
                if(Detail::unsupportedFlags(attr("flags"))) return fail(Error::XmlAction);
                const auto format=attr("timeFormat");
                if(ssp && format!="100ns_units") return fail(Error::XmlSchema);
                Range r{Detail::xmlTime(attr("start"),format,duration),
                        Detail::xmlTime(attr("stop"),format,duration)};
                if(r.start<0 || r.end<0) return fail(Error::XmlSchema);
                if(r.end<=r.start) return fail(Error::Bounds);
                if(path.contains("/view/")) {
                    if(++viewClips!=1 || r.start!=0) return fail(Error::XmlSchema);
                    full=r;
                } else clips.push_back(r);
            } else if(ssp && path=="timelines/timeline/view") {
                if(++views!=1 || !a.isEmpty()) return fail(Error::XmlSchema);
            } else if(ssp && path=="timelines/timeline/view/markers") {
                if(++markerLists!=1 || !a.isEmpty()) return fail(Error::XmlSchema);
            } else if(ssp && path=="timelines/timeline/view/markers/marker") {
                if(!known({"time","timeFormat","flags"}) || attr("timeFormat")!="100ns_units") return fail(Error::XmlSchema);
                const auto flags=attr("flags");
                if(!flags.isEmpty() && flags!="select_interval") return fail(Error::XmlAction);
                auto t=Detail::xmlTime(attr("time"),attr("timeFormat"),duration);
                if(t<0) return fail(Error::XmlSchema);
                if(!markers.empty() && t<=markers.back().time) return fail(Error::ConflictingMarks);
                markers.push_back({t,flags=="select_interval"});
            } else if(ssp && path=="timelines/timeline/view/timeline") {
                if(++viewTimelines!=1 || !a.isEmpty()) return fail(Error::XmlSchema);
            } else if(ssp && path=="timelines/timeline/view/timeline/group") {
                if(++viewGroups!=1 || !knownGroup()) return fail(Error::XmlSchema);
            } else if(ssp && path=="timelines/timeline/view/timeline/group/track") {
                if(++viewTracks!=1 || !knownTrack()) return fail(Error::XmlSchema);
                if(Detail::unsupportedFlags(attr("flags"))) return fail(Error::XmlAction);
            } else if(ssp && path=="timelines/timeline/view/media_library") {
                if(++libraries!=1 || !known({"name"})) return fail(Error::XmlSchema);
            } else if(ssp && path=="timelines/timeline/view/media_library/clip") {
                if(!known({"src"})) return fail(Error::XmlSchema);
                if(!sameSource(attr("src"))) return fail(Error::XmlSource);
            } else if(ssp && path=="timelines/timeline/view/timeline_presentation") {
                if(!known({"scale","scroll","thumbnails","audio_waveform","mode"})) return fail(Error::XmlSchema);
                if(attr("mode")!="cut") return fail(Error::XmlAction);
            } else if(ssp && path=="timelines/timeline/view/slider") {
                if(!known({"time","timeFormat"})) return fail(Error::XmlSchema);
            } else if(ssp && path=="timelines/timeline/view/preview_streams") {
                if(!known({"video","audio","text"})) return fail(Error::XmlSchema);
            } else if(ssp && (path=="timelines/timeline/view/volPreset" || path=="timelines/timeline/view/zoom")) {
                if(!known({"value"})) return fail(Error::XmlSchema);
            } else {
                // Do not partially execute a batch, joining, autosplit, or
                // other operation which this single-source editor cannot apply.
                if(xml.name()==QLatin1String("task") || xml.name()==QLatin1String("additional_param"))
                    return fail(Error::XmlAction);
                return fail(Error::XmlSchema);
            }
        } else if(token==QXmlStreamReader::EndElement) {
            if(stack.isEmpty()) return fail(Error::XmlSchema);
            stack.removeLast();
        }
    }
    if(xml.hasError() || !rootSeen || !stack.isEmpty() || timelines!=1 || groups!=1 || tracks!=1)
        return fail(Error::XmlSchema);
    if(clips.empty()) return fail(Error::NothingLeft);

    // In a real SSP the duration clock can differ from the video's stream
    // span by a fraction of a millisecond. Only map the explicit full-source
    // end to the corresponding editor end; don't round any other cuts.
    if(ssp) {
        if(views!=1 || markerLists!=1 || viewTimelines!=1 || viewGroups!=1 || viewTracks!=1 || !full)
            return fail(Error::XmlSchema);
        if(full->end<=0 || (full->end>duration ? full->end-duration : duration-full->end)>1000)
            return fail(Error::XmlDuration);
        if(markers.size()<2 || markers.front().time!=0 ||
           markers.back().time!=full->end || markers.back().selected)
            return fail(Error::ConflictingMarks);
        for(auto& c:clips) if(c.end==full->end)c.end=duration;
        markers.back().time=duration;
    }
    Time precedingEnd=0;
    for(const auto r:clips) {
        if(r.start<0 || r.end<=r.start || r.end>duration) return fail(Error::Bounds);
        // Original ordering and repeated media are significant to a video
        // editor; our cut map can't reorder clips or play one range twice.
        if(r.start<precedingEnd) return fail(Error::ConflictingMarks);
        precedingEnd=r.end;
    }
    Result result;
    result.keep=true;
    result.kept=MotionPlan::normalize(clips,duration);
    if(ssp) {
        Ranges fromFlags;
        for(size_t i=0;i+1<markers.size();++i) {
            auto t=markers[i].time;
            if(t<0 || t>=markers[i+1].time || markers[i+1].time>duration)
                return fail(Error::ConflictingMarks);
            if(markers[i].selected) fromFlags.push_back({t,markers[i+1].time});
            if(t>0) result.markers.push_back(t);
        }
        if(MotionPlan::normalize(fromFlags,duration)!=result.kept) return fail(Error::ConflictingMarks);
    } else {
        for(const auto r:clips) {
            if(r.start>0)result.markers.push_back(r.start);
            if(r.end<duration)result.markers.push_back(r.end);
        }
        std::sort(result.markers.begin(),result.markers.end());
        result.markers.erase(std::unique(result.markers.begin(),result.markers.end()),result.markers.end());
    }
    result.marks=result.kept;
    return result;
}
} // namespace EditMarks
