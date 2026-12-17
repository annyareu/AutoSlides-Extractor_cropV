#include "editmarksxml.h"
#include <QBuffer>
#include <QTextStream>
#include <iostream>

int main()
{
    using namespace EditMarks;
    constexpr Time sec=1000000,duration=10*sec;
    int count=0;
    auto check=[&](bool ok){++count;if(!ok)throw std::runtime_error("Edit marks XML check "+std::to_string(count));};
    const QString source="/other/folder/demo.mp4";
    // A synthetic SSP v3 in the same schema as a real SolveigMM project.
    // Extra markers at 1s and 4s do not change output selection. The SSP
    // duration is 0.1666 ms longer than the actual video stream.
    const QString ssp=QString::fromUtf8(R"XML(
<timelines version="3">
 <timeline>
  <group>
   <track video="1" audio="1" text="0" accuracy="frame" flags="interlaced_fields_alignment">
    <clip src="C:\Old\demo.mp4" video="1" audio="1" text="0" start="0" stop="30000000" timeFormat="100ns_units"/>
    <clip src="C:\Old\demo.mp4" video="1" audio="1" text="0" start="50000000" stop="100001666" timeFormat="100ns_units"/>
   </track>
  </group>
  <view>
   <markers>
    <marker time="0" timeFormat="100ns_units" flags="select_interval"/>
    <marker time="10000000" timeFormat="100ns_units" flags="select_interval"/>
    <marker time="30000000" timeFormat="100ns_units"/>
    <marker time="40000000" timeFormat="100ns_units"/>
    <marker time="50000000" timeFormat="100ns_units" flags="select_interval"/>
    <marker time="100001666" timeFormat="100ns_units"/>
   </markers>
   <slider time="15000000"/>
   <preview_streams video="0" audio="0" text="-1"/>
   <media_library name="project-library.ssp"><clip src="C:\Old\demo.mp4"/></media_library>
   <timeline><group><track video="1" audio="1" text="0" flags="">
    <clip src="C:\Old\demo.mp4" start="0" stop="100001666" timeFormat="100ns_units"/>
   </track></group></timeline>
   <timeline_presentation mode="cut" scale="10" scroll="0" thumbnails="1" audio_waveform="1"/>
   <volPreset value="1"/><zoom value="100"/>
  </view>
 </timeline>
</timelines>
)XML");
    const auto r=parseSolveigXml(ssp,duration,source);
    check(r.error==Error::None && r.keep && !r.usesChoice &&
          r.kept==Ranges{{0,3*sec},{5*sec,duration}} && r.marks==r.kept);
    check(r.markers==std::vector<Time>{sec,3*sec,4*sec,5*sec});
    check(looksLikeSolveigXml(ssp));
    check(!looksLikeSolveigXml("00:00:00,000 --> 00:00:01,000"));
    // Exercise actual UTF-16LE BOM decoding (as used in the file-import UI).
    QByteArray utf16;
    {
        QBuffer buf(&utf16); check(buf.open(QIODevice::WriteOnly));
        QTextStream stream(&buf); stream.setEncoding(QStringConverter::Utf16LE);
        stream.setGenerateByteOrderMark(true);stream<<ssp;stream.flush();
    }
    {
        QBuffer buf(&utf16);check(buf.open(QIODevice::ReadOnly));
        QTextStream stream(&buf);
        check(parseSolveigXml(stream.readAll(),duration,source).kept==r.kept);
    }
    check(parseSolveigXml(ssp,duration,"other.mp4").error==Error::XmlSource);
    check(parseSolveigXml(ssp,duration+10000,source).error==Error::XmlDuration);
    auto bad=ssp;bad.replace("time=\"30000000\" timeFormat=\"100ns_units\"", "time=\"30000000\" timeFormat=\"100ns_units\" flags=\"select_interval\"");
    auto rejected=parseSolveigXml(bad,duration,source);
    check(rejected.error==Error::ConflictingMarks && rejected.marks.empty() && rejected.markers.empty());
    bad=ssp;bad.replace("stop=\"30000000\"", "stop=\"31000000\"");
    check(parseSolveigXml(bad,duration,source).error==Error::ConflictingMarks);
    bad=ssp;bad.replace("start=\"50000000\"", "start=\"20000000\"");
    check(parseSolveigXml(bad,duration,source).error==Error::ConflictingMarks);
    bad=ssp;bad.replace("version=\"3\"","version=\"999\"");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlSchema);
    bad=ssp;bad.replace("mode=\"cut\"","mode=\"join\"");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlAction);
    bad=ssp;bad.replace("flags=\"interlaced_fields_alignment\"","flags=\"audio_silence\"");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlAction);
    check(parseSolveigXml("<!DOCTYPE timelines [<!ENTITY x 'test'>]>"+ssp,duration,source).error==Error::XmlSchema);
    check(parseSolveigXml(ssp+"<other/>",duration,source).error==Error::XmlSchema);

    auto xtl=QString::fromUtf8(R"XML(<timelines version="2"><timeline>
      <group output="unused.mp4"><track video="1" audio="1" accuracy="frame">
       <clip src="C:\Old\demo.mp4" start="00:00:01.23" stop="00:00:03.45"/>
       <clip src="C:\Old\demo.mp4" start="71234567" stop="90123454" timeFormat="100ns_units"/>
      </track></group></timeline></timelines>)XML");
    auto x=parseSolveigXml(xtl,duration,source);
    check(x.error==Error::None && x.kept==Ranges{{1230000,3450000},{7123457,9012345}});
    check(x.markers==std::vector<Time>{1230000,3450000,7123457,9012345});
    bad=xtl;bad.replace("90123454","110000000");
    check(parseSolveigXml(bad,duration,source).error==Error::Bounds);
    bad=xtl;bad.replace("timeFormat=\"100ns_units\"","timeFormat=\"frames\"");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlSchema);
    bad=xtl;bad.replace("C:\\Old\\demo.mp4\" start=\"71234567","C:\\different\\demo.mp4\" start=\"71234567");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlSource);
    bad=xtl;bad.replace("</group>","</group><group/>");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlSchema);
    bad=xtl;bad.replace("</track>","<task type=\"joining\"/></track>");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlAction);
    bad=xtl;bad.replace("</track>","<clip src=\"demo.mp4\" start=\"00:00:00.01\" stop=\"00:00:00.02\"/></track>");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlSource);
    auto old=QString::fromUtf8(R"XML(<timeline><group name="out.mp4"><track>
      <clip src="demo.mp4" start="00:00:01:23" stop="00:00:02:34"/>
      </track></group></timeline>)XML");
    check(parseSolveigXml(old,duration,source).kept==Ranges{{1230000,2340000}});
    auto pos=QString::fromUtf8(R"XML(<timelines version="2"><timeline><group><track>
      <clip src="demo.mp4" start="begin" stop="end" timeFormat="position"/>
      </track></group></timeline></timelines>)XML");
    check(parseSolveigXml(pos,duration,source).kept==Ranges{{0,duration}});
    bad=pos;bad.replace("start=\"begin\"","src2=\"other.mp4\" start=\"begin\"");
    check(parseSolveigXml(bad,duration,source).error==Error::XmlSchema);
    std::cout<<count<<" XML import checks passed\n";
}
