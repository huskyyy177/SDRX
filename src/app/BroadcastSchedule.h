#pragma once
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVariantList>
#include <QRegularExpression>
#include <algorithm>

namespace sdrx {
class BroadcastSchedule {
    struct Row { double hz; int from,to,days,start,end; QString name,lang,site; };
    QList<Row> rows_;
    static int minute(const QString& s,bool end) {
        bool ok; int n=s.toInt(&ok);
        if (s.size()!=4 || !ok || n<0 || n%100>=60 || n>(end?2400:2359)) return -1;
        return n/100*60+n%100;
    }
    static int monthday(QString s) {
        if (s.isEmpty() || s.startsWith('[')) return 0;
        s=s.section('[',0,0).trimmed(); bool ok; int n=s.toInt(&ok);
        if (!ok || s.size()!=4 || !QDate(2000,n%100,n/100).isValid()) return -1;
        return n%100*100+n/100;
    }
    static int days(QString s) {
        if (s.isEmpty() || s=="USB" || s=="LSB") return 127;
        const QStringList names{"Mo","Tu","We","Th","Fr","Sa","Su"};
        for (int i=0;i<7;++i) s.replace(names[i],QString::number(i+1));
        if (s.size()==3 && s[1]=='-' && s[0]>='1' && s[0]<='7' && s[2]>='1' && s[2]<='7') {
            int mask=0; for (int i=s[0].digitValue()-1;;i=(i+1)%7) { mask|=1<<i; if (i==s[2].digitValue()-1) return mask; }
        }
        int mask=0;
        for (auto c:s) { if (c<'1' || c>'7') return 0; mask|=1<<(c.digitValue()-1); }
        return mask;
    }
public:
    bool parse(const QByteArray& bytes) {
        if (bytes.size()>8*1024*1024 || !bytes.startsWith("kHz") || bytes.contains('\0')) return false;
        auto text=QString::fromUtf8(bytes); if (text.contains(QChar::ReplacementCharacter)) text=QString::fromLatin1(bytes);
        static const auto codes=[] { QFile f(":/schedule/eibi-codes.json"); return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject{}; }();
        const auto languages=codes["languages"].toObject(), countries=codes["countries"].toObject(), sites=codes["sites"].toObject();
        QList<Row> rows;
        for (const auto& line:text.split('\n')) {
            const auto v=line.trimmed().split(';'); if (v.size()<11) continue;
            bool ok=false; double hz=v[0].toDouble(&ok)*1000;
            if (!ok || !(hz>=10000 && hz<=30000000) || v[4].trimmed().isEmpty() || v[4].size()>128 || v[1].size()!=9 || v[1][4]!='-') continue;
            auto a=minute(v[1].left(4),false), b=minute(v[1].right(4),true), d=days(v[2].trimmed());
            const int persistence=v[8].toInt(&ok); if (!ok || persistence%10==8 || a<0 || b<0 || a==b || !d) continue;
            const auto start=monthday(v[9]),end=monthday(v[10]); if (start<0 || end<0) continue;
            QString country=v[3].trimmed(), site=v[7].trimmed();
            if (site.startsWith('/')) { const auto remote=site.mid(1); country=remote.section('-',0,0); site=remote.section('-',1); }
            const auto location=countries[country].toString(country);
            const QString transmitter=site.isEmpty() ? location : location+" / "+sites[country+"/"+site].toString(site);
            const auto lang=v[5].trimmed();
            rows.append({hz,a,b,d,start,end,v[4].trimmed(),languages[lang].toString(lang),transmitter});
            if (rows.size()>80000) return false;
        }
        if (rows.isEmpty()) return false;
        std::stable_sort(rows.begin(),rows.end(),[](auto& a,auto& b){return a.hz<b.hz;}); rows_=std::move(rows); return true;
    }
    qsizetype size() const { return rows_.size(); }
    QVariantList active(QDateTime t,double lo,double hi) const {
        t=t.toUTC(); int m=t.time().hour()*60+t.time().minute(); QVariantList result;
        for (auto it=std::lower_bound(rows_.begin(),rows_.end(),lo,[](const Row& r,double f){return r.hz<f;}); it!=rows_.end() && it->hz<=hi && result.size()<256; ++it) {
            const auto& r=*it; QDate day=t.date();
            if (r.from<r.to) { if (m<r.from || m>=r.to) continue; }
            else if (m<r.to) day=day.addDays(-1); else if (m<r.from) continue;
            if (!(r.days & (1<<(day.dayOfWeek()-1)))) continue;
            const int md=day.month()*100+day.day();
            if (r.start && r.end && r.start>r.end ? md<r.start && md>r.end : (r.start && md<r.start)||(r.end && md>r.end)) continue;
            QStringList label{r.name}; if (!r.lang.isEmpty()) label << r.lang; if (!r.site.isEmpty()) label << r.site;
            result.append(QVariantMap{{"name",label.join(" · ")},{"start",r.hz},{"end",r.hz},{"marker",true},{"schedule",true},{"index",-1}});
        }
        return result;
    }
    static QString season(QDate date) {
        auto lastSunday=[&](int month){QDate d(date.year(),month,31);return d.addDays(-(d.dayOfWeek()%7));};
        const bool summer=date>=lastSunday(3) && date<lastSunday(10);
        return QString(summer?'a':'b')+QString::number(date.year()-(date<lastSunday(3))).right(2);
    }
};
}
