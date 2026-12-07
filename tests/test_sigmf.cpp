#include "app/SigMfImport.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <QTemporaryDir>
#include <array>
#include <limits>

using namespace sdrx;

namespace {
struct SigMfFixture {
    QTemporaryDir directory;
    QJsonObject global{{"core:version", "1.2.6"}, {"core:datatype", "ci16_le"}, {"core:sample_rate", 240000}};
    QJsonArray captures{QJsonObject{{"core:sample_start", 0}, {"core:frequency", 433920000}}};
    QString metaPath() const { return directory.filePath("samples.sigmf-meta"); }
    QString dataPath() const { return directory.filePath("samples.sigmf-data"); }
    SigMfFixture() {
        REQUIRE(directory.isValid());
        QFile file(dataPath()); REQUIRE(file.open(QIODevice::WriteOnly));
        // 8 samples, I=0.5 Q=-0.5.
        const QByteArray sample = QByteArray::fromHex("004000c0");
        REQUIRE(file.write(sample.repeated(8)) == 32);
    }
    void save() const {
        QFile file(metaPath()); REQUIRE(file.open(QIODevice::WriteOnly));
        const QJsonObject root{{"global", global}, {"captures", captures}, {"annotations", QJsonArray{}}};
        REQUIRE(file.write(QJsonDocument(root).toJson()) > 0);
    }
};
}

TEST_CASE("SigMF imports metadata and reads the matching sample dataset", "[sigmf][raw]") {
    SigMfFixture file; file.save();
    SigMfMetadata metadata;
    QString error;
    REQUIRE(loadSigMfMetadata(file.metaPath(), metadata, &error));
    REQUIRE(error.isEmpty());
    REQUIRE(metadata.hasCenterFrequency);
    REQUIRE(metadata.settings.centerFrequency == 433920000);
    REQUIRE(metadata.settings.sampleRate == 240000);
    REQUIRE(metadata.settings.format == "ci16_le");
    RawIqSource source(metadata.dataPath, metadata.settings, false, false);
    REQUIRE(source.isOpen());
    std::array<cf32, 9> samples;
    REQUIRE(source.read(samples.data(), samples.size()) == 8);
    for (std::size_t i = 0; i < 8; ++i) REQUIRE(samples[i] == cf32(.5f, -.5f));
}

TEST_CASE("SigMF consecutive equivalent captures keep sample numbering distinct from byte offsets", "[sigmf]") {
    SigMfFixture file;
    file.global["core:offset"] = 1000;
    file.captures = {QJsonObject{{"core:sample_start", 1000}, {"core:global_index", 1004}, {"core:frequency", 433920000}},
                     QJsonObject{{"core:sample_start", 1004}, {"core:global_index", 1008}, {"core:frequency", 433920000}}};
    file.save();
    SigMfMetadata metadata;
    QString error;
    REQUIRE(loadSigMfMetadata(file.metaPath(), metadata, &error));
    REQUIRE(metadata.sampleOffset == 1000);
    REQUIRE(metadata.settings.dataOffsetBytes == 0);
    RawIqSource source(metadata.dataPath, metadata.settings, false, false);
    REQUIRE(source.isOpen());
    REQUIRE(source.durationSeconds() == Catch::Approx(8.0 / 240000.0));
}

TEST_CASE("SigMF optional metadata and absent center have explicit defaults", "[sigmf]") {
    SigMfFixture file;
    file.captures = {};
    file.global["core:extensions"] = QJsonArray{QJsonObject{{"name", "ignored"}, {"version", "1.0.0"}, {"optional", true}}};
    file.global["ignored:extra"] = "retained elsewhere";
    file.save();
    SigMfMetadata metadata;
    REQUIRE(loadSigMfMetadata(file.metaPath(), metadata));
    REQUIRE_FALSE(metadata.hasCenterFrequency);
    REQUIRE(metadata.settings.centerFrequency == 0);
}

