// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/ReleaseCheck.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QVersionNumber>
#include <utility>

namespace sdrx {
namespace {
const auto releases=QStringLiteral("https://github.com/huskyyy177/SDRX/releases");
const auto api=QStringLiteral("https://api.github.com/repos/huskyyy177/SDRX/releases/latest");
constexpr auto maxResponse=1024*1024;
}
ReleaseCheck::ReleaseCheck(QObject* parent):QObject(parent) {
    deadline_.setSingleShot(true);
    connect(&deadline_,&QTimer::timeout,this,[this] {done(Timeout);});
}
ReleaseCheck::~ReleaseCheck() {cleanup();}
QString ReleaseCheck::currentVersion() const {return QCoreApplication::applicationVersion();}
QUrl ReleaseCheck::releaseUrl() const {return page_.isEmpty() ? QUrl(releases) : page_;}

void ReleaseCheck::check() {
    if (state_==Checking) return;
    state_=Checking;
    latest_.clear();notes_.clear();published_.clear();checkedAt_.clear();
    page_=QUrl();portable_=QUrl();sizeMiB_=0;
    if (!network_) network_=std::make_unique<QNetworkAccessManager>();
    // The total deadline includes DNS and the optional web fallback.
    deadline_.start(12000);
    request(false);
    emit changed();
}

void ReleaseCheck::request(bool web) {
    QNetworkRequest req(QUrl(web ? releases+"/latest" : api));
    req.setRawHeader("User-Agent","SDRX-Release-Check");
    if (!web) {
        req.setRawHeader("Accept","application/vnd.github+json");
        req.setRawHeader("X-GitHub-Api-Version","2022-11-28");
    }
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute,QNetworkRequest::AlwaysNetwork);
    req.setTransferTimeout(6500);
    reply_=web ? network_->head(req) : network_->get(req);
    reply_->setReadBufferSize(maxResponse+1);
    connect(reply_,&QNetworkReply::readyRead,this,[this] {
        if (reply_->bytesAvailable()>maxResponse) done(InvalidResponse);
    });
    connect(reply_,&QNetworkReply::finished,this,[this,web]{handleReply(web);});
}

void ReleaseCheck::handleReply(bool web) {
    const auto status=reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto error=reply_->error();
    if (web && status>=300 && status<400) {
        const auto next=reply_->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        return done(readLocation(reply_->url().resolved(next)));
    }
    if (!web && status==200 && error==QNetworkReply::NoError) {
        if (reply_->bytesAvailable()>maxResponse) return done(InvalidResponse);
        return done(readRelease(reply_->readAll()));
    }
    if (status==404) return done(NoRelease);
    if (status==403 || status==429) apiError_=RateLimited;
    else if (error==QNetworkReply::SslHandshakeFailedError) apiError_=TlsError;
    else if (error==QNetworkReply::TimeoutError || error==QNetworkReply::OperationCanceledError) apiError_=Timeout;
    else if (!web) apiError_=Offline;
    // GitHub can limit the REST API separately. Ask the official web
    // endpoint for its stable tag without following the redirect.
    if (!web && deadline_.remainingTime()>400) {
        cleanup();
        request(true);
        return;
    }
    done(apiError_);
}

ReleaseCheck::State ReleaseCheck::compare(const QString& tag) {
    static const QRegularExpression stable(QStringLiteral(R"(^[vV]?([0-9]{1,7}(?:\.[0-9]{1,7}){1,3})\z)"));
    const auto remote=stable.match(tag),local=stable.match(currentVersion());
    if (!remote.hasMatch() || !local.hasMatch()) return InvalidResponse;
    const auto difference=QVersionNumber::compare(QVersionNumber::fromString(remote.captured(1)).normalized(),
                                                  QVersionNumber::fromString(local.captured(1)).normalized());
    latest_=remote.captured(1);
    page_=QUrl(releases+"/tag/"+tag);
    return difference>0 ? Available : difference<0 ? Ahead : Current;
}

ReleaseCheck::State ReleaseCheck::readLocation(const QUrl& url) {
    const auto prefix=releases+"/tag/";
    if (!url.isValid() || !url.toString(QUrl::FullyEncoded).startsWith(prefix)) return InvalidResponse;
    return compare(url.toString(QUrl::FullyEncoded).mid(prefix.size()));
}

ReleaseCheck::State ReleaseCheck::readRelease(const QByteArray& data) {
    if (data.size()>maxResponse) return InvalidResponse;
    const auto release=QJsonDocument::fromJson(data).object();
    if (release["draft"].toBool(true) || release["prerelease"].toBool(true)) return InvalidResponse;
    const auto tag=release["tag_name"].toString();
    if (release["html_url"].toString()!=releases+"/tag/"+tag) return InvalidResponse;
    const auto status=compare(tag);
    if (status==InvalidResponse) return status;
    const auto date=QDateTime::fromString(release["published_at"].toString(),Qt::ISODate);
    if (date.isValid()) published_=date.toLocalTime().toString("yyyy-MM-dd HH:mm");
    // Plain text only. External Markdown images and links are never fetched.
    auto body=release["body"].toString().trimmed();
    body.replace("\r\n","\n");
    if (body.size()>3600) body=body.left(3600)+QStringLiteral("…");
    body.remove(QRegularExpression(QStringLiteral("(?m)^#{1,6} +")));
    body.replace(QRegularExpression(QStringLiteral(R"(!?\[([^\]\n]*)\]\(https?://[^)\n]*\))")),QStringLiteral("\\1"));
    notes_=body.trimmed();
    if (status==Available) {
        const auto name="SDRX-"+latest_+"-x64-portable.zip";
        const auto url=releases+"/download/"+tag+"/"+name;
        for (const auto& asset:release["assets"].toArray()) {
            const auto row=asset.toObject();
            if (row["name"].toString()==name && row["browser_download_url"].toString()==url &&
                row["state"].toString()=="uploaded" && row["size"].toDouble()>0) {
                portable_=QUrl(url);
                sizeMiB_=row["size"].toDouble()/(1024.*1024.);
                break;
            }
        }
    }
    return status;
}

void ReleaseCheck::cleanup() {
    if (auto* reply=std::exchange(reply_,nullptr)) {
        reply->disconnect(this);
        if (reply->isRunning()) reply->abort();
        reply->deleteLater();
    }
}

void ReleaseCheck::done(State result) {
    deadline_.stop();
    cleanup();
    state_=result;
    checkedAt_=QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");
    emit changed();
}
void ReleaseCheck::cancel() {if (state_==Checking) done(Cancelled);}
} // namespace sdrx
