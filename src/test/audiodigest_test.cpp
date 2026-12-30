#include "sources/audiodigest.h"

#include <gtest/gtest.h>

#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <random>

#include "sources/metadatasourcetaglib.h"
#include "test/mixxxtest.h"
#include "track/trackmetadata.h"

// > AI-generated code — start. Written by an AI agent (Claude); review before reuse.

namespace {

struct ReferenceFile {
    const char* fileName;
    const char* digest;
    qint64 audioOffset;
};

const ReferenceFile kReferenceFiles[] = {
        {"id3-test-data/all.mp3", "630b790a07ee6d457f8191e07b898923", 2048},
        {"id3-test-data/artist.mp3", "630b790a07ee6d457f8191e07b898923", 1317},
        {"id3-test-data/empty.mp3", "630b790a07ee6d457f8191e07b898923", 1253},
        {"id3-test-data/TOAL_TPE2.mp3", "630b790a07ee6d457f8191e07b898923", 3352},
        {"id3-test-data/free_mode_garbage.mp3", "142c3000c4dad0878e48a082453aa661", 10967},
        {"id3-test-data/cover-test-øé~ł€˚-jpg.mp3", "bb3846eac30d54409094fa952023070e", 65278},
        {"id3-test-data/cover-test-øé~ł€˚-png.mp3", "bb3846eac30d54409094fa952023070e", 62630},
        {"id3-test-data/cover-test-øé~ł€˚-vbr.mp3", "579433db45d4b461ed74a47b5db04419", 61202},
        {"id3-test-data/cover-test-øé~ł€˚.aiff", "800f88bdbcf3612d6766c2d17589b744", 1332193},
        {"id3-test-data/cover-test-øé~ł€˚-alac.caf", "2183509b1897906871817791cfdfbc25", 1326067},
        {"id3-test-data/cover-test-øé~ł€˚.flac", "35937c641b8f546b178435380503202a", 265357},
        {"id3-test-data/cover-test-øé~ł€˚-ffmpeg-aac.m4a",
                "ad791bfd3acb86ab50e86f39908bb7e5",
                220049},
        {"id3-test-data/cover-test-øé~ł€˚-itunes-12.3.0-aac.m4a",
                "584900e00d853bf1388d3dd7913c263b",
                186910},
        {"id3-test-data/cover-test-øé~ł€˚-itunes-12.7.0-aac.m4a",
                "dbceb3417ea79db79128603d97933c78",
                186854},
        {"id3-test-data/cover-test-øé~ł€˚-itunes-12.7.0-alac.m4a",
                "1a6a096f9252cb2df794720a3702e80c",
                493298},
        {"id3-test-data/cover-test-øé~ł€˚.m4v", "05574b2240d7a26ce3bf74e6c5b36350", 200},
        {"id3-test-data/cover-test-øé~ł€˚.ogg", "10735e65197fc7cb6f3abda6d4c3035b", 48483},
        {"id3-test-data/cover-test-øé~ł€˚.opus", "ef41a72c05cd8ae36264121f19fe79c4", 326130},
        {"id3-test-data/cover-test-øé~ł€˚.wav", "8a31967c491d3935962294d58b0f5d3a", 1331707},
        {"id3-test-data/cover-test-øé~ł€˚.wma", "2e2ea0ef5d028e097715d67cc0087983", 259522},
        {"id3-test-data/cover-test-øé~ł€˚.wv", "6a049ec58b72a155a11b971da685bb87", 519875},
        {"sine-30.wav", "f3c106a54541446d7a873753511a3a09", 1323022},
        {"stems/stem01/sin_AAC_256kbps_VBR.stem.mp4",
                "7df14dab3f9f1a669f4918e71e5b493f",
                407720},
};

QByteArray readFile(const QString& filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

bool writeFile(const QString& filePath, const QByteArray& data) {
    QFile file(filePath);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
            file.write(data) == data.size();
}

QByteArray pseudoRandomBytes(qsizetype size, std::uint32_t seed) {
    std::mt19937 generator(seed);
    std::uniform_int_distribution<int> byteValue(0, 255);
    QByteArray bytes(size, Qt::Uninitialized);
    for (auto& byte : bytes) {
        byte = static_cast<char>(byteValue(generator));
    }
    return bytes;
}

const char* const kAudioSuffixes[] = {"mp3",
        "mp2",
        "flac",
        "ogg",
        "opus",
        "wav",
        "aiff",
        "caf",
        "wma",
        "m4a",
        "mp4",
        "aac",
        "adts",
        "ac3",
        "mpc",
        "wv",
        "mod",
        "it",
        "s3m",
        "stm",
        "xm",
        "okt"};

// MPEG-4 AAC LC, 44.1 kHz, stereo, no CRC
QByteArray adtsFrame(int size) {
    QByteArray frame(size, '\x55');
    frame[0] = '\xFF';
    frame[1] = '\xF1';
    frame[2] = '\x50';
    frame[3] = static_cast<char>(0x80 | ((size >> 11) & 0x03));
    frame[4] = static_cast<char>((size >> 3) & 0xFF);
    frame[5] = static_cast<char>(((size & 0x07) << 5) | 0x1F);
    frame[6] = '\xFC';
    return frame;
}

// 48 kHz, 32 kbit/s: 64 words
QByteArray ac3Frame() {
    QByteArray frame(128, '\x55');
    frame[0] = '\x0B';
    frame[1] = '\x77';
    frame[4] = '\x00';
    frame[5] = static_cast<char>(8 << 3);
    return frame;
}

// frmsiz 63: 64 words
QByteArray eac3Frame() {
    QByteArray frame(128, '\x55');
    frame[0] = '\x0B';
    frame[1] = '\x77';
    frame[2] = '\x00';
    frame[3] = '\x3F';
    frame[5] = static_cast<char>(16 << 3);
    return frame;
}

QByteArray withSignature(qsizetype offset, QByteArrayView signature) {
    QByteArray data(offset, '\0');
    data.append(signature);
    data.append(QByteArray(256, '\x55'));
    return data;
}

QByteArray syncsafe(quint32 value) {
    QByteArray bytes(4, '\0');
    bytes[0] = static_cast<char>((value >> 21) & 0x7F);
    bytes[1] = static_cast<char>((value >> 14) & 0x7F);
    bytes[2] = static_cast<char>((value >> 7) & 0x7F);
    bytes[3] = static_cast<char>(value & 0x7F);
    return bytes;
}

QByteArray uint32LE(quint32 value) {
    QByteArray bytes(4, '\0');
    qToLittleEndian(value, bytes.data());
    return bytes;
}

QByteArray uint32BE(quint32 value) {
    QByteArray bytes(4, '\0');
    qToBigEndian(value, bytes.data());
    return bytes;
}

QByteArray id3v2Tag(const QByteArray& text, bool withFooter) {
    QByteArray frame = QByteArrayLiteral("TIT2") + uint32BE(text.size() + 1) +
            QByteArray(2, '\0') + QByteArray(1, '\0') + text;
    const QByteArray size = syncsafe(frame.size());
    const char flags = withFooter ? 0x10 : 0x00;
    return QByteArrayLiteral("ID3\x04\x00") + QByteArray(1, flags) + size + frame +
            (withFooter ? QByteArrayLiteral("3DI\x04\x00") + QByteArray(1, flags) + size
                        : QByteArray());
}

QByteArray apeV2Tag() {
    const QByteArray item = uint32LE(5) + uint32LE(0) + QByteArrayLiteral("Title\0hello");
    const quint32 size = item.size() + 32;
    const QByteArray headerOrFooterRest = uint32LE(2000) + uint32LE(size) + uint32LE(1);
    return QByteArrayLiteral("APETAGEX") + headerOrFooterRest + uint32LE(0xA0000000) +
            QByteArray(8, '\0') + item + QByteArrayLiteral("APETAGEX") +
            headerOrFooterRest + uint32LE(0x80000000) + QByteArray(8, '\0');
}

QByteArray lyrics3v2Tag() {
    const QByteArray content = QByteArrayLiteral("LYRICSBEGININD0000210LYR00005hello");
    return content + QByteArray::number(content.size()).rightJustified(6, '0') +
            QByteArrayLiteral("LYRICS200");
}

QByteArray id3v1Tag() {
    return QByteArrayLiteral("TAG") + QByteArray(125, 'x');
}

} // namespace

class AudioDigestTest : public MixxxTest {
  protected:
    static QString testFilePath(const char* fileName) {
        return getOrInitTestDir().filePath(QString::fromUtf8(fileName));
    }