TEST_CASE("SigMF validates contiguous capture timestamps with sub millisecond precision", "[sigmf]") {
    SigMfFixture file;
    file.global["core:sample_rate"] = 1000000;
    file.captures = {
        QJsonObject{{"core:sample_start", 0}, {"core:frequency", 433920000}, {"core:datetime", "2026-11-17T00:00:00.999998Z"}},
        QJsonObject{{"core:sample_start", 4}, {"core:frequency", 433920000}, {"core:datetime", "2026-11-17T00:00:01.000002Z"}}};
    file.save();
    SigMfMetadata metadata;
    REQUIRE(loadSigMfMetadata(file.metaPath(), metadata));
}

TEST_CASE("SigMF supports one non sample header and footer with a local dataset filename", "[sigmf]") {
    SigMfFixture file;
    file.global["core:dataset"] = "external.raw";
    file.global["core:trailing_bytes"] = 3;
    file.captures = {QJsonObject{{"core:sample_start", 0}, {"core:header_bytes", 5}, {"core:frequency", 433920000}}};
    {
        QFile dataset(file.directory.filePath("external.raw")); REQUIRE(dataset.open(QIODevice::WriteOnly));
        const auto bytes = QByteArray("abcde") + QByteArray::fromHex("004000c0") + QByteArray("end");
        REQUIRE(dataset.write(bytes) == 12);
    }
    file.save();
    SigMfMetadata metadata;
    REQUIRE(loadSigMfMetadata(file.metaPath(), metadata));
    REQUIRE(metadata.settings.dataOffsetBytes == 5);
    REQUIRE(metadata.settings.trailingBytes == 3);
    RawIqSource source(metadata.dataPath, metadata.settings, false, false);
    REQUIRE(source.isOpen());
    cf32 sample;
    REQUIRE(source.read(&sample, 1) == 1);
    REQUIRE(sample == cf32(.5f, -.5f));
    REQUIRE(source.read(&sample, 1) == 0);
}

TEST_CASE("SigMF rejects unsupported or ambiguous metadata without replacing previous settings", "[sigmf]") {
    SigMfFixture file;
    SECTION("wrong version") { file.global["core:version"] = "2.0.0"; }
    SECTION("version missing") { file.global.remove("core:version"); }
    SECTION("unsupported real data") { file.global["core:datatype"] = "rf32_le"; }
    SECTION("missing endian") { file.global["core:datatype"] = "cf32"; }
    SECTION("rate absent") { file.global.remove("core:sample_rate"); }
    SECTION("rate string") { file.global["core:sample_rate"] = "240000"; }
    SECTION("rate too large") { file.global["core:sample_rate"] = 100000001; }
    SECTION("excessive channels") { file.global["core:num_channels"] = 65; }
    SECTION("fractional channels") { file.global["core:num_channels"] = 1.5; }
    SECTION("fractional offset") { file.global["core:offset"] = .5; }
    SECTION("mandatory unknown extension") {
        file.global["core:extensions"] = QJsonArray{QJsonObject{{"name", "required"}, {"version", "1.0.0"}, {"optional", false}}};
    }
    SECTION("malformed extension") { file.global["core:extensions"] = QJsonArray{QJsonObject{{"name", "required"}}}; }
    SECTION("path traversal") { file.global["core:dataset"] = "../samples.sigmf-data"; }
    SECTION("absolute path") { file.global["core:dataset"] = file.dataPath(); }
    SECTION("alternate data stream") { file.global["core:dataset"] = "samples.sigmf-data:hidden"; }
    SECTION("NUL in filename") { file.global["core:dataset"] = QString("sample") + QChar(0) + "s.sigmf-data"; }
    SECTION("wrong metadata only type") { file.global["core:metadata_only"] = "false"; }
    SECTION("missing dataset") { file.global["core:dataset"] = "absent.raw"; }
    SECTION("too long header") { file.captures = {QJsonObject{{"core:sample_start", 0}, {"core:header_bytes", 33}}}; }
    SECTION("fractional header") { file.captures = {QJsonObject{{"core:sample_start", 0}, {"core:header_bytes", .5}}}; }
    SECTION("too long footer") { file.global["core:trailing_bytes"] = 33; }
    SECTION("incomplete I Q frame") { file.global["core:trailing_bytes"] = 1; }
    SECTION("missing initial capture") { file.captures = {QJsonObject{{"core:sample_start", 4}}}; }
    SECTION("capture changes sample rate") {
        file.captures.append(QJsonObject{{"core:sample_start", 4}, {"core:sample_rate", 480000}, {"core:frequency", 433920000}});
    }
    SECTION("invalid timestamp") {
        file.captures = {QJsonObject{{"core:sample_start", 0}, {"core:datetime", "2026-02-30T00:00:00Z"}}};
    }
    SECTION("unordered captures") {
        file.captures.append(QJsonObject{{"core:sample_start", 0}, {"core:frequency", 433920000}});
    }
    SECTION("capture out of file") {
        file.captures.append(QJsonObject{{"core:sample_start", 8}, {"core:frequency", 433920000}});
    }
    SECTION("fractional sample index") {
        file.captures.append(QJsonObject{{"core:sample_start", 3.5}, {"core:frequency", 433920000}});
    }
    file.save();
    SigMfMetadata metadata;
    metadata.settings.sampleRate = 960000;
    QString error;
    REQUIRE_FALSE(loadSigMfMetadata(file.metaPath(), metadata, &error));
    REQUIRE_FALSE(error.isEmpty());
    REQUIRE(metadata.settings.sampleRate == 960000);
}

