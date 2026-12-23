#include "app/BandPlan.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QTemporaryDir>

#include <limits>

using namespace sdrx;

namespace {
QJsonObject band(double start, double end, const QString& name = "Reference", const QString& mode = "AM",
                 double bandwidth = 10000.0, double step = 1000.0) {
    return {{"start", start}, {"end", end}, {"name", name}, {"mode", mode}, {"bandwidth", bandwidth}, {"step", step}};
}
QByteArray database(const QJsonArray& bands) {
    return QJsonDocument(QJsonObject{{"format", "SDRX band plan"}, {"version", 1}, {"bands", bands}}).toJson();
}
}

TEST_CASE("Band plans are empty references until the user imports data", "[bandplan]") {
    BandPlan plan;
    REQUIRE(plan.empty());
    REQUIRE(plan.matching(100000000).isEmpty());
    REQUIRE(plan.toVariantList().isEmpty());
    const auto json = QJsonDocument::fromJson(plan.toJson()).object();
    REQUIRE(json.value("referenceOnly").toBool());
    QString error;
    REQUIRE(plan.importData(plan.toJson(), &error));
    REQUIRE(error.isEmpty());
    REQUIRE(plan.empty());
}

TEST_CASE("Reference labels distinguish RF intervals and channel centres", "[bandplan]") {
    const auto& labels = BandPlan::referenceLabels();
    const auto namesAt = [&](double hz) {
        QStringList names;
        for (const auto& value : labels) {
            const auto band = value.toMap();
            const double lo = band["start"].toDouble(), hi = band["end"].toDouble();
            const bool marker = band["marker"].toBool();
            REQUIRE(band["index"].toInt() == -1);
            REQUIRE((marker ? lo == hi : lo < hi));
            if (marker ? hz == lo : hz >= lo && hz < hi) names.append(band["name"].toString());
        }
        return names;
    };
    CHECK(namesAt(1e6).contains(QStringLiteral("中波 AM 广播")));
    CHECK(namesAt(7.1e6).contains(QStringLiteral("40 米业余通信")));
    CHECK(namesAt(7.2e6) == QStringList{QStringLiteral("41 米短波广播")});
    CHECK(namesAt(10e6).contains(QStringLiteral("BPM 标准授时")));
    CHECK(namesAt(1090e6).contains(QStringLiteral("航空监视 · ADS-B / Mode S")));
    CHECK(namesAt(1090e6 + 1).isEmpty());
}

TEST_CASE("Band plan JSON normalizes modes sorts ranges and preserves metadata", "[bandplan]") {
    BandPlan plan;
    QString error;
    REQUIRE(plan.importData(database({band(118e6, 137e6, "  Aviation reference  ", "am", 8000, 25000),
                                      band(87.5e6, 108e6, "FM reference", "WFM", 150000, 100000)}), &error));
    REQUIRE(error.isEmpty());
    REQUIRE(plan.entries().size() == 2);
    REQUIRE(plan.entries()[0].start == Catch::Approx(87.5e6));
    REQUIRE(plan.entries()[1].name == "Aviation reference");
    REQUIRE(plan.entries()[1].mode == "AM");
    REQUIRE(plan.entries()[1].bandwidth == Catch::Approx(8000));
    REQUIRE(plan.entries()[1].step == Catch::Approx(25000));
    const auto uiEntry = plan.toVariantList()[1].toMap();
    REQUIRE(uiEntry.value("start").toDouble() == Catch::Approx(118e6));
    REQUIRE(uiEntry.value("end").toDouble() == Catch::Approx(137e6));
    REQUIRE(uiEntry.value("name").toString() == "Aviation reference");
    REQUIRE(uiEntry.value("mode").toString() == "AM");
    REQUIRE(uiEntry.value("bandwidth").toDouble() == Catch::Approx(8000));
    BandPlan restored;
    REQUIRE(restored.importData(plan.toJson(), &error));
    REQUIRE(restored.toVariantList() == plan.toVariantList());
}

