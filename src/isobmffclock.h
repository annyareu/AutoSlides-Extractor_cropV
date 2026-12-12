#pragma once
// Preserve source audio edit/sample clocks when copying MP4 audio without
// changing its packets. Never copy sample byte offsets. Rewrite ONLY the
// trailing moov of a staged output; the source is opened read-only.
#include <QFile>
#include <QByteArray>
#include <QtEndian>
#include <QList>
#include <QString>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace ASEMp4 {
struct Box { QByteArray type,data; };
using Boxes=QList<Box>;
inline void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
inline quint32 u32(const QByteArray& b,qsizetype p){require(p>=0&&p+4<=b.size(),"Invalid MP4 field");return qFromBigEndian<quint32>(b.constData()+p);}
inline quint64 u64(const QByteArray& b,qsizetype p){require(p>=0&&p+8<=b.size(),"Invalid MP4 field");return qFromBigEndian<quint64>(b.constData()+p);}
inline void set32(QByteArray& b,qsizetype p,quint32 v){require(p>=0&&p+4<=b.size(),"Invalid MP4 field");qToBigEndian(v,b.data()+p);}
inline void set64(QByteArray& b,qsizetype p,quint64 v){require(p>=0&&p+8<=b.size(),"Invalid MP4 field");qToBigEndian(v,b.data()+p);}
inline Boxes split(const QByteArray& b){
    Boxes out;qsizetype p=0;
    while(p<b.size()){
        require(b.size()-p>=8,"Truncated MP4 box");
        quint64 size=u32(b,p);qsizetype h=8;
        if(size==1){size=u64(b,p+8);h=16;}
        else if(size==0)size=quint64(b.size()-p);
        require(size>=quint64(h)&&size<=quint64(b.size()-p),"Invalid MP4 box length");
        out.append({b.mid(p+4,4),b.mid(p+h,qsizetype(size)-h)});p+=qsizetype(size);
    }
    return out;
}
inline QByteArray join(const Boxes& b){
    QByteArray out;
    for(const auto& x:b){
        require(x.type.size()==4&&quint64(x.data.size())+8<=std::numeric_limits<quint32>::max(),"MP4 box too large");
        QByteArray h(8,'\0');set32(h,0,quint32(x.data.size()+8));h.replace(4,4,x.type);
        out+=h;out+=x.data;
    }
    return out;
}
inline const Box& get(const Boxes& b,const QByteArray& type){
    for(const auto& x:b)if(x.type==type)return x;
    throw std::runtime_error(("Missing MP4 box "+type).toStdString());
}
inline Box& get(Boxes& b,const QByteArray& type){
    for(auto& x:b)if(x.type==type)return x;
    throw std::runtime_error(("Missing MP4 box "+type).toStdString());
}
struct Movie { qint64 offset=0,end=0,fileSize=0; QByteArray data; };
inline Movie readMovie(const QString& path){
    QFile f(path);require(f.open(QIODevice::ReadOnly),"Cannot read MP4 headers");
    qint64 pos=0,n=f.size();while(pos<n){
        require(f.seek(pos),"Cannot seek MP4 box");auto h=f.read(8);require(h.size()==8,"Truncated MP4 header");
        quint64 size=u32(h,0);qint64 head=8;
        if(size==1){h+=f.read(8);size=u64(h,8);head=16;}
        else if(!size)size=quint64(n-pos);
        require(size>=quint64(head)&&size<=quint64(n-pos),"Invalid top-level MP4 size");
        if(h.mid(4,4)=="moov"){
            require(size-quint64(head)<=256ULL*1024*1024,"MP4 metadata exceeds 256 MiB");
            auto data=f.read(qint64(size)-head);
            require(data.size()==qint64(size)-head,"Truncated MP4 metadata");
            return {pos,pos+qint64(size),n,data};
        }
        pos+=qint64(size);
    }
    throw std::runtime_error("No MP4 moov box");
}
inline bool v1(const QByteArray& b){require(!b.isEmpty()&&(b[0]==0||b[0]==1),"Unsupported MP4 clock version");return b[0]==1;}
inline quint32 scale(const QByteArray& b){return u32(b,v1(b)?20:12);}
inline quint64 duration(const QByteArray& b,bool track){
    return v1(b)?u64(b,track?28:24):u32(b,track?20:16);
}
inline void setDuration(QByteArray& b,bool track,quint64 value){
    if(v1(b))set64(b,track?28:24,value);
    else {require(value<=std::numeric_limits<quint32>::max(),"MP4 duration overflows version 0");set32(b,track?20:16,quint32(value));}
}
inline int movieClock(const QString& path){
    const auto b=split(readMovie(path).data);auto value=scale(get(b,"mvhd").data);
    require(value>0&&value<=quint32(std::numeric_limits<int>::max()),"Unsupported source MP4 movie clock");
    return int(value);
}
inline QByteArray handler(const Boxes& t){
    return get(split(get(t,"mdia").data),"hdlr").data.mid(8,4);
}
inline quint32 trackId(const Boxes& t){
    const auto& b=get(t,"tkhd").data;return u32(b,v1(b)?20:12);
}
inline void replaceTypes(Boxes& target,const Boxes& source,const QList<QByteArray>& types){
    Boxes replacement;for(const auto& b:source)if(types.contains(b.type))replacement.append(b);
    Boxes result;bool inserted=false;
    for(const auto& b:target){
        if(types.contains(b.type)){if(!inserted){result.append(replacement);inserted=true;}}
        else result.append(b);
    }
    if(!inserted)result.append(replacement);target=std::move(result);
}
inline quint32 sampleCount(const Boxes& st){
    for(const auto& b:st)if(b.type=="stsz"||b.type=="stz2")return u32(b.data,8);
    throw std::runtime_error("MP4 sample count missing");
}
inline void audioTiming(Boxes& dest,const Boxes& src){
    auto dmedia=split(get(dest,"mdia").data),smedia=split(get(src,"mdia").data);
    auto dminf=split(get(dmedia,"minf").data),sminf=split(get(smedia,"minf").data);
    auto dstbl=split(get(dminf,"stbl").data),sstbl=split(get(sminf,"stbl").data);
    require(sampleCount(dstbl)==sampleCount(sstbl),"MP4 audio sample count changed");
    require(scale(get(dmedia,"mdhd").data)==scale(get(smedia,"mdhd").data),"MP4 audio media timescale changed");
    // All audio samples stay in their original order. Preserve only timing /
    // recovery grouping. Chunk offsets, sample sizes and descriptions belong
    // to the newly muxed bytes and MUST NOT be copied.
    replaceTypes(dstbl,sstbl,{"stts","ctts","sgpd","sbgp"});
    get(dminf,"stbl").data=join(dstbl);get(dmedia,"minf").data=join(dminf);
    get(dmedia,"mdhd").data=get(smedia,"mdhd").data;get(dest,"mdia").data=join(dmedia);
    replaceTypes(dest,src,{"edts"});
    setDuration(get(dest,"tkhd").data,true,duration(get(src,"tkhd").data,true));
}
inline void preserveAudio(const QString& source,const QString& staged,const QList<quint32>& sourceTrackIds){
    if(sourceTrackIds.isEmpty())return;
    auto sm=readMovie(source),dm=readMovie(staged);
    require(dm.end==dm.fileSize,"Staged MP4 must have trailing moov for clock repair");
    auto src=split(sm.data),dest=split(dm.data);
    require(scale(get(src,"mvhd").data)==scale(get(dest,"mvhd").data),"MP4 movie timescale changed");
    QList<Boxes> audio;
    for(auto id:sourceTrackIds){
        bool found=false;for(const auto& b:src)if(b.type=="trak"){
            auto track=split(b.data);if(handler(track)=="soun"&&trackId(track)==id){audio.append(track);found=true;break;}
        }
        require(found,"Source MP4 audio track missing");
    }
    qsizetype i=0;quint64 movieDuration=0;
    for(auto& b:dest)if(b.type=="trak"){
        auto track=split(b.data);
        if(handler(track)=="soun"){
            require(i<audio.size(),"Unexpected staged audio track");audioTiming(track,audio.at(i++));b.data=join(track);
        }
        movieDuration=std::max(movieDuration,duration(get(track,"tkhd").data,true));
    }
    require(i==audio.size(),"Staged audio track missing");
    setDuration(get(dest,"mvhd").data,false,movieDuration);
    auto bytes=join(Boxes{{"moov",join(dest)}});
    QFile f(staged);require(f.open(QIODevice::ReadWrite)&&f.seek(dm.offset),"Cannot open staged MP4 metadata");
    require(f.write(bytes)==bytes.size()&&f.resize(dm.offset+bytes.size())&&f.flush(),"Cannot restore source audio timing metadata");
}
}