TEST_CASE("SigMF rejects malformed and oversized JSON", "[sigmf]") {
    SigMfFixture file;
    QFile output(file.metaPath()); REQUIRE(output.open(QIODevice::WriteOnly));
    SECTION("malformed") { REQUIRE(output.write("{broken}") > 0); }
    SECTION("oversized") { REQUIRE(output.write(QByteArray(4 * 1024 * 1024 + 1, ' ')) > 0); }
    SECTION("wrong root type") { REQUIRE(output.write("[]") > 0); }
    SECTION("empty") {}
    output.close();
    SigMfMetadata metadata; QString error;
    REQUIRE_FALSE(loadSigMfMetadata(file.metaPath(), metadata, &error));
    REQUIRE_FALSE(error.isEmpty());
}

TEST_CASE("Changing capture centers, clocks and headers selects the requested SigMF channel and samples", "[sigmf][raw]") {
    SigMfFixture file;
    file.global["core:datatype"] = "ci16_be";
    file.global["core:num_channels"] = 2;
    file.global["core:offset"] = 100;
    file.global["core:trailing_bytes"] = 2;
    file.captures = {
        QJsonObject{{"core:sample_start",100},{"core:frequency",88e6},{"core:header_bytes",2}},
        QJsonObject{{"core:sample_start",103},{"core:global_index",501},{"core:frequency",101e6},{"core:header_bytes",5}}};
    QFile data(file.dataPath()); REQUIRE(data.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const auto frame = QByteArray::fromHex("100020004000c000");
    const auto payload = "AA" + frame.repeated(3) + "12345" + frame.repeated(2) + "ZZ";
    REQUIRE(data.write(payload) == payload.size()); data.close(); file.save();
    SigMfMetadata meta; REQUIRE(loadSigMfMetadata(file.metaPath(),meta));
    REQUIRE_FALSE(meta.continuous); REQUIRE(meta.captures.size() == 2);
    REQUIRE(meta.select(1,1)); REQUIRE(meta.settings.centerFrequency == 101e6);
    RawIqSource rx(meta.dataPath,meta.settings,false,false); std::array<cf32,8> output;
    REQUIRE(rx.read(output.data(),output.size()) == 2);
    REQUIRE(output[0] == cf32(.5f,-.5f)); REQUIRE(output[1] == output[0]);
    REQUIRE(rx.seek(0)); REQUIRE(rx.read(output.data(),1) == 1); REQUIRE(output[0] == cf32(.5f,-.5f));
    REQUIRE_FALSE(meta.select(2,0)); REQUIRE_FALSE(meta.select(1,2));
}
