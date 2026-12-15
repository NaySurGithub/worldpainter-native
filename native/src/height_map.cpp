#include "height_map.h"
#include "nbt.h"
#include "upstream_terrain.h"

#include <QDataStream>
#include <QFileInfo>
#include <QImageReader>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <tiffio.h>
#include <zlib.h>

namespace wp {
namespace {

constexpr int TileSize = 128;

bool hasSample(const Cell &cell) {
    return cell.present || cell.hasHiddenHeightSample;
}

qint64 roundedHeight(qint32 raw) {
    return qint64(std::floor(raw / 256.0f + MinY + 0.5));
}

int tileOrigin(int coordinate) {
    return coordinate & ~(TileSize - 1);
}

void pngChunk(QDataStream &stream, const char (&type)[5], QByteArrayView data) {
    auto crc = crc32(0, reinterpret_cast<const Bytef *>(type), 4);
    if (!data.empty()) { crc = crc32(crc, reinterpret_cast<const Bytef *>(data.data()), uInt(data.size())); }
    stream << quint32(data.size());
    stream.writeRawData(type, 4);
    if (!data.empty()) { stream.writeRawData(data.data(), data.size()); }
    stream << quint32(crc);
}

void writePng(QDataStream &stream, int width, int height, int depth, QByteArrayView pixels) {
    stream.writeRawData("\x89PNG\r\n\x1a\n", 8);
    QByteArray header;
    QDataStream(&header, QIODevice::WriteOnly) << quint32(width) << quint32(height)
        << quint8(depth) << quint8(0) << quint8(0) << quint8(0) << quint8(0);
    pngChunk(stream, "IHDR", header);
    const auto compressed = nbt::zip(pixels, false, 4);
    constexpr int chunkSize = 32768;
    for (qsizetype offset = 0; offset < compressed.size(); offset += chunkSize) {
        pngChunk(stream, "IDAT", QByteArrayView(compressed).sliced(offset, std::min<qsizetype>(chunkSize, compressed.size() - offset)));
    }
    pngChunk(stream, "IEND", {});
}

QByteArray tiffLzw(QByteArrayView pixels) {
    constexpr int clear = 256, end = 257;
    int next = 258, width = 9, pendingBits = 0;
    quint32 pending = 0;
    QByteArray output;
    const auto writeCode = [&](int code) {
        pending = (pending << width) | quint32(code);
        pendingBits += width;
        while (pendingBits >= 8) {
            pendingBits -= 8;
            output.append(char(pending >> pendingBits));
        }
        pending &= (1U << pendingBits) - 1;
    };
    std::unordered_map<int, int> dictionary;
    dictionary.reserve(4096);
    writeCode(clear);
    int prefix = quint8(pixels.front());
    for (const char pixel : pixels.sliced(1)) {
        const auto value = quint8(pixel);
        const auto [entry, added] = dictionary.try_emplace((prefix << 8) | value, next);
        if (!added) {
            prefix = entry->second;
            continue;
        }
        writeCode(prefix);
        prefix = value;
        if (++next == (1 << width)) {
            if (width < 12) { ++width; }
            else {
                writeCode(clear);
                width = 9;
                next = 258;
                dictionary.clear();
            }
        }
    }
    writeCode(prefix);
    writeCode(end);
    if (pendingBits) { writeCode(0); }
    return output;
}

void writeTiff(QDataStream &stream, int width, int height, int depth, QByteArrayView pixels) {
    // Match the big-endian single-strip layout from the TIFF writer in WorldPainter 2.27.1.
    constexpr char writer[] = "TwelveMonkeys ImageIO TIFF writer 3.8.2";
    const bool compressed = depth == 32;
    const auto data = compressed ? tiffLzw(pixels) : pixels.toByteArray();
    const quint16 tags = compressed ? 12 : 11;
    const quint32 writerOffset = compressed ? 8 + data.size() + 4 : 8;
    const quint32 directoryOffset = writerOffset + sizeof(writer);
    const quint32 stripOffset = compressed ? 8 : directoryOffset + 2 + tags * 12 + 4;

    stream.writeRawData("MM", 2);
    stream << quint16(42) << directoryOffset;
    if (compressed) {
        stream.writeRawData(data.constData(), data.size());
        stream << directoryOffset;
    }
    stream.writeRawData(writer, sizeof(writer));
    stream << tags;
    const auto tag = [&](quint16 id, quint16 type, quint32 count, quint32 value) {
        stream << id << type << count << value;
    };
    const auto shortTag = [&](quint16 id, quint16 value) { tag(id, 3, 1, quint32(value) << 16); };
    shortTag(256, width);
    shortTag(257, height);
    shortTag(258, depth);
    shortTag(259, compressed ? 5 : 1);
    shortTag(262, 1);
    tag(273, 4, 1, stripOffset);
    shortTag(274, 1);
    shortTag(277, 1);
    shortTag(278, height);
    tag(279, 4, 1, data.size());
    tag(305, 2, sizeof(writer), writerOffset);
    if (compressed) { shortTag(317, 2); }
    stream << quint32(0);
    if (!compressed) { stream.writeRawData(data.constData(), data.size()); }
}

bool isTiff(const QString &path) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == "tif" || suffix == "tiff";
}

using TiffHandle = std::unique_ptr<TIFF, decltype(&TIFFClose)>;

TiffHandle openTiff(const QString &path) {
    const std::unique_ptr<TIFFOpenOptions, decltype(&TIFFOpenOptionsFree)> options(TIFFOpenOptionsAlloc(), TIFFOpenOptionsFree);
    if (!options) { throw std::runtime_error("Could not allocate TIFF reader options."); }
    TIFFOpenOptionsSetMaxSingleMemAlloc(options.get(), 128 * 1024 * 1024);
#ifdef Q_OS_WIN
    auto *file = TIFFOpenWExt(path.toStdWString().c_str(), "r", options.get());
#else
    auto *file = TIFFOpenExt(QFile::encodeName(path).constData(), "r", options.get());
#endif
    if (!file) { throw std::runtime_error("Could not open the TIFF height map."); }
    return TiffHandle(file, TIFFClose);
}

struct TiffSamples {
    uint16_t bits = 1;
    uint16_t format = SAMPLEFORMAT_UINT;
    uint16_t channels = 1;
    uint16_t planar = PLANARCONFIG_CONTIG;