TEST_CASE("Band plan range queries use half-open boundaries and allow overlaps", "[bandplan]") {
    BandPlan plan;
    REQUIRE(plan.importData(database({band(0, 1000, "A"), band(1000, 2000, "B"), band(500, 1500, "overlap")})));
    REQUIRE(plan.matching(-1).isEmpty());
    REQUIRE(plan.matching(0).size() == 1);
    REQUIRE(plan.matching(999).size() == 2);
    const auto edge = plan.matching(1000);
    REQUIRE(edge.size() == 2);
    REQUIRE(edge[0].name == "overlap");
    REQUIRE(edge[1].name == "B");
    REQUIRE(plan.matching(1500).size() == 1);
    REQUIRE(plan.matching(2000).isEmpty());
    REQUIRE(plan.matching(std::numeric_limits<double>::quiet_NaN()).isEmpty());
    REQUIRE(plan.matching(std::numeric_limits<double>::infinity()).isEmpty());
}

TEST_CASE("SDR sharp band plan XML imports ranges without treating step as bandwidth", "[bandplan]") {
    // Synthetic fixture follows the public XML shape; no bundled third-party
    // frequency list, colors, or geographic allocations are copied into SDRX.
    const QByteArray xml = R"(<?xml version="1.0" encoding="utf-8"?>
<ArrayOfRangeEntry xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
  <RangeEntry minFrequency="100000000" maxFrequency="101000000" color="900000FF" mode="NFM" step="2500">Test &amp; reference</RangeEntry>
  <RangeEntry minFrequency="7000000" maxFrequency="7100000" mode="cw" step="10" bandwidth="300">测试频段</RangeEntry>
</ArrayOfRangeEntry>)";
    BandPlan plan;
    QString error;
    REQUIRE(plan.importData(xml, &error));
    REQUIRE(error.isEmpty());
    REQUIRE(plan.entries().size() == 2);
    REQUIRE(plan.entries()[0].mode == "CW");
    REQUIRE(plan.entries()[0].name == QString::fromUtf8("测试频段"));
    REQUIRE(plan.entries()[0].bandwidth == Catch::Approx(300));
    REQUIRE(plan.entries()[1].name == "Test & reference");
    REQUIRE(plan.entries()[1].bandwidth == Catch::Approx(12500));
    REQUIRE(plan.entries()[1].step == Catch::Approx(2500));
    REQUIRE(plan.importData(QByteArray("\xEF\xBB\xBF") + xml));
}

TEST_CASE("Band plan rejects invalid entries atomically", "[bandplan]") {
    BandPlan plan;
    REQUIRE(plan.importData(database({band(100, 200, "Keep")})));
    const auto unchanged = plan.toJson();
    QVector<QJsonObject> invalid;
    invalid << band(200, 200) << band(-1, 100) << band(1, 10000000001.0)
            << band(1, 100, "") << band(1, 100, QString(161, 'a'))
            << band(1, 100, "Unknown", "DIGITAL") << band(1, 100, "Too narrow", "AM", 99)
            << band(1, 100, "Too wide", "AM", 80000001) << band(1, 100, "No step", "AM", 10000, 0);
    auto wrongType = band(1, 100); wrongType.insert("start", "1"); invalid << wrongType;
    auto missing = band(1, 100); missing.remove("bandwidth"); invalid << missing;
    for (const auto& item : invalid) {
        QString error;
        REQUIRE_FALSE(plan.importData(database({band(300, 400, "Would otherwise pass"), item}), &error));
        REQUIRE_FALSE(error.isEmpty());
        REQUIRE(plan.toJson() == unchanged);
    }
}

TEST_CASE("Band plan rejects unknown schemas malformed XML and XML entities", "[bandplan]") {
    const QByteArray examples[] = {
        "[]", "{}", "{bad json}",
        R"({"format":"SDRX band plan","version":2,"bands":[]})",
        R"({"format":"SDRX band plan","version":1.5,"bands":[]})",
        R"(<Other/>)", R"(<ArrayOfRangeEntry><RangeEntry mode="AM">Missing numbers</RangeEntry></ArrayOfRangeEntry>)",
        R"(<ArrayOfRangeEntry><RangeEntry minFrequency="1" maxFrequency="100" mode="AM"><nested/></RangeEntry></ArrayOfRangeEntry>)",
        R"(<ArrayOfRangeEntry>unexpected text</ArrayOfRangeEntry>)", R"(<ArrayOfRangeEntry>)",
        R"(<!DOCTYPE ArrayOfRangeEntry [<!ENTITY text "injected">]><ArrayOfRangeEntry><RangeEntry minFrequency="1" maxFrequency="100" mode="AM">&text;</RangeEntry></ArrayOfRangeEntry>)"
    };
    BandPlan plan;
    for (const auto& bytes : examples) {
        QString error;
        REQUIRE_FALSE(plan.importData(bytes, &error));
        REQUIRE_FALSE(error.isEmpty());
        REQUIRE(plan.empty());
    }
}