    QString copyToTemp(const char* fileName, const QString& newFileName) {
        EXPECT_TRUE(m_tempDir.isValid());
        const QString tempFilePath = m_tempDir.filePath(newFileName);
        QFile::remove(tempFilePath);
        mixxxtest::copyFile(testFilePath(fileName), tempFilePath);
        return tempFilePath;
    }

    static QString suffixOf(const char* fileName) {
        return QFileInfo(QString::fromUtf8(fileName)).suffix();
    }

    static QString hexDigest(const QString& filePath) {
        const auto digest = mixxx::computeAudioDigest(filePath);
        return digest ? QString::fromLatin1(digest->toHex()) : QStringLiteral("none");
    }

    QTemporaryDir m_tempDir;
};

TEST_F(AudioDigestTest, referenceDigests) {
    for (const auto& file : kReferenceFiles) {
        const auto digest = mixxx::computeAudioDigest(testFilePath(file.fileName));
        ASSERT_TRUE(digest.has_value()) << file.fileName;
        EXPECT_EQ(16, digest->size()) << file.fileName;
        EXPECT_EQ(QByteArray(file.digest), digest->toHex()) << file.fileName;
    }
}

TEST_F(AudioDigestTest, sameAudioWithDifferentTags) {
    const QString digest = hexDigest(testFilePath("id3-test-data/empty.mp3"));
    EXPECT_EQ(digest, hexDigest(testFilePath("id3-test-data/all.mp3")));
    EXPECT_EQ(digest, hexDigest(testFilePath("id3-test-data/artist.mp3")));
    EXPECT_EQ(digest, hexDigest(testFilePath("id3-test-data/TOAL_TPE2.mp3")));

    const QString coverDigest = hexDigest(testFilePath("id3-test-data/cover-test-øé~ł€˚-jpg.mp3"));
    EXPECT_EQ(coverDigest, hexDigest(testFilePath("id3-test-data/cover-test-øé~ł€˚-png.mp3")));

    // A different encoding of the same music is different audio data
    EXPECT_NE(coverDigest, hexDigest(testFilePath("id3-test-data/cover-test-øé~ł€˚-vbr.mp3")));
}

TEST_F(AudioDigestTest, unsupportedFiles) {
    EXPECT_FALSE(mixxx::computeAudioDigest(testFilePath("id3-test-data/README")));
    EXPECT_FALSE(mixxx::computeAudioDigest(testFilePath("id3-test-data/cover_test.jpg")));
    EXPECT_FALSE(mixxx::computeAudioDigest(testFilePath("id3-test-data/reference_cover.png")));
    EXPECT_FALSE(mixxx::computeAudioDigest(m_tempDir.filePath("does-not-exist.mp3")));

    for (const auto& suffix : {"mp3", "flac", "ogg", "wav", "aiff", "m4a", "wv", "mod"}) {
        const QString filePath = m_tempDir.filePath(
                QStringLiteral("empty.") + QLatin1String(suffix));
        ASSERT_TRUE(writeFile(filePath, QByteArray()));
        EXPECT_FALSE(mixxx::computeAudioDigest(filePath)) << suffix;
    }

    const QString tagOnly = m_tempDir.filePath(QStringLiteral("tag-only.mp3"));
    ASSERT_TRUE(writeFile(tagOnly, id3v2Tag("title", false)));
    EXPECT_FALSE(mixxx::computeAudioDigest(tagOnly));
}

TEST_F(AudioDigestTest, changedAudioByteChangesDigest) {
    for (const auto& file : kReferenceFiles) {
        const QString filePath = copyToTemp(file.fileName,
                QStringLiteral("flipped.") + suffixOf(file.fileName));
        QByteArray data = readFile(filePath);
        ASSERT_LT(file.audioOffset, data.size()) << file.fileName;
        data[file.audioOffset] = static_cast<char>(data.at(file.audioOffset) ^ 0x01);
        ASSERT_TRUE(writeFile(filePath, data));
        const auto digest = mixxx::computeAudioDigest(filePath);
        ASSERT_TRUE(digest.has_value()) << file.fileName;
        EXPECT_NE(QByteArray(file.digest), digest->toHex()) << file.fileName;
    }
}

TEST_F(AudioDigestTest, changedTagByteKeepsDigest) {
    const QString filePath = copyToTemp("id3-test-data/artist.mp3", QStringLiteral("artist.mp3"));
    QByteArray data = readFile(filePath);
    const auto index = data.indexOf("Test Artist");
    ASSERT_GE(index, 0);
    data[index] = 'B';
    ASSERT_TRUE(writeFile(filePath, data));
    EXPECT_EQ(QStringLiteral("630b790a07ee6d457f8191e07b898923"), hexDigest(filePath));
}

TEST_F(AudioDigestTest, mixxxTagWriterKeepsDigest) {
    // All formats that Mixxx can write tags to. Ogg files are re-paginated
    // and MP4 chunk offsets are rewritten when the tags grow.
    const char* const fileNames[] = {
            "id3-test-data/empty.mp3",
            "id3-test-data/cover-test-øé~ł€˚-jpg.mp3",
            "id3-test-data/cover-test-øé~ł€˚.flac",
            "id3-test-data/cover-test-øé~ł€˚.ogg",
            "id3-test-data/cover-test-øé~ł€˚.opus",
            "id3-test-data/cover-test-øé~ł€˚-ffmpeg-aac.m4a",
            "id3-test-data/cover-test-øé~ł€˚-itunes-12.7.0-aac.m4a",
            "id3-test-data/cover-test-øé~ł€˚-itunes-12.7.0-alac.m4a",
            "id3-test-data/cover-test-øé~ł€˚.wav",
            "id3-test-data/cover-test-øé~ł€˚.aiff",
            "id3-test-data/cover-test-øé~ł€˚.wv",
    };
    for (const auto* fileName : fileNames) {
        const QString suffix = suffixOf(fileName);
        const QString filePath = copyToTemp(fileName, QStringLiteral("tagged.") + suffix);
        const QByteArray dataBefore = readFile(filePath);
        const QString digestBefore = hexDigest(filePath);
        ASSERT_NE(QStringLiteral("none"), digestBefore) << fileName;

        mixxx::TrackMetadata trackMetadata;
        trackMetadata.refTrackInfo().setTitle(QStringLiteral("A new title"));
        trackMetadata.refTrackInfo().setArtist(QStringLiteral("A new artist"));
        trackMetadata.refTrackInfo().setComment(QString(100000, QChar('c')));
        const auto exported = mixxx::MetadataSourceTagLib(filePath, suffix)
                                      .exportTrackMetadata(trackMetadata);
        ASSERT_EQ(mixxx::MetadataSource::ExportResult::Succeeded, exported.first) << fileName;

        EXPECT_NE(dataBefore, readFile(filePath)) << fileName;
        EXPECT_EQ(digestBefore, hexDigest(filePath)) << fileName;
    }
}

TEST_F(AudioDigestTest, mpegTagsKeepDigest) {
    const QString filePath = copyToTemp("id3-test-data/empty.mp3", QStringLiteral("tags.mp3"));
    const QByteArray original = readFile(filePath);
    const QString digest = hexDigest(filePath);
    ASSERT_NE(QStringLiteral("none"), digest);

    ASSERT_TRUE(writeFile(filePath,
            id3v2Tag("first", false) + id3v2Tag("second", true) + QByteArray(100, '\0') +
                    original));
    EXPECT_EQ(digest, hexDigest(filePath));

    ASSERT_TRUE(writeFile(filePath,
            original + apeV2Tag() + lyrics3v2Tag() + id3v2Tag("appended", true) +
                    id3v1Tag()));
    EXPECT_EQ(digest, hexDigest(filePath));
}

TEST_F(AudioDigestTest, flacMetadataBlocksKeepDigest) {
    const QString filePath = copyToTemp(
            "id3-test-data/cover-test-øé~ł€˚.flac", QStringLiteral("blocks.flac"));
    const QByteArray original = readFile(filePath);
    const QString digest = hexDigest(filePath);
    ASSERT_NE(QStringLiteral("none"), digest);
    ASSERT_TRUE(original.startsWith("fLaC"));

    // A padding block
    const qsizetype streamInfoEnd = 4 + 4 + 34;
    ASSERT_EQ(0, original.at(4) & 0x80) << "STREAMINFO must not be the last block";
    const QByteArray padding = QByteArrayLiteral("\x01\x00\x01\x00") + QByteArray(256, '\0');
    QByteArray data = original;
    data.insert(streamInfoEnd, padding);
    ASSERT_TRUE(writeFile(filePath, id3v2Tag("bad tagger", false) + data + id3v1Tag()));
    EXPECT_EQ(digest, hexDigest(filePath));
}

TEST_F(AudioDigestTest, chunkOrderKeepsDigest) {
    const QString filePath = copyToTemp(
            "id3-test-data/cover-test-øé~ł€˚.wav", QStringLiteral("chunks.wav"));
    QByteArray data = readFile(filePath);
    const QString digest = hexDigest(filePath);
    ASSERT_NE(QStringLiteral("none"), digest);
    ASSERT_TRUE(data.startsWith("RIFF"));

    // Odd size, so with a pad byte
    const QByteArray listPayload = QByteArrayLiteral("INFOINAM\x05\x00\x00\x00title");
    const QByteArray list = QByteArrayLiteral("LIST") + uint32LE(listPayload.size()) +
            listPayload + QByteArray(1, '\0');
    data.insert(12, list);
    qToLittleEndian(static_cast<quint32>(data.size() - 8), data.data() + 4);
    ASSERT_TRUE(writeFile(filePath, data));
    EXPECT_EQ(digest, hexDigest(filePath));
}

TEST_F(AudioDigestTest, mp4FreeBoxKeepsDigest) {
    const QString filePath = copyToTemp(
            "id3-test-data/cover-test-øé~ł€˚-itunes-12.7.0-aac.m4a", QStringLiteral("free.m4a"));
    const QByteArray original = readFile(filePath);
    const QString digest = hexDigest(filePath);
    ASSERT_NE(QStringLiteral("none"), digest);
    ASSERT_TRUE(writeFile(filePath,
            original + uint32BE(1000) + QByteArrayLiteral("free") + QByteArray(992, '\0')));
    EXPECT_EQ(digest, hexDigest(filePath));
}

TEST_F(AudioDigestTest, truncatedFilesAreHandled) {
    for (const auto& file : kReferenceFiles) {
        const QByteArray original = readFile(testFilePath(file.fileName));
        ASSERT_FALSE(original.isEmpty()) << file.fileName;
        const QString filePath = m_tempDir.filePath(
                QStringLiteral("truncated.") + suffixOf(file.fileName));
        for (const qsizetype size : {qsizetype{1},
                     qsizetype{4},
                     qsizetype{11},
                     qsizetype{100},
                     original.size() / 2,
                     original.size() - 1}) {
            ASSERT_TRUE(writeFile(filePath, original.left(size)));
            // Must neither crash nor hang, and must be deterministic
            const auto digest = mixxx::computeAudioDigest(filePath);
            EXPECT_EQ(digest, mixxx::computeAudioDigest(filePath))
                    << file.fileName << " truncated to " << size;
        }
    }
}

TEST_F(AudioDigestTest, textWithAudioSuffixes) {
    const QByteArray text("Wed Dec 30 12:41:47 GMT 2026\n");
    for (const char* suffix : kAudioSuffixes) {
        const QString filePath = m_tempDir.filePath(
                QStringLiteral("date.") + QLatin1String(suffix));
        ASSERT_TRUE(writeFile(filePath, text));
        EXPECT_FALSE(mixxx::computeAudioDigest(filePath)) << suffix;
    }
}

TEST_F(AudioDigestTest, formatsWithoutReferenceFiles) {
    const struct {
        const char* fileName;
        QByteArray data;
        bool hasDigest;
    } cases[] = {
            {"two-frames.aac", adtsFrame(100) + adtsFrame(120), true},
            {"one-frame.aac", adtsFrame(100), true},
            {"two-frames.adts", adtsFrame(100) + adtsFrame(120), true},
            {"adif.aac", withSignature(0, "ADIF"), true},
            {"frame-then-text.aac", adtsFrame(100) + QByteArray(100, 'x'), false},
            {"bad-size.aac", adtsFrame(100).left(50) + adtsFrame(100), false},
            {"two-frames.ac3", ac3Frame() + ac3Frame(), true},
            {"two-frames-eac3.ac3", eac3Frame() + eac3Frame(), true},
            {"frame-then-text.ac3", ac3Frame() + QByteArray(128, 'x'), false},
            {"sv8.mpc", withSignature(0, "MPCK"), true},
            {"sv7.mpc", withSignature(0, "MP+"), true},
            {"no-magic.mpc", withSignature(0, "XXXX"), false},
            {"no-magic.wv", withSignature(0, "XXXX"), false},
            {"m.k.mod", withSignature(1080, "M.K."), true},
            {"8chn.mod", withSignature(1080, "8CHN"), true},
            {"16ch.mod", withSignature(1080, "16CH"), true},
            {"no-tag.mod", withSignature(1080, "ABCD"), false},
            {"module.xm", withSignature(0, "Extended Module: "), true},
            {"module.it", withSignature(0, "IMPM"), true},
            {"module.s3m", withSignature(44, "SCRM"), true},
            {"module.stm", withSignature(28, QByteArrayView("\x1A\x02", 2)), true},
            {"song.stm", withSignature(28, QByteArrayView("\x1A\x01", 2)), false},
            {"module.okt", withSignature(0, "OKTASONG"), true},
            {"xm-as.it", withSignature(0, "Extended Module: "), false},
    };
    for (const auto& testCase : cases) {
        const QString filePath = m_tempDir.filePath(QString::fromLatin1(testCase.fileName));
        ASSERT_TRUE(writeFile(filePath, testCase.data));
        EXPECT_EQ(testCase.hasDigest, mixxx::computeAudioDigest(filePath).has_value())
                << testCase.fileName;
    }
}

TEST_F(AudioDigestTest, garbageIsHandled) {
    // Must neither crash nor hang, and must be deterministic. Random data may
    // happen to look like MPEG frames, so a digest isn't ruled out.
    const QByteArray garbage = pseudoRandomBytes(64 * 1024, 1);
    for (const char* suffix : kAudioSuffixes) {
        const QString filePath = m_tempDir.filePath(
                QStringLiteral("garbage.") + QLatin1String(suffix));
        ASSERT_TRUE(writeFile(filePath, garbage));
        const auto digest = mixxx::computeAudioDigest(filePath);
        EXPECT_EQ(digest, mixxx::computeAudioDigest(filePath)) << suffix;
    }

    for (const auto& file : kReferenceFiles) {
        const QByteArray original = readFile(testFilePath(file.fileName));
        ASSERT_LT(file.audioOffset, original.size()) << file.fileName;
        const QString filePath = m_tempDir.filePath(
                QStringLiteral("corrupt.") + suffixOf(file.fileName));

        // Valid headers, followed by garbage
        const QByteArray garbageAudio = original.left(file.audioOffset) +
                pseudoRandomBytes(original.size() - file.audioOffset, 2);
        ASSERT_TRUE(writeFile(filePath, garbageAudio));
        auto digest = mixxx::computeAudioDigest(filePath);
        EXPECT_EQ(digest, mixxx::computeAudioDigest(filePath))
                << file.fileName << " with garbage audio";

        // Garbage headers after the magic bytes
        constexpr qsizetype kMagicSize = 12;
        const qsizetype headerEnd = std::min<qsizetype>(file.audioOffset, 64 * 1024);
        ASSERT_GT(headerEnd, kMagicSize) << file.fileName;
        QByteArray garbageHeaders = original;
        garbageHeaders.replace(kMagicSize,
                headerEnd - kMagicSize,
                pseudoRandomBytes(headerEnd - kMagicSize, 3));
        ASSERT_TRUE(writeFile(filePath, garbageHeaders));
        digest = mixxx::computeAudioDigest(filePath);
        EXPECT_EQ(digest, mixxx::computeAudioDigest(filePath))
                << file.fileName << " with garbage headers";
    }
}

TEST_F(AudioDigestTest, cancel) {
    const QString filePath = testFilePath("id3-test-data/cover-test-øé~ł€˚.wav");
    std::atomic<bool> cancel = false;
    EXPECT_TRUE(mixxx::computeAudioDigest(filePath, &cancel));
    cancel = true;
    EXPECT_FALSE(mixxx::computeAudioDigest(filePath, &cancel));
}

// > AI-generated code — end.