    explicit TiffSamples(TIFF *file) {
        TIFFGetFieldDefaulted(file, TIFFTAG_BITSPERSAMPLE, &bits);
        TIFFGetFieldDefaulted(file, TIFFTAG_SAMPLEFORMAT, &format);
        TIFFGetFieldDefaulted(file, TIFFTAG_SAMPLESPERPIXEL, &channels);
        TIFFGetFieldDefaulted(file, TIFFTAG_PLANARCONFIG, &planar);
    }

    template <class T> static T value(const char *pixel) {
        T sample;
        std::memcpy(&sample, pixel, sizeof(T));
        return sample;
    }

    double read(const char *pixel) const {
        if (format == SAMPLEFORMAT_IEEEFP) { return bits == 32 ? value<float>(pixel) : value<double>(pixel); }
        if (bits == 8) { return quint8(*pixel); }
        if (bits == 16) { return format == SAMPLEFORMAT_INT ? int(value<qint16>(pixel)) : int(value<quint16>(pixel)); }
        return value<quint32>(pixel);
    }
};

struct Raster {
    QSize size;
    std::vector<double> samples;

    explicit Raster(QSize extent) : size(extent) {
        if (size.isEmpty() || size.width() > MaxExtent || size.height() > MaxExtent) {
            throw std::runtime_error("Height maps must have between 1 and 4096 pixels per side.");
        }
        samples.resize(std::size_t(size.width()) * size.height());
    }
};

Raster readTiff(const QString &path) {
    const auto file = openTiff(path);
    uint32_t width = 0, height = 0;
    TIFFGetField(file.get(), TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(file.get(), TIFFTAG_IMAGELENGTH, &height);
    Raster result{QSize(int(width), int(height))};
    const TiffSamples type(file.get());
    if (type.format == SAMPLEFORMAT_IEEEFP ? (type.bits != 32 && type.bits != 64)
                                          : (type.bits != 8 && type.bits != 16 && type.bits != 32)) {
        throw std::runtime_error("The TIFF height map needs 8-, 16-, or 32-bit integer samples, or 32- or 64-bit floating-point samples.");
    }
    const int stride = type.bits / 8 * (type.planar == PLANARCONFIG_CONTIG ? type.channels : 1);
    if (stride <= 0) { throw std::runtime_error("Invalid TIFF height-map sample size."); }
    const auto copy = [&](const char *bytes, uint32_t x, uint32_t y, uint32_t count) {
        auto *sample = result.samples.data() + std::size_t(y) * width + x;
        for (uint32_t i = 0; i < count; ++i) { sample[i] = type.read(bytes + qsizetype(i) * stride); }
    };
    if (TIFFIsTiled(file.get())) {
        uint32_t tileWidth = 0, tileHeight = 0;
        TIFFGetField(file.get(), TIFFTAG_TILEWIDTH, &tileWidth);
        TIFFGetField(file.get(), TIFFTAG_TILELENGTH, &tileHeight);
        const auto rowSize = TIFFTileRowSize(file.get()), tileSize = TIFFTileSize(file.get());
        if (!tileWidth || !tileHeight || rowSize < qint64(tileWidth) * stride || tileSize > 128 * 1024 * 1024 ||
            tileSize / rowSize < tileHeight) { throw std::runtime_error("Invalid TIFF height-map tile size."); }
        QByteArray tile(tileSize, Qt::Uninitialized);
        for (uint32_t y = 0; y < height; y += tileHeight) {
            for (uint32_t x = 0; x < width; x += tileWidth) {
                if (TIFFReadTile(file.get(), tile.data(), x, y, 0, 0) != tileSize) {
                    throw std::runtime_error("A TIFF height-map tile could not be decoded.");
                }
                for (uint32_t row = 0; row < std::min(tileHeight, height - y); ++row) {
                    copy(tile.constData() + qsizetype(row) * rowSize, x, y + row, std::min(tileWidth, width - x));
                }
            }
        }
    } else {
        const auto rowSize = TIFFScanlineSize(file.get());
        if (rowSize < qint64(width) * stride || rowSize > 128 * 1024 * 1024) { throw std::runtime_error("Invalid TIFF height-map row size."); }
        QByteArray row(rowSize, Qt::Uninitialized);
        for (uint32_t y = 0; y < height; ++y) {
            if (TIFFReadScanline(file.get(), row.data(), y, 0) != 1) { throw std::runtime_error("A TIFF height-map row could not be decoded."); }
            copy(row.constData(), 0, y, width);
        }
    }
    return result;
}

Raster readBitmap(const QString &path) {
    QImageReader reader(path);
    Raster result(reader.size());
    auto image = reader.read();
    if (image.isNull()) { throw std::runtime_error(reader.errorString().toStdString()); }
    if (image.size() != result.size) { throw std::runtime_error("The height-map dimensions changed while decoding."); }
    for (int z = 0; z < image.height(); ++z) {
        const auto *pixels = image.constScanLine(z);
        auto *values = result.samples.data() + std::size_t(z) * image.width();
        for (int x = 0; x < image.width(); ++x) {
            switch (image.format()) {
                case QImage::Format_Grayscale16: values[x] = reinterpret_cast<const quint16 *>(pixels)[x]; break;
                case QImage::Format_Grayscale8:
                case QImage::Format_Indexed8: values[x] = pixels[x]; break;
                case QImage::Format_Mono:
                case QImage::Format_MonoLSB: values[x] = image.pixelIndex(x, z); break;
                default: values[x] = image.depth() > 32 ? image.pixelColor(x, z).rgba64().red() : qRed(image.pixel(x, z)); break;
            }
        }
    }
    return result;
}

} // namespace

double heightMapWhiteSample(const QString &path) {
    if (isTiff(path)) {
        const TiffSamples type(openTiff(path).get());
        if (type.format == SAMPLEFORMAT_IEEEFP) { return 1.0; }
        return std::ldexp(1.0, std::min<int>(32, type.bits)) - 1;
    }
    const auto format = QImageReader(path).imageFormat();
    if (format == QImage::Format_Mono || format == QImage::Format_MonoLSB) { return 1; }
    if (format == QImage::Format_Grayscale16 || format == QImage::Format_RGBX64 || format == QImage::Format_RGBA64) { return 65535; }
    return 255;
}

World readWorldPainterHeightMap(const QString &path, QString name, const HeightMapImportSettings &settings) {
    const auto raster = isTiff(path) ? readTiff(path) : readBitmap(path);
    return generateFromHeightSamples(std::move(name), raster.size, raster.samples, settings);
}

int heightMapBitDepth(const World &world, HeightMapSamples samples) {
    qint32 peak = std::numeric_limits<qint32>::min();
    for (const auto &cell : world.cells) {
        if (hasSample(cell)) { peak = std::max(peak, cell.rawHeight()); }
    }
    const auto maxOffset = roundedHeight(peak) - world.heightMapBase;
    // The reference chooses its image depth from the maximum rounded elevation.
    const auto range = samples == HeightMapSamples::FixedPoint ? (maxOffset + 1) * 256 - 1 : maxOffset;
    return range <= 256 ? 8 : range <= 65536 ? 16 : 32;
}

void writeWorldPainterHeightMap(const World &world, const QString &path, HeightMapSamples samples) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    const bool png = suffix == "png";
    if (!png && suffix != "tif" && suffix != "tiff") { throw std::runtime_error("Choose PNG or TIFF for the height map."); }
    if (world.bounds.isEmpty() || world.cells.size() != qsizetype(world.bounds.width()) * world.bounds.height()) {
        throw std::runtime_error("The workspace has no height-map data.");
    }
    const int depth = heightMapBitDepth(world, samples);
    if (png && depth == 32) { throw std::runtime_error("This height range needs a 32-bit TIFF."); }

