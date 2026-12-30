#include "sources/audiodigest.h"

#include <QByteArrayView>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>

#include "util/assert.h"
#include "util/logger.h"

// > AI-generated code — start. Written by an AI agent (Claude); review before reuse.

namespace mixxx {

namespace {

const Logger kLogger("AudioDigest");

constexpr QCryptographicHash::Algorithm kHashAlgorithm = QCryptographicHash::Md5;

constexpr qint64 kReadChunkSize = 1024 * 1024;

constexpr qint64 kMpegFrameSearchSize = 1024 * 1024;
constexpr int kMpegFreeFormatMinFrameSize = 24;
constexpr int kMpegFreeFormatMaxFrameSize = 8192;
constexpr qint64 kMpegFrameValidationSize = 2 * kMpegFreeFormatMaxFrameSize + 16;

constexpr int kMaxLeadingId3v2Tags = 16;
constexpr int kMaxTrailingTags = 32;
constexpr qint64 kMaxOggPacketSize = 128 * 1024 * 1024;

constexpr char kAsfHeaderObjectGuid[] =
        "\x30\x26\xB2\x75\x8E\x66\xCF\x11\xA6\xD9\x00\xAA\x00\x62\xCE\x6C";
constexpr char kAsfDataObjectGuid[] =
        "\x36\x26\xB2\x75\x8E\x66\xCF\x11\xA6\xD9\x00\xAA\x00\x62\xCE\x6C";
constexpr char kAsfStreamPropertiesObjectGuid[] =
        "\x91\x07\xDC\xB7\xB7\xA9\xCF\x11\x8E\xE6\x00\xC0\x0C\x20\x53\x65";
constexpr qsizetype kAsfGuidSize = 16;
constexpr qint64 kAsfObjectHeaderSize = 24; // GUID + 64-bit size
constexpr qint64 kAsfHeaderObjectSize = 30; // + object count + 2 reserved bytes

bool isCanceled(const std::atomic<bool>* pCancel) {
    return pCancel && pCancel->load(std::memory_order_relaxed);
}

quint32 syncsafeToUInt(const char* pData) {
    const auto* p = reinterpret_cast<const uchar*>(pData);
    return (quint32{p[0]} << 21) | (quint32{p[1]} << 14) |
            (quint32{p[2]} << 7) | quint32{p[3]};
}

bool isSyncsafe(const char* pData) {
    const auto* p = reinterpret_cast<const uchar*>(pData);
    return p[0] < 0x80 && p[1] < 0x80 && p[2] < 0x80 && p[3] < 0x80;
}

template<typename T>
T fromLittleEndian(const QByteArray& data, qsizetype offset) {
    DEBUG_ASSERT(offset >= 0 && offset + qsizetype{sizeof(T)} <= data.size());
    return qFromLittleEndian<T>(data.constData() + offset);
}

template<typename T>
T fromBigEndian(const QByteArray& data, qsizetype offset) {
    DEBUG_ASSERT(offset >= 0 && offset + qsizetype{sizeof(T)} <= data.size());
    return qFromBigEndian<T>(data.constData() + offset);
}

class Reader {
  public:
    explicit Reader(QFile* pFile)
            : m_pFile(pFile),
              m_size(pFile->size()) {
    }

    qint64 size() const {
        return m_size;
    }

    std::optional<QByteArray> read(qint64 pos, qint64 len) const {
        if (pos < 0 || len < 0 || pos > m_size || len > m_size - pos) {
            return std::nullopt;
        }
        if (!m_pFile->seek(pos)) {
            return std::nullopt;
        }
        QByteArray data = m_pFile->read(len);
        if (data.size() != len) {
            return std::nullopt;
        }
        return data;
    }

    template<qsizetype N>
    bool matches(qint64 pos, const char (&magic)[N]) const {
        return matches(pos, QByteArrayView(magic, N - 1));
    }

    bool matches(qint64 pos, QByteArrayView magic) const {
        const auto data = read(pos, magic.size());
        return data && QByteArrayView(*data) == magic;
    }

  private:
    QFile* const m_pFile;
    const qint64 m_size;
};

class SectionHash {
  public:
    SectionHash()
            : m_hash(kHashAlgorithm) {
    }

    void addSection(const char (&tag)[5], QByteArrayView data) {
        addSectionHeader(tag, data.size());
        m_hash.addData(data);
    }

    bool addSection(const char (&tag)[5],
            const Reader& reader,
            qint64 begin,
            qint64 end,
            const std::atomic<bool>* pCancel) {
        VERIFY_OR_DEBUG_ASSERT(begin >= 0 && begin <= end && end <= reader.size()) {
            return false;
        }
        addSectionHeader(tag, end - begin);
        for (qint64 pos = begin; pos < end;) {
            if (isCanceled(pCancel)) {
                return false;
            }
            const qint64 len = std::min(kReadChunkSize, end - pos);
            const auto data = reader.read(pos, len);
            if (!data) {
                return false;
            }
            m_hash.addData(*data);
            pos += len;
        }
        return true;
    }

