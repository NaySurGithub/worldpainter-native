// Storage of WorldPainter's Custom Cave/Tunnel layers (TunnelLayer) in native projects.
#include "custom_objects.h"
#include "custom_terrain.h"
#include "terrain.h"

#include <QDataStream>
#include <QIODevice>
#include <stdexcept>

namespace wp {

namespace {

constexpr quint16 TunnelStorageVersion = 2;

void require(bool condition, const char *message) {
    if (!condition) { throw std::runtime_error(message); }
}

void writeBytes(QDataStream &stream, const QByteArray &bytes) {
    require(bytes.size() <= 64 * 1024 * 1024, "Custom Cave/Tunnel layer data exceeds the supported size.");
    stream << quint32(bytes.size());
    stream.writeRawData(bytes.constData(), int(bytes.size()));
}

QByteArray readBytes(QDataStream &stream) {
    quint32 length;
    stream >> length;
    require(stream.status() == QDataStream::Ok && length <= 64 * 1024 * 1024, "Invalid Custom Cave/Tunnel layer data.");
    QByteArray bytes(qsizetype(length), Qt::Uninitialized);
    require(stream.readRawData(bytes.data(), int(length)) == int(length), "Incomplete Custom Cave/Tunnel layer data.");
    return bytes;
}

void writeMaterial(QDataStream &stream, const std::optional<CustomTerrain> &material) {
    writeBytes(stream, material ? encodeCustomTerrain({{Terrain::CustomFirst, *material}}) : QByteArray());
}

std::optional<CustomTerrain> readMaterial(QDataStream &stream) {
    const auto bytes = readBytes(stream);
    if (bytes.isEmpty()) { return std::nullopt; }
    const auto decoded = decodeCustomTerrain(bytes);
    require(decoded.size() == 1, "Invalid Custom Cave/Tunnel material.");
    return decoded.first();
}

void writeNoise(QDataStream &stream, const std::optional<TunnelLayer::Noise> &noise) {
    stream << quint8(noise.has_value());
    if (noise) { stream << qint32(noise->range) << qint32(noise->roughness) << noise->scale << qint64(noise->seed); }
}

std::optional<TunnelLayer::Noise> readNoise(QDataStream &stream) {
    quint8 present;
    stream >> present;
    if (!present) { return std::nullopt; }
    qint32 range, roughness;
    float scale;
    qint64 seed;
    stream >> range >> roughness >> scale >> seed;
    return TunnelLayer::Noise{range, roughness, scale, seed};
}

void writeOptional(QDataStream &stream, const std::optional<int> &value) {
    stream << quint8(value.has_value()) << qint32(value.value_or(0));
}

std::optional<int> readOptional(QDataStream &stream) {
    quint8 present;
    qint32 value;
    stream >> present >> value;
    return present ? std::optional(int(value)) : std::nullopt;
}

void writePlants(QDataStream &stream, const PlantLayer &layer) {
    for (const auto *text : {&layer.name, &layer.description, &layer.palette}) { writeBytes(stream, text->toUtf8()); }
    const quint8 flags = quint8(layer.hidden) | (quint8(layer.exportLayer) << 1) | (quint8(layer.discrete) << 2) |
        (quint8(layer.generateFarmland) << 3) | (quint8(layer.onlyOnValidBlocks) << 4) | (quint8(layer.palette.isNull()) << 5);
    writeOptional(stream, layer.exportIndex);
    writeOptional(stream, layer.paletteIndex);
    stream << quint32(layer.color) << layer.opacity << qint32(layer.biome) << flags << quint32(layer.plants.size());
    for (const auto &plant : layer.plants) {
        stream << quint8(plant.has_value());
        if (plant) { stream << qint32(plant->occurrence) << qint32(plant->growthFrom) << qint32(plant->growthTo); }
    }
    writeBytes(stream, layer.icon);
    writeBytes(stream, layer.pattern);
}

PlantLayer readPlants(QDataStream &stream) {
    PlantLayer layer;
    layer.name = QString::fromUtf8(readBytes(stream));
    layer.description = QString::fromUtf8(readBytes(stream));
    layer.palette = QString::fromUtf8(readBytes(stream));
    layer.exportIndex = readOptional(stream);
    layer.paletteIndex = readOptional(stream);
    quint32 color, count;
    qint32 biome;
    quint8 flags;
    stream >> color >> layer.opacity >> biome >> flags >> count;
    require(stream.status() == QDataStream::Ok && count <= 1024, "Invalid Plants layer in a Custom Cave/Tunnel layer.");
    layer.color = color;
    layer.biome = biome;
    layer.hidden = flags & 1;
    layer.exportLayer = flags & 2;
    layer.discrete = flags & 4;
    layer.generateFarmland = flags & 8;
    layer.onlyOnValidBlocks = flags & 16;
    if (flags & 32) { layer.palette = QString(); }
    for (quint32 i = 0; i < count; ++i) {
        quint8 present;
        stream >> present;
        if (!present) { layer.plants.push_back(std::nullopt); continue; }
        qint32 occurrence, from, to;
        stream >> occurrence >> from >> to;
        layer.plants.push_back(PlantSetting{occurrence, from, to});
    }
    layer.icon = readBytes(stream);
    layer.pattern = readBytes(stream);
    return layer;
}

void writeCover(QDataStream &stream, const GroundCoverSettings &cover) {
    for (const auto *text : {&cover.name, &cover.palette, &cover.description}) { writeBytes(stream, text->toUtf8()); }
    writeMaterial(stream, cover.material);
    writeOptional(stream, cover.exportIndex);
    writeOptional(stream, cover.paletteIndex);
    const quint8 flags = quint8(cover.hidden) | (quint8(cover.exportLayer) << 1) | (quint8(cover.smooth) << 2) |
        (quint8(cover.discrete) << 3) | (quint8(cover.palette.isNull()) << 4) | (quint8(cover.description.isNull()) << 5);
    stream << qint32(cover.priority) << quint32(cover.color) << cover.opacity << flags << qint32(cover.thickness) << qint32(cover.edgeWidth)
           << quint8(cover.edge) << quint8(cover.anchor) << qint32(cover.biome);
    writeNoise(stream, cover.variation);
    writeBytes(stream, cover.icon);
    writeBytes(stream, cover.pattern);
}

GroundCoverSettings readCover(QDataStream &stream) {
    GroundCoverSettings cover;
    cover.name = QString::fromUtf8(readBytes(stream));
    cover.palette = QString::fromUtf8(readBytes(stream));
    cover.description = QString::fromUtf8(readBytes(stream));
    const auto material = readMaterial(stream);
    require(material.has_value(), "A Ground Cover floor layer has no material.");
    cover.material = *material;
    cover.exportIndex = readOptional(stream);
    cover.paletteIndex = readOptional(stream);
    qint32 priority, thickness, edgeWidth, biome;
    quint32 color;
    quint8 flags, edge, anchor;
    stream >> priority >> color >> cover.opacity >> flags >> thickness >> edgeWidth >> edge >> anchor >> biome;
    require(stream.status() == QDataStream::Ok && edge <= 3 && anchor <= 2, "Invalid Ground Cover floor layer.");
    cover.priority = priority;
    cover.color = color;
    cover.hidden = flags & 1;
    cover.exportLayer = flags & 2;
    cover.smooth = flags & 4;
    cover.discrete = flags & 8;
    if (flags & 16) { cover.palette = QString(); }
    if (flags & 32) { cover.description = QString(); }
    cover.thickness = thickness;
    cover.edgeWidth = edgeWidth;
    cover.edge = GroundCoverSettings::Edge(edge);
    cover.anchor = GroundCoverSettings::Anchor(anchor);
    cover.biome = biome;
    cover.variation = readNoise(stream);
    cover.icon = readBytes(stream);
    cover.pattern = readBytes(stream);
    return cover;
}

void writeSettings(QDataStream &stream, const TunnelLayer::LayerSettings &entry) {
    writeBytes(stream, entry.id.toUtf8());
    stream << qint32(entry.intensity) << qint32(entry.minLevel) << qint32(entry.maxLevel) << quint8(entry.invert);
    writeNoise(stream, entry.variation);
    stream << quint8(entry.plants.has_value());
    if (entry.plants) { writePlants(stream, *entry.plants); }
    stream << quint8(entry.groundCover.has_value());
    if (entry.groundCover) { writeCover(stream, *entry.groundCover); }
    stream << quint8(entry.objects.has_value());
    if (entry.objects) { writeBytes(stream, encodeObjectLayers({{entry.id, *entry.objects}})); }
}

TunnelLayer::LayerSettings readSettings(QDataStream &stream, quint16 version) {
    TunnelLayer::LayerSettings entry;
    entry.id = QString::fromUtf8(readBytes(stream));
    qint32 intensity, minimum, maximum;
    quint8 invert, plants;
    stream >> intensity >> minimum >> maximum >> invert;
    entry.intensity = intensity;
    entry.minLevel = minimum;
    entry.maxLevel = maximum;
    entry.invert = invert;
    entry.variation = readNoise(stream);
    stream >> plants;
    if (plants) { entry.plants = readPlants(stream); }
    quint8 cover;
    stream >> cover;
    if (cover) { entry.groundCover = readCover(stream); }
    if (version >= 2) {
        quint8 objects;
        stream >> objects;
        if (objects) {
            const auto decoded = decodeObjectLayers(readBytes(stream), 0);
            require(decoded.size() == 1, "Invalid Custom Objects layer on a Custom Cave/Tunnel floor.");
            entry.objects = decoded.first();
        }
    }
    return entry;
}

} // namespace

QByteArray encodeTunnelLayers(const QMap<QString, TunnelLayer> &layers) {
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_5);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    stream << TunnelStorageVersion << quint32(layers.size());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        const auto &layer = it.value();
        for (const auto *text : {&it.key(), &layer.name, &layer.description, &layer.palette}) { writeBytes(stream, text->toUtf8()); }
        const quint16 flags = quint16(layer.hidden) | (quint16(layer.exportLayer) << 1) | (quint16(layer.discrete) << 2) |
            (quint16(layer.palette.isNull()) << 3) | (quint16(layer.floating) << 4) | (quint16(layer.stalactites) << 5) |
            (quint16(layer.stalagmites) << 6) | (quint16(layer.floodWithLava) << 7) | (quint16(layer.removeWater) << 8) |
            (quint16(layer.applyBiomesAboveGround) << 9) | (quint16(layer.applyBiomesBelowGround) << 10);
        writeOptional(stream, layer.exportIndex);
        writeOptional(stream, layer.paletteIndex);
        stream << quint32(layer.color) << layer.opacity << qint32(layer.biome) << flags << quint8(layer.roofMode) << quint8(layer.floorMode)
               << qint32(layer.roofLevel) << qint32(layer.floorLevel) << qint32(layer.floorWallDepth) << qint32(layer.roofWallDepth)
               << qint32(layer.roofMin) << qint32(layer.roofMax) << qint32(layer.floorMin) << qint32(layer.floorMax)
               << qint32(layer.floodLevel) << quint8(layer.fill) << qint32(layer.fillLightLevel) << quint8(layer.bottomEdge)
               << qint32(layer.biomeHeightAboveGround);
        for (const auto *list : {&layer.floorLayers, &layer.roofLayers}) {
            stream << quint32(list->size());
            for (const auto &entry : *list) { writeSettings(stream, entry); }
        }
        writeOptional(stream, layer.tunnelBiome);
        writeOptional(stream, layer.floorDimensionId);
        for (const auto *material : {&layer.floorMaterial, &layer.wallMaterial, &layer.roofMaterial, &layer.fillMaterial}) {
            writeMaterial(stream, *material);
        }
        for (const auto *noise : {&layer.floorNoise, &layer.roofNoise, &layer.wallNoise}) { writeNoise(stream, *noise); }
        writeBytes(stream, layer.icon);
        writeBytes(stream, layer.pattern);
        writeBytes(stream, layer.java);
        writeBytes(stream, layer.painted.isEmpty() ? QByteArray() : QByteArray(layer.painted.bits(), (layer.painted.size() + 7) / 8));
    }
    return bytes;
}