    const int left = tileOrigin(world.bounds.left()), top = tileOrigin(world.bounds.top());
    const int width = tileOrigin(world.bounds.right()) + TileSize - left;
    const int height = tileOrigin(world.bounds.bottom()) + TileSize - top;
    const int sampleBytes = depth / 8, stride = width * sampleBytes + int(png);
    QByteArray pixels(qsizetype(height) * stride, '\0');
    const auto offset = (qint64(MinY) - world.heightMapBase) * 256;
    for (int row = 0; row < height; ++row) {
        quint32 previous = 0;
        auto *pixel = pixels.data() + qsizetype(row) * stride + int(png);
        for (int col = 0; col < width; ++col, pixel += sampleBytes) {
            const QPoint point(left + col, top + row);
            const Cell *cell = world.bounds.contains(point) ? &world.at(point) : nullptr;
            quint32 value = 0;
            if (cell && hasSample(*cell)) {
                const auto raw = cell->rawHeight();
                value = samples == HeightMapSamples::FixedPoint ? quint32(raw + offset)
                                                               : quint32(roundedHeight(raw) - world.heightMapBase);
            }
            if (depth == 8) { *pixel = char(value); }
            else if (depth == 16) { qToBigEndian<quint16>(value, pixel); }
            else {
                qToBigEndian<quint32>(value - previous, pixel);
                previous = value;
            }
        }
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) { throw std::runtime_error(file.errorString().toStdString()); }
    QDataStream stream(&file);
    if (png) { writePng(stream, width, height, depth, pixels); }
    else { writeTiff(stream, width, height, depth, pixels); }
    if (stream.status() != QDataStream::Ok || !file.commit()) { throw std::runtime_error(file.errorString().toStdString()); }
}

} // namespace wp