    QByteArray result() const {
        return m_hash.result();
    }

  private:
    void addSectionHeader(const char (&tag)[5], qint64 length) {
        DEBUG_ASSERT(length >= 0);
        m_hash.addData(QByteArrayView(tag, 4));
        const quint64 lengthLE = qToLittleEndian(static_cast<quint64>(length));
        m_hash.addData(QByteArrayView(
                reinterpret_cast<const char*>(&lengthLE), sizeof(lengthLE)));
    }

    QCryptographicHash m_hash;
};

qint64 id3v2TagSize(const Reader& reader, qint64 pos) {
    const auto header = reader.read(pos, 10);
    if (!header || !header->startsWith("ID3")) {
        return 0;
    }
    const auto* p = reinterpret_cast<const uchar*>(header->constData());
    if (p[3] == 0xFF || p[4] == 0xFF || !isSyncsafe(header->constData() + 6)) {
        return 0;
    }
    qint64 size = 10 + syncsafeToUInt(header->constData() + 6);
    const bool hasFooter = p[3] >= 4 && (p[5] & 0x10);
    if (hasFooter) {
        size += 10;
    }
    return size;
}

qint64 skipLeadingId3v2Tags(const Reader& reader) {
    qint64 pos = 0;
    for (int i = 0; i < kMaxLeadingId3v2Tags; ++i) {
        const qint64 size = id3v2TagSize(reader, pos);
        if (size == 0 || size > reader.size() - pos) {
            break;
        }
        pos += size;
    }
    return pos;
}

qint64 stripTrailingTags(const Reader& reader, qint64 begin) {
    qint64 end = reader.size();
    for (int i = 0; i < kMaxTrailingTags; ++i) {
        const qint64 avail = end - begin;
        if (avail >= 128 && reader.matches(end - 128, "TAG")) {
            end -= 128;
            if (end - begin >= 227 && reader.matches(end - 227, "TAG+")) {
                end -= 227;
            }
            continue;
        }
        if (avail >= 32 && reader.matches(end - 32, "APETAGEX")) {
            const auto footer = reader.read(end - 32, 32);
            if (footer) {
                const qint64 size = fromLittleEndian<quint32>(*footer, 12);
                const quint32 flags = fromLittleEndian<quint32>(*footer, 20);
                const qint64 total = size + ((flags & 0x80000000u) ? 32 : 0);
                if (size >= 32 && total <= avail) {
                    end -= total;
                    continue;
                }
            }
        }
        if (avail >= 15 && reader.matches(end - 9, "LYRICS200")) {
            const auto digits = reader.read(end - 15, 6);
            if (digits &&
                    std::all_of(digits->cbegin(), digits->cend(), [](char c) {
                        return c >= '0' && c <= '9';
                    })) {
                const qint64 total = digits->toLongLong() + 15;
                if (total <= avail && reader.matches(end - total, "LYRICSBEGIN")) {
                    end -= total;
                    continue;
                }
            }
        }
        // Lyrics3v1: up to 5100 bytes between "LYRICSBEGIN" and "LYRICSEND"
        if (avail >= 20 && reader.matches(end - 9, "LYRICSEND")) {
            const qint64 searchBegin = std::max(begin, end - 9 - 5100 - 11);
            const auto data = reader.read(searchBegin, end - 9 - searchBegin);
            if (data) {
                const qsizetype index = data->lastIndexOf("LYRICSBEGIN");
                if (index >= 0) {
                    end = searchBegin + index;
                    continue;
                }
            }
        }
        // ID3v2 footer ("3DI") of an appended tag
        if (avail >= 20 && reader.matches(end - 10, "3DI")) {
            const auto footer = reader.read(end - 10, 10);
            if (footer && isSyncsafe(footer->constData() + 6)) {
                const qint64 total = qint64{syncsafeToUInt(footer->constData() + 6)} + 20;
                if (total <= avail && reader.matches(end - total, "ID3")) {
                    end -= total;
                    continue;
                }
            }
        }
        break;
    }
    return end;
}

struct MpegFrameHeader {
    int versionBits;
    int layer;
    int sampleRateIndex;
    int bitrateIndex; // 0 = free format
    int frameSize;    // 0 for free format