QMap<QString, TunnelLayer> decodeTunnelLayers(const QByteArray &bytes, qsizetype cells) {
    QDataStream stream(bytes);
    stream.setVersion(QDataStream::Qt_6_5);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint16 version;
    quint32 count;
    stream >> version >> count;
    require(stream.status() == QDataStream::Ok && version >= 1 && version <= TunnelStorageVersion && count <= 1024, "Unsupported Custom Cave/Tunnel layer data.");
    QMap<QString, TunnelLayer> layers;
    for (quint32 i = 0; i < count; ++i) {
        TunnelLayer layer;
        const auto id = QString::fromUtf8(readBytes(stream));
        layer.name = QString::fromUtf8(readBytes(stream));
        layer.description = QString::fromUtf8(readBytes(stream));
        layer.palette = QString::fromUtf8(readBytes(stream));
        layer.exportIndex = readOptional(stream);
        layer.paletteIndex = readOptional(stream);
        quint32 color;
        qint32 biome, roofLevel, floorLevel, floorWall, roofWall, roofMin, roofMax, floorMin, floorMax, flood, light, biomeHeight;
        quint16 flags;
        quint8 roofMode, floorMode, fill, edge;
        stream >> color >> layer.opacity >> biome >> flags >> roofMode >> floorMode >> roofLevel >> floorLevel >> floorWall >> roofWall
               >> roofMin >> roofMax >> floorMin >> floorMax >> flood >> fill >> light >> edge >> biomeHeight;
        require(stream.status() == QDataStream::Ok && roofMode <= 4 && floorMode <= 4 && fill <= 3 && edge <= 3, "Invalid Custom Cave/Tunnel layer settings.");
        if (flags & 8) { layer.palette = QString(); }
        layer.color = color;
        layer.biome = biome;
        layer.hidden = flags & 1;
        layer.exportLayer = flags & 2;
        layer.discrete = flags & 4;
        layer.floating = flags & 16;
        layer.stalactites = flags & 32;
        layer.stalagmites = flags & 64;
        layer.floodWithLava = flags & 128;
        layer.removeWater = flags & 256;
        layer.applyBiomesAboveGround = flags & 512;
        layer.applyBiomesBelowGround = flags & 1024;
        layer.roofMode = TunnelLayer::Mode(roofMode);
        layer.floorMode = TunnelLayer::Mode(floorMode);
        layer.roofLevel = roofLevel;
        layer.floorLevel = floorLevel;
        layer.floorWallDepth = floorWall;
        layer.roofWallDepth = roofWall;
        layer.roofMin = roofMin;
        layer.roofMax = roofMax;
        layer.floorMin = floorMin;
        layer.floorMax = floorMax;
        layer.floodLevel = flood;
        layer.fill = TunnelLayer::Fill(fill);
        layer.fillLightLevel = light;
        layer.bottomEdge = TunnelLayer::Edge(edge);
        layer.biomeHeightAboveGround = biomeHeight;
        for (auto *list : {&layer.floorLayers, &layer.roofLayers}) {
            quint32 entries;
            stream >> entries;
            require(stream.status() == QDataStream::Ok && entries <= 1024, "Invalid Custom Cave/Tunnel floor or roof layers.");
            for (quint32 j = 0; j < entries; ++j) { list->push_back(readSettings(stream, version)); }
        }
        layer.tunnelBiome = readOptional(stream);
        layer.floorDimensionId = readOptional(stream);
        for (auto *material : {&layer.floorMaterial, &layer.wallMaterial, &layer.roofMaterial, &layer.fillMaterial}) {
            *material = readMaterial(stream);
        }
        for (auto *noise : {&layer.floorNoise, &layer.roofNoise, &layer.wallNoise}) { *noise = readNoise(stream); }
        layer.icon = readBytes(stream);
        layer.pattern = readBytes(stream);
        layer.java = readBytes(stream);
        const auto paint = readBytes(stream);
        if (!paint.isEmpty()) {
            require(paint.size() == (cells + 7) / 8, "Invalid Custom Cave/Tunnel layer paint.");
            layer.painted = QBitArray::fromBits(paint.constData(), cells);
        }
        require(stream.status() == QDataStream::Ok && !id.isEmpty() && !layers.contains(id) && validTunnelLayer(layer),
                "Invalid Custom Cave/Tunnel layer.");
        layers.insert(id, std::move(layer));
    }
    return layers;
}

} // namespace wp