TEST_CASE("Band plan entry count byte limits append and removal are bounded", "[bandplan]") {
    QJsonArray maximum;
    for (qsizetype i = 0; i < BandPlan::maximumEntries; ++i)
        maximum.append(band(static_cast<double>(i) * 1000, static_cast<double>(i + 1) * 1000));
    BandPlan plan;
    REQUIRE(plan.importData(database(maximum)));
    REQUIRE(plan.entries().size() == BandPlan::maximumEntries);
    QString error;
    REQUIRE_FALSE(plan.importData(database({band(10, 20)}), &error, true));
    REQUIRE(plan.entries().size() == BandPlan::maximumEntries);
    const auto visible=plan.visible(9988000,9991000,100);
    REQUIRE(visible.size()==3);
    CHECK(visible.first().toMap()["index"].toInt()==9988);
    CHECK(visible.last().toMap()["index"].toInt()==9990);
    const auto dense=plan.visible(0,1e7,100);
    REQUIRE(dense.size()==100);
    CHECK(dense.last().toMap()["index"].toInt()>=9900);
    maximum.append(band(10, 20));
    REQUIRE_FALSE(plan.importData(database(maximum), &error));
    REQUIRE_FALSE(plan.importData(QByteArray(BandPlan::maximumFileBytes + 1, ' '), &error));
    REQUIRE(plan.entries().size() == BandPlan::maximumEntries);
    REQUIRE_FALSE(plan.remove(-1));
    REQUIRE_FALSE(plan.remove(static_cast<int>(BandPlan::maximumEntries)));
    REQUIRE(plan.remove(0));
    REQUIRE(plan.importData(database({band(10, 20, "Appended")}), &error, true));
    REQUIRE(plan.entries().front().name == "Appended");
    plan.clear();
    REQUIRE(plan.empty());
}

TEST_CASE("Band plan file round trips and failed load preserves the database", "[bandplan]") {
    QTemporaryDir directory;
    REQUIRE(directory.isValid());
    const auto path = directory.filePath(QString::fromUtf8("频段.json"));
    BandPlan plan;
    REQUIRE(plan.importData(database({band(530000, 1710000, "User reference", "AM", 10000)})));
    QString error;
    REQUIRE(plan.saveFile(path, &error));
    BandPlan restored;
    REQUIRE(restored.loadFile(path, &error));
    REQUIRE(restored.toVariantList() == plan.toVariantList());
    REQUIRE_FALSE(restored.loadFile(directory.filePath("missing.json"), &error));
    REQUIRE(restored.toVariantList() == plan.toVariantList());
    REQUIRE_FALSE(plan.saveFile(directory.path(), &error));
    REQUIRE_FALSE(error.isEmpty());
}

TEST_CASE("Band plan append cannot create a file that exceeds its reload limit", "[bandplan]") {
    QJsonArray batch;
    for (int i = 0; i < 5000; ++i)
        batch.append(band(static_cast<double>(i) * 1000, static_cast<double>(i + 1) * 1000,
                          QString(150, QChar(1))));
    const QByteArray data = database(batch);
    REQUIRE(data.size() < BandPlan::maximumFileBytes);
    BandPlan plan;
    REQUIRE(plan.importData(data));
    const QByteArray original = plan.toJson();
    QString error;
    REQUIRE_FALSE(plan.importData(data, &error, true));
    REQUIRE_FALSE(error.isEmpty());
    REQUIRE(plan.toJson() == original);
    BandPlan restored;
    REQUIRE(restored.importData(original, &error));
    REQUIRE(restored.entries().size() == 5000);
}