    bool isSameStream(const MpegFrameHeader& other) const {
        return versionBits == other.versionBits &&
                layer == other.layer &&
                sampleRateIndex == other.sampleRateIndex;
    }
};

std::optional<MpegFrameHeader> parseMpegFrameHeader(QByteArrayView data, qsizetype pos) {
    if (pos < 0 || pos + 4 > data.size()) {
        return std::nullopt;
    }
    const auto* p = reinterpret_cast<const uchar*>(data.constData() + pos);
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) {
        return std::nullopt;
    }
    const int versionBits = (p[1] >> 3) & 0x03; // 0: 2.5, 1: reserved, 2: 2, 3: 1
    const int layerBits = (p[1] >> 1) & 0x03;
    const int bitrateIndex = (p[2] >> 4) & 0x0F;
    const int sampleRateIndex = (p[2] >> 2) & 0x03;
    const int padding = (p[2] >> 1) & 0x01;
    const int emphasis = p[3] & 0x03;
    if (versionBits == 1 || layerBits == 0 || bitrateIndex == 15 ||
            sampleRateIndex == 3 || emphasis == 2) {
        return std::nullopt;
    }
    const int layer = 4 - layerBits;
    if (bitrateIndex == 0) {
        return MpegFrameHeader{versionBits, layer, sampleRateIndex, 0, 0};
    }
    static constexpr int kBitrates[2][3][15] = {
            {
                    {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
                    {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
                    {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
            },
            {
                    {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
                    {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
                    {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
            },
    };
    static constexpr int kSampleRates[4][3] = {
            {11025, 12000, 8000},
            {0, 0, 0},
            {22050, 24000, 16000},
            {44100, 48000, 32000},
    };
    const bool isMpeg1 = versionBits == 3;
    const int bitrate = kBitrates[isMpeg1 ? 0 : 1][layer - 1][bitrateIndex] * 1000;
    const int sampleRate = kSampleRates[versionBits][sampleRateIndex];
    int frameSize;
    if (layer == 1) {
        frameSize = (12 * bitrate / sampleRate + padding) * 4;
    } else if (layer == 3 && !isMpeg1) {
        frameSize = 72 * bitrate / sampleRate + padding;
    } else {
        frameSize = 144 * bitrate / sampleRate + padding;
    }
    return MpegFrameHeader{versionBits, layer, sampleRateIndex, bitrateIndex, frameSize};
}

bool isValidFreeFormatFrame(QByteArrayView data, qsizetype pos, const MpegFrameHeader& header) {
    for (int distance = kMpegFreeFormatMinFrameSize;
            distance <= kMpegFreeFormatMaxFrameSize;
            ++distance) {
        const qsizetype next = pos + distance;
        if (next + 4 > data.size()) {
            return false;
        }
        const auto nextHeader = parseMpegFrameHeader(data, next);
        if (!nextHeader || nextHeader->bitrateIndex != 0 ||
                !header.isSameStream(*nextHeader)) {
            continue;
        }
        // +/- 1 padding byte
        for (int nextDistance = distance - 1; nextDistance <= distance + 1; ++nextDistance) {
            const auto thirdHeader = parseMpegFrameHeader(data, next + nextDistance);
            if (thirdHeader && thirdHeader->bitrateIndex == 0 &&
                    header.isSameStream(*thirdHeader)) {
                return true;
            }
        }
        return false;
    }
    return false;
}

std::optional<qint64> findFirstMpegFrame(
        const Reader& reader,
        qint64 begin,
        qint64 end,
        const std::atomic<bool>* pCancel) {
    const qint64 searchEnd = std::min(end, begin + kMpegFrameSearchSize);
    const qint64 dataEnd = std::min(end, searchEnd + kMpegFrameValidationSize);
    const auto buffer = reader.read(begin, dataEnd - begin);
    if (!buffer) {
        return std::nullopt;
    }
    const QByteArrayView data(*buffer);
    const qsizetype searchSize = searchEnd - begin;
    const qint64 audioSize = end - begin;
    for (qsizetype pos = 0; pos + 4 <= searchSize; ++pos) {
        if ((pos & 0xFFFF) == 0 && isCanceled(pCancel)) {
            return std::nullopt;
        }
        const auto header = parseMpegFrameHeader(data, pos);
        if (!header) {
            continue;
        }
        if (header->bitrateIndex == 0) {
            if (isValidFreeFormatFrame(data, pos, *header)) {
                return begin + pos;
            }
            continue;
        }
        const qint64 next = pos + header->frameSize;
        if (next == audioSize) {
            return begin + pos;
        }
        const auto nextHeader = parseMpegFrameHeader(data, next);
        if (nextHeader && header->isSameStream(*nextHeader)) {
            return begin + pos;
        }
    }
    return std::nullopt;
}

bool digestRiff(const Reader& reader, SectionHash* pHash, const std::atomic<bool>* pCancel) {
    const bool is64Bit = reader.matches(0, "RF64") || reader.matches(0, "BW64");
    std::optional<quint64> ds64DataSize;
    std::optional<std::pair<qint64, qint64>> fmtRange;
    std::optional<std::pair<qint64, qint64>> dataRange;
    qint64 pos = 12;
    while (!(fmtRange && dataRange) && pos + 8 <= reader.size()) {
        if (isCanceled(pCancel)) {
            return false;
        }
        const auto chunkHeader = reader.read(pos, 8);
        if (!chunkHeader) {
            return false;
        }
        const QByteArray chunkId = chunkHeader->left(4);
        qint64 chunkSize = fromLittleEndian<quint32>(*chunkHeader, 4);
        const qint64 payload = pos + 8;
        if (is64Bit && chunkId == "ds64" && chunkSize >= 24) {
            const auto ds64 = reader.read(payload, 24);
            if (ds64) {
                ds64DataSize = fromLittleEndian<quint64>(*ds64, 8);
            }
        }
        if (is64Bit && chunkId == "data" && chunkSize == 0xFFFFFFFF && ds64DataSize) {
            chunkSize = static_cast<qint64>(std::min(*ds64DataSize,
                    static_cast<quint64>(reader.size())));
        }
        if (chunkSize > reader.size() - payload) {
            if (chunkId != "data") {
                break;
            }
            // Truncated or streamed
            chunkSize = reader.size() - payload;
        }
        if (chunkId == "fmt " && !fmtRange) {
            fmtRange = std::pair(payload, payload + chunkSize);
        } else if (chunkId == "data" && !dataRange) {
            dataRange = std::pair(payload, payload + chunkSize);
        }
        pos = payload + chunkSize + (chunkSize & 1);
    }
    if (!fmtRange || !dataRange) {
        return false;
    }
    return pHash->addSection("fmt ", reader, fmtRange->first, fmtRange->second, pCancel) &&
            pHash->addSection("data", reader, dataRange->first, dataRange->second, pCancel);
}

bool digestAiff(const Reader& reader, SectionHash* pHash, const std::atomic<bool>* pCancel) {
    std::optional<std::pair<qint64, qint64>> commRange;
    std::optional<std::pair<qint64, qint64>> ssndRange;
    qint64 pos = 12;
    while (!(commRange && ssndRange) && pos + 8 <= reader.size()) {
        if (isCanceled(pCancel)) {
            return false;
        }
        const auto chunkHeader = reader.read(pos, 8);
        if (!chunkHeader) {
            return false;
        }
        const QByteArray chunkId = chunkHeader->left(4);
        qint64 chunkSize = fromBigEndian<quint32>(*chunkHeader, 4);
        const qint64 payload = pos + 8;
        if (chunkSize > reader.size() - payload) {
            if (chunkId != "SSND") {
                break;
            }
            chunkSize = reader.size() - payload;
        }
        if (chunkId == "COMM" && !commRange) {
            commRange = std::pair(payload, payload + chunkSize);
        } else if (chunkId == "SSND" && !ssndRange) {
            ssndRange = std::pair(payload, payload + chunkSize);
        }
        pos = payload + chunkSize + (chunkSize & 1);
    }
    if (!commRange || !ssndRange) {
        return false;
    }
    return pHash->addSection("COMM", reader, commRange->first, commRange->second, pCancel) &&
            pHash->addSection("SSND", reader, ssndRange->first, ssndRange->second, pCancel);
}

bool digestCaf(const Reader& reader, SectionHash* pHash, const std::atomic<bool>* pCancel) {
    static constexpr const char* kChunkIds[] = {"desc", "kuki", "pakt", "data"};
    std::optional<std::pair<qint64, qint64>> ranges[std::size(kChunkIds)];
    qint64 pos = 8;
    while (pos + 12 <= reader.size()) {
        if (isCanceled(pCancel)) {
            return false;
        }
        const auto chunkHeader = reader.read(pos, 12);
        if (!chunkHeader) {
            return false;
        }
        const QByteArray chunkId = chunkHeader->left(4);
        qint64 chunkSize = fromBigEndian<qint64>(*chunkHeader, 4);
        const qint64 payload = pos + 12;
        if (chunkSize < 0 || chunkSize > reader.size() - payload) {
            if (chunkId != "data") {
                if (chunkSize < 0) {
                    return false;
                }
                break;
            }
            chunkSize = reader.size() - payload;
        }
        for (size_t i = 0; i < std::size(kChunkIds); ++i) {
            if (chunkId == kChunkIds[i] && !ranges[i]) {
                ranges[i] = std::pair(payload, payload + chunkSize);
            }
        }
        pos = payload + chunkSize;
    }
    if (!ranges[0] || !ranges[3]) {
        return false;
    }
    for (size_t i = 0; i < std::size(kChunkIds); ++i) {
        if (!ranges[i]) {
            continue;
        }
        char tag[5] = {};
        std::memcpy(tag, kChunkIds[i], 4);
        if (!pHash->addSection(tag, reader, ranges[i]->first, ranges[i]->second, pCancel)) {
            return false;
        }
    }
    return true;
}

bool digestAsf(const Reader& reader, SectionHash* pHash, const std::atomic<bool>* pCancel) {
    const auto header = reader.read(0, kAsfHeaderObjectSize);
    if (!header) {
        return false;
    }
    const quint64 headerSize = fromLittleEndian<quint64>(*header, 16);
    const quint32 objectCount = fromLittleEndian<quint32>(*header, 24);
    if (headerSize < kAsfHeaderObjectSize || headerSize > static_cast<quint64>(reader.size())) {
        return false;
    }
    const auto headerEnd = static_cast<qint64>(headerSize);
    std::vector<std::pair<qint64, qint64>> streamPropertiesRanges;
    qint64 pos = kAsfHeaderObjectSize;
    for (quint32 i = 0; i < objectCount; ++i) {
        const auto objectHeader = reader.read(pos, kAsfObjectHeaderSize);
        if (!objectHeader || pos + kAsfObjectHeaderSize > headerEnd) {
            return false;
        }
        const quint64 objectSize = fromLittleEndian<quint64>(*objectHeader, 16);
        if (objectSize < static_cast<quint64>(kAsfObjectHeaderSize) ||
                objectSize > static_cast<quint64>(headerEnd - pos)) {
            return false;
        }
        if (objectHeader->startsWith(QByteArrayView(
                    kAsfStreamPropertiesObjectGuid, kAsfGuidSize))) {
            streamPropertiesRanges.emplace_back(
                    pos + kAsfObjectHeaderSize,
                    pos + static_cast<qint64>(objectSize));
        }
        pos += static_cast<qint64>(objectSize);
    }
    pos = headerEnd;
    const auto dataHeader = reader.read(pos, kAsfObjectHeaderSize);
    if (!dataHeader ||
            !dataHeader->startsWith(QByteArrayView(kAsfDataObjectGuid, kAsfGuidSize))) {
        return false;
    }
    const quint64 dataSize = fromLittleEndian<quint64>(*dataHeader, 16);
    qint64 dataEnd = reader.size();
    if (dataSize >= static_cast<quint64>(kAsfObjectHeaderSize) &&
            dataSize <= static_cast<quint64>(reader.size() - pos)) {
        dataEnd = pos + static_cast<qint64>(dataSize);
    }
    for (const auto& [begin, end] : streamPropertiesRanges) {
        if (!pHash->addSection("strm", reader, begin, end, pCancel)) {
            return false;
        }
    }
    return pHash->addSection("data", reader, pos + kAsfObjectHeaderSize, dataEnd, pCancel);
}

bool digestIsoBmff(const Reader& reader, SectionHash* pHash, const std::atomic<bool>* pCancel) {
    int mdatCount = 0;
    qint64 pos = 0;
    while (pos < reader.size()) {
        if (isCanceled(pCancel)) {
            return false;
        }
        const auto boxHeader = reader.read(pos, 8);
        if (!boxHeader) {
            return false;
        }
        qint64 headerSize = 8;
        quint64 boxSize = fromBigEndian<quint32>(*boxHeader, 0);
        if (boxSize == 1) {
            const auto largeSize = reader.read(pos + 8, 8);
            if (!largeSize) {
                return false;
            }
            boxSize = fromBigEndian<quint64>(*largeSize, 0);
            headerSize = 16;
        } else if (boxSize == 0) {
            boxSize = reader.size() - pos;
        }
        if (boxSize < static_cast<quint64>(headerSize) ||
                boxSize > static_cast<quint64>(reader.size() - pos)) {
            return false;
        }
        const qint64 boxEnd = pos + static_cast<qint64>(boxSize);
        if (QByteArrayView(*boxHeader).sliced(4) == "mdat") {
            if (!pHash->addSection("mdat", reader, pos + headerSize, boxEnd, pCancel)) {
                return false;
            }
            ++mdatCount;
        }
        pos = boxEnd;
    }
    return mdatCount > 0;
}

bool digestFlac(const Reader& reader,
        qint64 begin,
        SectionHash* pHash,
        const std::atomic<bool>* pCancel) {
    qint64 pos = begin + 4;
    for (bool isLastBlock = false; !isLastBlock;) {
        if (isCanceled(pCancel)) {
            return false;
        }
        const auto blockHeader = reader.read(pos, 4);
        if (!blockHeader) {
            return false;
        }
        const auto* p = reinterpret_cast<const uchar*>(blockHeader->constData());
        isLastBlock = (p[0] & 0x80) != 0;
        const qint64 blockSize = (qint64{p[1]} << 16) | (qint64{p[2]} << 8) | qint64{p[3]};
        pos += 4 + blockSize;
        if (pos > reader.size()) {
            return false;
        }
    }
    const qint64 end = stripTrailingTags(reader, pos);
    if (end <= pos) {
        return false;
    }
    return pHash->addSection("audi", reader, pos, end, pCancel);
}

class OggStream {
  public:
    OggStream()
            : m_hash(kHashAlgorithm) {
    }

    void addPacket(const QByteArray& packet) {
        const int index = m_packetIndex++;
        if (index == 0) {
            m_codec = detectCodec(packet);
        } else if (isCommentPacket(index, packet)) {
            return;
        }
        m_hash.addData(QByteArrayView("pckt", 4));
        const quint64 lengthLE = qToLittleEndian(static_cast<quint64>(packet.size()));
        m_hash.addData(QByteArrayView(
                reinterpret_cast<const char*>(&lengthLE), sizeof(lengthLE)));
        m_hash.addData(packet);
    }

    QByteArray result() const {
        return m_hash.result();
    }

    QByteArray m_packet;
    bool m_inPacket = false;
    bool m_skipPacket = false;

  private:
    enum class Codec {
        Vorbis,
        Opus,
        Flac,
        Speex,
        Other,
    };

    static Codec detectCodec(const QByteArray& packet) {
        if (packet.startsWith("\x01vorbis")) {
            return Codec::Vorbis;
        } else if (packet.startsWith("OpusHead")) {
            return Codec::Opus;
        } else if (packet.startsWith("\x7f"
                                     "FLAC")) {
            return Codec::Flac;
        } else if (packet.startsWith("Speex   ")) {
            return Codec::Speex;
        }
        return Codec::Other;
    }

    bool isCommentPacket(int index, const QByteArray& packet) const {
        switch (m_codec) {
        case Codec::Vorbis:
            return packet.startsWith("\x03vorbis");
        case Codec::Opus:
            return packet.startsWith("OpusTags");
        case Codec::Flac:
            // Audio frames start with a sync code, everything else is a
            // metadata block (Vorbis comment, picture, padding, ...)
            return packet.isEmpty() || static_cast<uchar>(packet.at(0)) != 0xFF;
        case Codec::Speex:
            return index == 1;
        case Codec::Other:
            return false;
        }
        return false;
    }

    QCryptographicHash m_hash;
    Codec m_codec = Codec::Other;
    int m_packetIndex = 0;
};

bool digestOgg(const Reader& reader,
        qint64 begin,
        SectionHash* pHash,
        const std::atomic<bool>* pCancel) {
    constexpr qint64 kPageHeaderSize = 27;
    constexpr uchar kFlagContinued = 0x01;
    constexpr uchar kFlagBeginOfStream = 0x02;
    constexpr uchar kFlagEndOfStream = 0x04;

    std::vector<std::unique_ptr<OggStream>> streams;
    QHash<quint32, OggStream*> activeStreams;

    qint64 pos = begin;
    while (pos + kPageHeaderSize <= reader.size() && reader.matches(pos, "OggS")) {
        if (isCanceled(pCancel)) {
            return false;
        }
        const auto pageHeader = reader.read(pos, kPageHeaderSize);
        if (!pageHeader) {
            return false;
        }
        const auto headerType = static_cast<uchar>(pageHeader->at(5));
        const quint32 serial = fromLittleEndian<quint32>(*pageHeader, 14);
        const auto segmentCount = static_cast<uchar>(pageHeader->at(26));
        const auto lacing = reader.read(pos + kPageHeaderSize, segmentCount);
        if (!lacing) {
            return false;
        }
        qint64 dataSize = 0;
        for (const char lacingValue : *lacing) {
            dataSize += static_cast<uchar>(lacingValue);
        }
        const qint64 dataBegin = pos + kPageHeaderSize + segmentCount;
        const auto data = reader.read(dataBegin, dataSize);
        if (!data) {
            return false;
        }

        OggStream* pStream = activeStreams.value(serial);
        if (!pStream || (headerType & kFlagBeginOfStream)) {
            streams.push_back(std::make_unique<OggStream>());
            pStream = streams.back().get();
            activeStreams.insert(serial, pStream);
        }
        if (!(headerType & kFlagContinued)) {
            pStream->m_inPacket = false;
        } else if (!pStream->m_inPacket) {
            pStream->m_inPacket = true;
            pStream->m_skipPacket = true;
        }
        qsizetype offset = 0;
        for (const char lacingValue : *lacing) {
            const auto segmentSize = static_cast<uchar>(lacingValue);
            if (!pStream->m_inPacket) {
                pStream->m_inPacket = true;
                pStream->m_skipPacket = false;
                pStream->m_packet.clear();
            }
            if (!pStream->m_skipPacket) {
                if (pStream->m_packet.size() + segmentSize > kMaxOggPacketSize) {
                    kLogger.debug() << "Ogg packet too large";
                    return false;
                }
                pStream->m_packet.append(data->constData() + offset, segmentSize);
            }
            offset += segmentSize;
            if (segmentSize < 255) {
                if (!pStream->m_skipPacket) {
                    pStream->addPacket(pStream->m_packet);
                }
                pStream->m_inPacket = false;
                pStream->m_skipPacket = false;
                pStream->m_packet.clear();
            }
        }
        if (headerType & kFlagEndOfStream) {
            activeStreams.remove(serial);
        }
        pos = dataBegin + dataSize;
    }
    if (pos != reader.size() && pos != stripTrailingTags(reader, begin)) {
        return false;
    }
    if (streams.empty()) {
        return false;
    }
    for (const auto& pStream : streams) {
        pHash->addSection("oggs", pStream->result());
    }
    return true;
}

// Raw AAC (ADTS) and AC-3/E-AC-3 have no magic bytes, so a stream is only
// accepted if it starts with a valid frame header that is followed by a second
// one, or by the end of the audio. Otherwise any file with such a suffix, e.g.
// text, would get a digest.
constexpr qint64 kMaxAdtsFrameSize = 8191;
constexpr qint64 kMaxAc3FrameSize = 4096;

std::optional<qint64> adtsFrameSize(QByteArrayView data, qsizetype pos) {
    constexpr qsizetype kHeaderSize = 7;
    if (pos < 0 || pos + kHeaderSize > data.size()) {
        return std::nullopt;
    }
    const auto byte = [data, pos](int i) {
        return static_cast<quint8>(data[pos + i]);
    };
    // 12-bit sync word, layer 0
    if (byte(0) != 0xFF || (byte(1) & 0xF6) != 0xF0) {
        return std::nullopt;
    }
    const int samplingFrequencyIndex = (byte(2) >> 2) & 0x0F;
    if (samplingFrequencyIndex > 12) {
        return std::nullopt;
    }
    const qint64 frameSize = ((byte(3) & 0x03) << 11) | (byte(4) << 3) | (byte(5) >> 5);
    const qint64 headerSize = (byte(1) & 0x01) ? kHeaderSize : kHeaderSize + 2;
    if (frameSize <= headerSize) {
        return std::nullopt;
    }
    return frameSize;
}

std::optional<qint64> ac3FrameSize(QByteArrayView data, qsizetype pos) {
    constexpr qsizetype kHeaderSize = 6;
    if (pos < 0 || pos + kHeaderSize > data.size()) {
        return std::nullopt;
    }
    const auto byte = [data, pos](int i) {
        return static_cast<quint8>(data[pos + i]);
    };
    if (byte(0) != 0x0B || byte(1) != 0x77) {
        return std::nullopt;
    }
    const int bsid = byte(5) >> 3;
    if (bsid <= 10) {
        // AC-3: 16-bit words per frame by bit rate and sample rate (48, 44.1
        // and 32 kHz), ATSC A/52 table 5.18
        constexpr int kFrameWords[19][3] = {{64, 69, 96},
                {80, 87, 120},
                {96, 104, 144},
                {112, 121, 168},
                {128, 139, 192},
                {160, 174, 240},
                {192, 208, 288},
                {224, 243, 336},
                {256, 278, 384},
                {320, 348, 480},
                {384, 417, 576},
                {448, 487, 672},
                {512, 557, 768},
                {640, 696, 960},
                {768, 835, 1152},
                {896, 975, 1344},
                {1024, 1114, 1536},
                {1152, 1253, 1728},
                {1280, 1393, 1920}};
        const int fscod = byte(4) >> 6;
        const int frmsizecod = byte(4) & 0x3F;
        if (fscod == 3 || frmsizecod > 37) {
            return std::nullopt;
        }
        int words = kFrameWords[frmsizecod / 2][fscod];
        if (fscod == 1 && (frmsizecod & 1)) {
            ++words;
        }
        return 2 * qint64{words};
    }
    if (bsid <= 16) {
        // E-AC-3
        const qint64 frmsiz = ((byte(2) & 0x07) << 8) | byte(3);
        return 2 * (frmsiz + 1);
    }
    return std::nullopt;
}

template<typename FrameSize>
bool startsWithFrames(const Reader& reader,
        qint64 begin,
        qint64 end,
        qint64 maxFrameSize,
        FrameSize frameSize) {
    const auto buffer = reader.read(begin, std::min(end - begin, 2 * maxFrameSize));
    if (!buffer) {
        return false;
    }
    const QByteArrayView data(*buffer);
    const auto firstFrameSize = frameSize(data, 0);
    if (!firstFrameSize) {
        return false;
    }
    return begin + *firstFrameSize == end || frameSize(data, *firstFrameSize).has_value();
}

bool hasModSignature(const Reader& reader) {
    const auto tag = reader.read(1080, 4);
    if (!tag) {
        return false;
    }
    const QByteArrayView view(*tag);
    for (const char* known : {"M.K.",
                 "M!K!",
                 "M&K!",
                 "N.T.",
                 "FLT4",
                 "FLT8",
                 "CD81",
                 "OKTA",
                 "OCTA"}) {
        if (view == QByteArrayView(known)) {
            return true;
        }
    }
    const auto isDigit = [](char c) {
        return c >= '0' && c <= '9';
    };
    // "6CHN", "16CH", "32CN"
    return (isDigit(view[0]) && view.sliced(1) == QByteArrayView("CHN")) ||
            (isDigit(view[0]) && isDigit(view[1]) &&
                    (view.sliced(2) == QByteArrayView("CH") ||
                            view.sliced(2) == QByteArrayView("CN")));
}

bool hasModuleSignature(const Reader& reader, const QString& suffix) {
    if (suffix == QLatin1String("mod")) {
        return hasModSignature(reader);
    }
    if (suffix == QLatin1String("xm")) {
        return reader.matches(0, "Extended Module: ");
    }
    if (suffix == QLatin1String("it")) {
        return reader.matches(0, "IMPM");
    }
    if (suffix == QLatin1String("s3m")) {
        return reader.matches(44, "SCRM");
    }
    if (suffix == QLatin1String("stm")) {
        // End-of-text marker and file type "module"
        return reader.matches(28, "\x1A\x02");
    }
    if (suffix == QLatin1String("okt")) {
        return reader.matches(0, "OKTASONG");
    }
    return false;
}

bool hasSuffix(const QString& suffix, std::initializer_list<QLatin1String> suffixes) {
    return std::any_of(suffixes.begin(), suffixes.end(), [&suffix](QLatin1String s) {
        return suffix == s;
    });
}

std::optional<QByteArray> computeAudioDigest(
        const Reader& reader,
        const QString& suffix,
        const std::atomic<bool>* pCancel) {
    SectionHash hash;
    bool ok = false;
    if ((reader.matches(0, "RIFF") || reader.matches(0, "RF64") ||
                reader.matches(0, "BW64")) &&
            reader.matches(8, "WAVE")) {
        ok = digestRiff(reader, &hash, pCancel);
    } else if (reader.matches(0, "FORM") &&
            (reader.matches(8, "AIFF") || reader.matches(8, "AIFC"))) {
        ok = digestAiff(reader, &hash, pCancel);
    } else if (reader.matches(0, "caff")) {
        ok = digestCaf(reader, &hash, pCancel);
    } else if (reader.matches(0, QByteArrayView(kAsfHeaderObjectGuid, kAsfGuidSize))) {
        ok = digestAsf(reader, &hash, pCancel);
    } else if (reader.matches(4, "ftyp") || reader.matches(4, "moov") ||
            reader.matches(4, "mdat") || reader.matches(4, "free") ||
            reader.matches(4, "skip") || reader.matches(4, "wide") ||
            reader.matches(4, "pnot") || reader.matches(4, "uuid") ||
            reader.matches(4, "styp")) {
        ok = digestIsoBmff(reader, &hash, pCancel);
    } else {
        const qint64 begin = skipLeadingId3v2Tags(reader);
        if (reader.matches(begin, "fLaC")) {
            ok = digestFlac(reader, begin, &hash, pCancel);
        } else if (reader.matches(begin, "OggS")) {
            ok = digestOgg(reader, begin, &hash, pCancel);
        } else if (reader.matches(begin, "wvpk") || reader.matches(begin, "MPCK") ||
                reader.matches(begin, "MP+")) {
            const qint64 end = stripTrailingTags(reader, begin);
            ok = end > begin && hash.addSection("audi", reader, begin, end, pCancel);
        } else if (hasSuffix(suffix, {QLatin1String("aac"), QLatin1String("adts")})) {
            const qint64 end = stripTrailingTags(reader, begin);
            ok = (reader.matches(begin, "ADIF") ||
                         startsWithFrames(reader, begin, end, kMaxAdtsFrameSize, adtsFrameSize)) &&
                    hash.addSection("audi", reader, begin, end, pCancel);
        } else if (hasSuffix(suffix, {QLatin1String("ac3")})) {
            const qint64 end = stripTrailingTags(reader, begin);
            ok = startsWithFrames(reader, begin, end, kMaxAc3FrameSize, ac3FrameSize) &&
                    hash.addSection("audi", reader, begin, end, pCancel);
        } else if (hasSuffix(suffix, {QLatin1String("mp3"), QLatin1String("mp2")})) {
            const qint64 end = stripTrailingTags(reader, begin);
            const auto firstFrame = findFirstMpegFrame(reader, begin, end, pCancel);
            ok = firstFrame && hash.addSection("audi", reader, *firstFrame, end, pCancel);
        } else if (hasSuffix(suffix,
                           {QLatin1String("mod"),
                                   QLatin1String("it"),
                                   QLatin1String("s3m"),
                                   QLatin1String("stm"),
                                   QLatin1String("xm"),
                                   QLatin1String("okt")})) {
            ok = hasModuleSignature(reader, suffix) &&
                    hash.addSection("file", reader, 0, reader.size(), pCancel);
        }
    }
    if (!ok || isCanceled(pCancel)) {
        return std::nullopt;
    }
    return hash.result();
}

} // anonymous namespace

std::optional<QByteArray> computeAudioDigest(
        const QString& filePath,
        const std::atomic<bool>* pCancel) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        kLogger.info() << "No audio digest, failed to open"
                       << filePath << file.errorString();
        return std::nullopt;
    }
    QElapsedTimer timer;
    timer.start();
    const Reader reader(&file);
    const QString suffix = QFileInfo(filePath).suffix().toLower();
    auto digest = computeAudioDigest(reader, suffix, pCancel);
    const qint64 elapsedMillis = timer.elapsed();
    // Logged for every file, so that bug reports show what was hashed
    if (digest) {
        kLogger.info().noquote() << "Calculated" << digest->toHex() << "for" << filePath;
    } else if (isCanceled(pCancel)) {
        kLogger.info() << "Canceled audio digest after" << elapsedMillis
                       << "ms for" << filePath;
    } else {
        kLogger.info() << "No audio digest (unsupported or corrupt file) for"
                       << filePath;
    }
    return digest;
}

} // namespace mixxx

// > AI-generated code — end.
