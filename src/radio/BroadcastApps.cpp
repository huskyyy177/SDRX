#include "radio/BroadcastApps.h"
#include <QByteArrayView>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <array>

namespace sdrx::radio {
namespace {
using View=QByteArrayView;
quint8 u8(View v,qsizetype i) {return static_cast<quint8>(v[i]);}
int u16(View v,qsizetype i) {return u8(v,i)*256+u8(v,i+1);}
bool crcGood(View data) {
    quint32 crc=0xffffffff;
    for (char ch:data) {
        crc^=quint32(quint8(ch))<<24;
        for (int i=0;i<8;++i) crc=(crc<<1)^((crc&0x80000000)?0x04c11db7U:0U);
    }
    return crc==0;
}
template<class Visit> bool descriptors(View data,Visit visit) {
    while (!data.empty()) {
        if (data.size()<2 || u8(data,1)>data.size()-2) return false;
        const auto size=u8(data,1);visit(u8(data,0),data.sliced(2,size));data=data.sliced(2+size);
    }
    return true;
}
struct Parser {
    QHash<int,int> programmes,applications;
    QVariantList links;
    QSet<QString> seen;
    void application(int service,View data) {
        if (u16(data,3)!=0x10 || data.size()<12) return;
        const auto common=u16(data,8)&4095;
        if (10+common+2>data.size()) return;
        auto list=data.sliced(10+common); const auto length=u16(list,0)&4095;
        if(length!=list.size()-2) return;
        list=list.sliced(2);
        while(list.size()>=9 && links.size()<128) {
            const auto n=u16(list,7)&4095;
            if(n>list.size()-9) return;
            const int control=u8(list,6);
            QString label,location;
            QHash<int,QList<QUrl>> transports;
            QByteArray labels;
            const bool good=descriptors(list.sliced(9,n),[&](int tag,View value){
                if(tag==0 && value.size()>=3) {
                    const int profiles=u8(value,0);
                    if(profiles%5==0 && profiles+3<=value.size()) labels=value.sliced(profiles+3).toByteArray();
                } else if(tag==1 && value.size()>=4 && u8(value,3)<=value.size()-4) {
                    label=QString::fromUtf8(value.sliced(4,u8(value,3))).simplified();
                } else if(tag==0x15) location=QString::fromUtf8(value);
                else if(tag==2 && value.size()>=5 && u16(value,0)==3) {
                    const int labelId=u8(value,2),baseLength=u8(value,3);
                    if(4+baseLength>=value.size()) return;
                    const auto base=value.sliced(4,baseLength).toByteArray();
                    const int count=u8(value,4+baseLength);
                    auto extensions=value.sliced(5+baseLength);
                    if(!count) transports[labelId].append(QUrl::fromEncoded(base,QUrl::StrictMode));
                    for(int i=0;i<count && !extensions.empty();++i) {
                        const int len=u8(extensions,0);if(len>extensions.size()-1) return;
                        transports[labelId].append(QUrl::fromEncoded(base+extensions.sliced(1,len).toByteArray(),QUrl::StrictMode));extensions=extensions.sliced(1+len);
                    }
                }
            });
            if(good && (control==1 || control==2) && !location.isEmpty()) {
                for(char id:labels) for(const auto& base:transports.value(quint8(id))) {
                    const QUrl local(location,QUrl::StrictMode);
                    if(!local.isRelative() || !local.host().isEmpty()) continue;
                    const auto url=base.resolved(local);
                    if(!url.isValid() || (url.scheme()!="https" && url.scheme()!="http") || url.host().isEmpty() || !url.userInfo().isEmpty()) continue;
                    const auto identity=QString::number(service)+"/"+QString::fromLatin1(list.first(6).toByteArray().toHex())+"/"+url.toString();
                    if(seen.contains(identity) || links.size()>=128) continue;
                    seen.insert(identity); links.append(QVariantMap{{"service",service},{"title",label.isEmpty()?url.host():label},{"url",url.toString()}});
                }
            }
            list=list.sliced(n+9);
        }
    }
    void section(int pid,View bytes) {
        if(bytes.size()<12 || !(u8(bytes,1)&0x80) || !(u8(bytes,5)&1) || !crcGood(bytes)) return;
        auto data=bytes.first(bytes.size()-4);
        if(pid==0 && u8(data,0)==0) {
            for(int i=8;i+4<=data.size() && programmes.size()<512;i+=4) {
                int service=u16(data,i);if(service) programmes.insert(u16(data,i+2)&8191,service);
            }
        } else if(programmes.contains(pid) && u8(data,0)==2 && data.size()>=12 && u16(data,3)==programmes[pid]) {
            int i=12+(u16(data,10)&4095);
            while(i+5<=data.size() && applications.size()<256) {
                const int n=u16(data,i+3)&4095;if(i+5+n>data.size()) return;
                if(u8(data,i)==5) descriptors(data.sliced(i+5,n),[&](int tag,View v){
                    if(tag==0x6f) for(int j=0;j+3<=v.size();j+=3) if((u16(v,j)&0x7fff)==0x10) applications.insert(u16(data,i+1)&8191,programmes[pid]);
                });
                i+=5+n;
            }
        } else if(applications.contains(pid) && u8(data,0)==0x74) application(applications[pid],data);
    }
    struct Partial {int counter=-1;QByteArray bytes;};
    QHash<int,Partial> partials;
    void append(int pid,Partial& part,View data,bool mayStart) {
        while(!data.empty()) {
            if(part.bytes.isEmpty() && (!mayStart || u8(data,0)==255)) return;
            if(part.bytes.size()<3) {
                auto n=std::min(3-part.bytes.size(),data.size());part.bytes.append(data.data(),n);data=data.sliced(n);
                if(part.bytes.size()<3) return;
            }
            const int total=3+(u16(part.bytes,1)&4095);
            const auto n=std::min(qsizetype(total)-part.bytes.size(),data.size());part.bytes.append(data.data(),n);data=data.sliced(n);
            if(part.bytes.size()<total) return;
            section(pid,part.bytes);part.bytes.clear();
        }
    }
    void packet(View packet) {
        if(u8(packet,0)!=0x47) return;
        const int pid=u16(packet,1)&8191;
        if(pid && !programmes.contains(pid) && !applications.contains(pid)) return;
        auto& part=partials[pid];
        if((u8(packet,1)&0x80) || (u8(packet,3)&0xc0)) {part={};return;}
        int start=4;
        if(u8(packet,3)&0x20) {const int len=u8(packet,4);if(len && (u8(packet,5)&0x80)) part={};start+=1+len;}
        if(!(u8(packet,3)&0x10) || start>=188) return;
        const int counter=u8(packet,3)&15;
        if(counter==part.counter) return;
        if(((part.counter+1)&15)!=counter) part.bytes.clear();
        part.counter=counter;
        auto data=packet.sliced(start);const bool first=u8(packet,1)&0x40;
        if(first) {
            const int pointer=u8(data,0);data=data.sliced(1);
            if(pointer>data.size()) {part.bytes.clear();return;}
            if(!part.bytes.isEmpty()) append(pid,part,data.first(pointer),false);
            part.bytes.clear();data=data.sliced(pointer);
        }
        append(pid,part,data,first);
    }
};
}
QVariantList readBroadcastApps(const QString& path) {
    QFile input(path); if(!input.open(QIODevice::ReadOnly)) return {};
    Parser parser; std::array<char,188*256> block{};
    for(int batch=0;batch<512;++batch) {
        auto n=input.read(block.data(),block.size());if(n<=0) break;
        for(qsizetype i=0;i+188<=n;i+=188) {if(block[i]!=0x47) return {};parser.packet(View(block.data()+i,188));}
    }
    return parser.links;
}
}
