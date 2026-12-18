#include "java_project.h"
#include <QUuid>
#include <climits>
#include "custom_terrain.h"
#include "custom_objects.h"
#include "java_serialization.h"
#include "nbt.h"
#include "perlin_noise.h"
#include "upstream_terrain.h"

#include <QDateTime>
#include <QFile>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <numeric>
#include <stdexcept>

static void initJavaProjectResource() {
    Q_INIT_RESOURCE(java_project);
}

namespace wp {
namespace {
using java::Object;
using Entries = std::vector<std::pair<const Object *, const Object *>>;
constexpr int TileSize = 128;
constexpr int TileArea = TileSize * TileSize;
constexpr auto GroundCoverClass = "org.pepsoft.worldpainter.layers.groundcover.GroundCoverLayer";
constexpr auto UndergroundPocketsClass = "org.pepsoft.worldpainter.layers.pockets.UndergroundPocketsLayer";
constexpr auto CombinedLayerClass = "org.pepsoft.worldpainter.layers.CombinedLayer";
constexpr auto PlantLayerClass = "org.pepsoft.worldpainter.layers.plants.PlantLayer";
constexpr auto AnnotationLayerClass = "org.pepsoft.worldpainter.layers.CustomAnnotationLayer";
constexpr auto ObjectLayerClass = "org.pepsoft.worldpainter.layers.Bo2Layer";
constexpr auto TunnelLayerClass = "org.pepsoft.worldpainter.layers.tunnel.TunnelLayer";

const Object &field(const Object &object, const QString &name) {
    if (const auto *value = object.get(name)) { return *value; }
    throw std::runtime_error(QStringLiteral("Missing %1 in the Java project schema.").arg(name).toStdString());
}

bool isCustomLayer(const Object *layer, QStringView id, bool bitLayer) {
    if (!layer || !(bitLayer ? layer->is(GroundCoverClass) || layer->is(PlantLayerClass) || layer->is(AnnotationLayerClass) || layer->is(TunnelLayerClass) : layer->is(UndergroundPocketsClass) || layer->is(CombinedLayerClass) || layer->is(ObjectLayerClass))) {
        return false;
    }
    const auto *identity = layer->get("id");
    if (!identity) { identity = layer->get("name"); }
    return identity && identity->text == id;
}

QString combinedBuiltinClass(const QString &id) {
    if (id == "org.pepsoft.Annotations") { return "Annotations"; }
    if (id == "Read Only") { return "ReadOnly"; }
    if (id == "Lava") { return "FloodWithLava"; }
    if (id == "Deciduous") { return "DeciduousForest"; }
    if (id == "Pine") { return "PineForest"; }
    if (id == "Swamp") { return "SwampLand"; }
    return id;
}

const Object &namedEntry(const Object &map, const QString &name) {
    for (std::size_t i = 0; i + 1 < map.children.size(); i += 2) {
        if (map.children[i] && map.children[i]->text == name && map.children[i + 1]) { return *map.children[i + 1]; }
    }
    throw std::runtime_error(QStringLiteral("Missing %1 in the Java project schema map.").arg(name).toStdString());
}

quint32 javaHash(QStringView value) {
    quint32 hash = 0;
    for (const auto letter : value) { hash = hash * 31 + letter.unicode(); }
    return hash;
}

std::optional<quint32> keyHash(const Object &object) {
    if (object.kind == Object::Kind::String) { return javaHash(object.text); }
    if (const auto *id = object.get("id"); id && id->kind == Object::Kind::String) { return javaHash(id->text); }
    if (object.is("javax.vecmath.Point3i")) {
        // Tuple3i.hashCode
        qint64 bits = 1;
        for (const char *axis : {"x", "y", "z"}) { bits = 31 * bits + qint64(qint32(object.number(axis))); }
        return quint32(quint64(bits) ^ (quint64(bits) >> 32));
    }
    if (object.is("java.awt.Point")) {
        const auto x = std::bit_cast<quint64>(double(object.number("x")));
        const auto z = std::bit_cast<quint64>(double(object.number("y")));
        const auto bits = x ^ (31 * z);
        return quint32(bits ^ (bits >> 32));
    }
    return std::nullopt;
}

void setHashMap(Object &value, Entries entries) {
    const auto count = quint32(entries.size());
    quint32 capacity = std::max(16u, std::bit_ceil((count * 4 + 2) / 3));
    if (!value.annotations.empty() && value.annotations.front().block.size() == 8) {
        capacity = std::max(capacity, qFromBigEndian<quint32>(value.annotations.front().block.constData()));
    }
    if (count) { value.scalars["threshold"] = capacity * 3 / 4; }
    const auto hash = [](const Object *key) -> std::optional<quint32> { return key ? keyHash(*key) : std::optional<quint32>(0); };
    if (std::all_of(entries.begin(), entries.end(), [&](const auto &entry) { return hash(entry.first).has_value(); })) {
        const auto bucket = [capacity, &hash](const Object *key) {
            const auto code = hash(key).value();
            return (code ^ (code >> 16)) & (capacity - 1);
        };
        std::stable_sort(entries.begin(), entries.end(), [&](const auto &left, const auto &right) {
            return bucket(left.first) < bucket(right.first);
        });
    }
    QByteArray header(8, Qt::Uninitialized);
    qToBigEndian(capacity, header.data());
    qToBigEndian(count, header.data() + 4);
    value.annotations = {{.block = std::move(header)}};
    value.children.clear();
    for (const auto &[key, item] : entries) {
        value.annotations.push_back({.object = key});
        value.annotations.push_back({.object = item});
        value.children.push_back(key);
        value.children.push_back(item);
    }
}

void setArrayList(Object &value, const std::vector<const Object *> &items) {
    value.scalars["size"] = items.size();
    QByteArray header(4, Qt::Uninitialized);
    qToBigEndian<quint32>(items.size(), header.data());
    value.annotations = {{.block = std::move(header)}};
    value.children = items;
    for (const auto *item : items) { value.annotations.push_back({.object = item}); }
}

QByteArray projectSchema() {
    static const auto schema = [] {
        initJavaProjectResource();
        QFile file(":/worldpainter/java-project-schema.gz");
        if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error("The Java project schema is unavailable."); }
        return nbt::unzip(file.readAll(), 4 * 1024 * 1024);
    }();
    return schema;
}

struct TileMask {
    explicit TileMask(int bitCount) : words(bitCount / 64) {}
    void set(int bit) { words[bit / 64] |= 1ULL << (bit % 64); used = true; }
    QByteArray bytes() const {
        QByteArray result(words.size() * 8, Qt::Uninitialized);
        for (std::size_t i = 0; i < words.size(); ++i) { qToBigEndian(words[i], result.data() + i * 8); }
        return result;
    }
    std::vector<quint64> words;
    bool used = false;
};

QByteArray objectNibbles(const World &world, const CustomObjectLayer &layer, QPoint origin) {
    if (layer.painted.isEmpty()) { return {}; }
    QByteArray bytes;
    for (int i = 0; i < TileArea; ++i) {
        const auto value = world.objectIntensity(layer, origin + QPoint(i % TileSize, i / TileSize));
        if (!value) { continue; }
        if (bytes.isEmpty()) { bytes = QByteArray(TileArea / 2, 0); }
        bytes[i / 2] = char(quint8(bytes.at(i / 2)) | (value << (i % 2 * 4)));
    }
    return bytes;
}

QByteArray pocketsNibbles(const World &world, const UndergroundPockets &pockets, QPoint origin) {
    if (pockets.painted.isEmpty()) { return {}; }
    QByteArray bytes;
    for (int i = 0; i < TileArea; ++i) {
        const auto value = world.pocketIntensity(pockets, origin + QPoint(i % TileSize, i / TileSize));
        if (!value) { continue; }
        if (bytes.isEmpty()) { bytes = QByteArray(TileArea / 2, 0); }
        bytes[i / 2] = char(quint8(bytes.at(i / 2)) | (value << (i % 2 * 4)));
    }
    return bytes;
}

class ProjectEditor;

class ProjectWriter {
public:
    ProjectWriter(QByteArray schema, qint64 time) : schema_(java::read(std::move(schema))), time_(time) {
        if (schema_.roots.size() != 3 || !schema_.roots[0] || !schema_.roots[1] || !schema_.roots[2]) {
            throw std::runtime_error("Invalid Java project schema.");
        }
        metadata_ = schema_.roots[0];
        world_ = schema_.roots[1];
        types_ = schema_.roots[2];
        dimension_ = field(*world_, "dimensionsByAnchor").children.at(1);
        tallTile_ = field(*dimension_, "tiles").children.at(1);
    }

    QByteArray writeTerrainPreset(const CustomTerrain &terrain) {
        schema_.roots = {&mixedMaterial(Terrain::CustomFirst, terrain)};
        return java::write(schema_);
    }

    QByteArray writeGroundCoverPreset(const QString &id, const GroundCoverSettings &settings) {
        schema_.roots = {&groundCover(id, settings, {})};
        return java::write(schema_);
    }

    QByteArray writeTunnelLayerPreset(const QString &id, const TunnelLayer &settings) {
        schema_.roots = {&tunnelLayer(id, settings, {})};
        return java::write(schema_);
    }

    QByteArray writePlantLayerPreset(const QString &id, const PlantLayer &settings) {
        schema_.roots = {&plantLayer(id, settings)};
        return java::write(schema_);
    }

    QByteArray writeUndergroundPocketsPreset(const QString &id, const UndergroundPockets &settings) {
        schema_.roots = {&undergroundPockets(id, settings, {})};
        return java::write(schema_);
    }

    QByteArray writeCombinedLayerPreset(const QString &id, const World &world) {
        QMap<QString, const Object *> covers, pockets;
        QMap<QString, Object *> combined;
        QStringList order{id};
        for (qsizetype i = 0; i < order.size(); ++i) {
            const auto layer = world.combinedLayers.constFind(order[i]);
            if (layer == world.combinedLayers.cend()) { throw std::runtime_error("Choose a Combined Layer from this dimension."); }
            combined.insert(order[i], &combinedLayer(order[i], layer.value(), world));
            for (const auto &component : layer->components) {
                if (world.combinedLayers.contains(component.id)) {
                    if (!order.contains(component.id)) { order.append(component.id); }
                } else if (const auto plants = world.plantLayers.constFind(component.id); plants != world.plantLayers.cend()) {
                    if (!covers.contains(component.id)) { covers.insert(component.id, &plantLayer(component.id, plants.value())); }
                } else if (const auto objects = world.objectLayers.constFind(component.id); objects != world.objectLayers.cend()) {
                    if (!pockets.contains(component.id)) { pockets.insert(component.id, &objectLayer(component.id, objects.value())); }
                } else if (const auto cover = world.groundCover.constFind(component.id); cover != world.groundCover.cend()) {
                    if (!covers.contains(component.id)) { covers.insert(component.id, &groundCover(component.id, cover->settings, world.customTerrain)); }
                } else if (const auto deposit = world.undergroundPockets.constFind(component.id); deposit != world.undergroundPockets.cend()) {
                    if (!pockets.contains(component.id)) { pockets.insert(component.id, &undergroundPockets(component.id, deposit.value(), world.customTerrain)); }
                }
            }
        }
        for (const auto &layerId : order) {
            Entries entries;
            for (const auto &component : world.combinedLayers.constFind(layerId)->components) {
                const Object *key = combined.value(component.id);
                if (!key) { key = covers.value(component.id); }
                if (!key) { key = pockets.value(component.id); }
                if (!key) { key = &layer(combinedBuiltinClass(component.id)); }
                entries.emplace_back(key, &floating(component.factor));
            }
            bindComponents(*combined.value(layerId), clone(type("overlays")), clone(field(*dimension_, "layerSettings")), std::move(entries));
        }
        schema_.roots = {combined.value(id)};
        return java::write(schema_);
    }

    // A Custom Objects layer (Bo2Layer) whose objects are bo2 files loaded natively, rebuilt the way Bo2Object.load
    // builds them.
    Object &objectLayer(const QString &id, const CustomObjectLayer &layer) {
        if (id.isEmpty() || layer.name.isEmpty()) { throw std::runtime_error("Invalid Custom Objects layer definition."); }
        const auto &prototype = type("bo2Layer");
        const auto &tubePrototype = field(prototype, "objectProvider");
        // Bo2ObjectTube keeps its objects in Collections.unmodifiableList(ArrayList).
        const auto &wrapperPrototype = field(tubePrototype, "objects");
        const auto &objectsPrototype = field(wrapperPrototype, "list");
        const Object *objectPrototype = objectsPrototype.children.empty() ? nullptr : objectsPrototype.children.front();
        if (!objectPrototype) { throw std::runtime_error("The Java project schema has no custom object."); }
        auto &value = clone(prototype);
        value.fields["id"] = &string(id);
        value.fields["name"] = &string(layer.name);
        value.fields["description"] = layer.description.isNull() ? nullptr : &string(layer.description);
        value.fields["palette"] = layerPalette(layer.palette);
        value.fields["index"] = layer.exportIndex ? &integer(*layer.exportIndex) : nullptr;
        value.fields["paletteIndex"] = layer.paletteIndex ? &integer(*layer.paletteIndex) : nullptr;
        const auto &bytes = field(*tallTile_, "terrain");
        value.fields["storedIcon"] = layer.icon.isEmpty() ? nullptr : &array(bytes, layer.icon);
        value.fields["storedPattern"] = layer.pattern.isEmpty() ? nullptr : &array(bytes, layer.pattern);
        value.scalars["colour"] = qint32(layer.color);
        value.scalars["biome"] = layer.biome;
        value.scalars["discrete"] = layer.discrete;
        value.scalars["hide"] = layer.hidden;
        value.scalars["export"] = layer.exportLayer;
        value.scalars["opacity"] = std::bit_cast<quint32>(layer.opacity);
        value.scalars["density"] = layer.density;
        value.scalars["gridX"] = layer.gridX;
        value.scalars["gridY"] = layer.gridY;
        value.scalars["randomDisplacement"] = layer.randomDisplacement;
        auto &tube = clone(tubePrototype);
        tube.fields["name"] = &string(layer.providerName.isEmpty() ? layer.name : layer.providerName);
        std::vector<const Object *> objects;
        for (const auto &object : layer.objects) {
            if (object.kind == CustomObject::Kind::Bo2 && !object.source.isEmpty()) {
                objects.push_back(&bo2Object(*objectPrototype, object));
            } else if (object.kind == CustomObject::Kind::Bo3 && !object.source.isEmpty() && object.java.isEmpty()) {
                objects.push_back(&bo3Object(*objectPrototype, object));
            } else if (object.kind == CustomObject::Kind::Schematic && !object.source.isEmpty() && object.java.isEmpty()) {
                objects.push_back(&schematicObject(*objectPrototype, object));
            } else if (object.kind == CustomObject::Kind::Schem && !object.source.isEmpty() && object.java.isEmpty()) {
                objects.push_back(&schemObject(*objectPrototype, object));
            } else if (object.kind == CustomObject::Kind::Structure && !object.source.isEmpty() && object.java.isEmpty()) {
                objects.push_back(&structureObject(*objectPrototype, object));
            } else if (!object.java.isEmpty()) {
                // An object read from Java keeps its serialized form, class graph included; edited attributes and names
                // replace the stored ones.
                const auto &stored = foreignObject(object.java);
                const auto decoded = readJavaCustomObject(stored);
                if (!decoded) { throw std::runtime_error("An object read from Java can no longer be read."); }
                auto unchanged = *decoded;
                unchanged.name = object.name;
                unchanged.attributes = object.attributes;
                unchanged.java = object.java;
                unchanged.source = object.source;
                if (!(unchanged == object)) {
                    throw std::runtime_error(QStringLiteral("%1 changed in a way a Java project can't store yet.").arg(object.name).toStdString());
                }
                if (decoded->name == object.name && decoded->attributes == object.attributes) {
                    objects.push_back(&stored);
                } else {
                    auto &copy = clone(stored);
                    copy.fields["name"] = &string(object.name);
                    copy.fields["attributes"] = objectAttributes(*objectPrototype, object.attributes);
                    objects.push_back(&copy);
                }
            } else {
                throw std::runtime_error(QStringLiteral("%1 can't be written to a Java project yet: only bo2 files and objects read from "
                                                        "Java projects are supported.").arg(object.name).toStdString());
            }
        }
        auto &list = clone(objectsPrototype);
        setArrayList(list, objects);
        auto &wrapper = clone(wrapperPrototype);
        wrapper.fields["list"] = &list;
        wrapper.fields["c"] = &list;
        tube.fields["objects"] = &wrapper;
        value.fields["objectProvider"] = &tube;
        return value;
    }

    // The root of a separately serialized Java object; its stream stays alive with this writer.
    const Object &foreignObject(const QByteArray &bytes) {
        auto stream = std::make_unique<java::Stream>(java::read(bytes));
        if (stream->roots.size() != 1 || !stream->roots.front()) { throw std::runtime_error("Invalid serialized Java object."); }
        const auto *root = stream->roots.front();
        foreign_.push_back(std::move(stream));
        return *root;
    }

    Object &point3i(const Object &prototype, int x, int y, int z) {
        auto &value = clone(prototype);
        value.scalars["x"] = x;
        value.scalars["y"] = y;
        value.scalars["z"] = z;
        return value;
    }

    Object &bo2Object(const Object &prototype, const CustomObject &object) {
        if (object.kind != CustomObject::Kind::Bo2 || object.source.isEmpty()) {
            throw std::runtime_error(QStringLiteral("%1 can't be written to a Java project yet: only bo2 objects loaded from files are supported.")
                                         .arg(object.name).toStdString());
        }
        const auto &specPrototype = [&]() -> const Object & {
            const auto &blocks = field(prototype, "blocks");
            for (std::size_t i = 1; i < blocks.children.size(); i += 2) { if (blocks.children[i]) { return *blocks.children[i]; } }
            throw std::runtime_error("The Java project schema has no bo2 block.");
        }();
        const auto &pointPrototype = field(prototype, "origin");
        // Bo2Object.load: [META] key=value lines, then [DATA] lines x,y,z:id[.data[#branch@branch]].
        Entries properties, blocks;
        QStringList propertyKeys;
        QList<std::array<int, 3>> blockKeys;
        int lowX = INT_MAX, highX = INT_MIN, lowY = INT_MAX, highY = INT_MIN, lowZ = INT_MAX, highZ = INT_MIN;
        bool meta = false, data = false;
        const auto text = QString::fromLatin1(object.source);
        QHash<QString, std::size_t> propertyIndex;
        QHash<qint64, std::size_t> blockIndex;
        for (auto line : text.split('\n')) {
            if (line.endsWith('\r')) { line.chop(1); }
            if (line.trimmed().isEmpty()) { continue; }
            if (meta) {
                if (line == "[DATA]") { meta = false; data = true; continue; }
                const int p = int(line.indexOf('='));
                if (p < 0) { throw std::runtime_error("Invalid bo2 metadata line."); }
                const auto name = line.left(p).trimmed();
                const auto &entryValue = string(line.mid(p + 1).trimmed());
                if (const auto found = propertyIndex.constFind(name); found != propertyIndex.cend()) {
                    properties[*found].second = &entryValue;
                } else {
                    propertyIndex.insert(name, properties.size());
                    properties.emplace_back(&string(name), &entryValue);
                }
            } else if (data) {
                const int colon = int(line.indexOf(':'));
                const auto coordinates = line.left(colon).split(',');
                const auto spec = line.mid(colon + 1);
                if (colon < 0 || coordinates.size() != 3) { throw std::runtime_error("Invalid bo2 data line."); }
                const int x = coordinates[0].toInt(), y = coordinates[1].toInt(), z = coordinates[2].toInt();
                lowX = std::min(lowX, x); highX = std::max(highX, x);
                lowY = std::min(lowY, y); highY = std::max(highY, y);
                lowZ = std::min(lowZ, z); highZ = std::max(highZ, z);
                int blockId = 0, blockData = 0;
                std::optional<std::pair<int, int>> branch;
                const int dot = int(spec.indexOf('.'));
                if (dot < 0) { blockId = spec.toInt(); }
                else {
                    blockId = spec.left(dot).toInt();
                    const int hash = int(spec.indexOf('#', dot + 1));
                    if (hash < 0) { blockData = spec.mid(dot + 1).toInt(); }
                    else {
                        blockData = spec.mid(dot + 1, hash - dot - 1).toInt();
                        const int at = int(spec.indexOf('@', hash + 1));
                        branch = std::pair(spec.mid(hash + 1, at - hash - 1).toInt(), spec.mid(at + 1).toInt());
                    }
                }
                auto &coords = point3i(pointPrototype, x, y, z);
                auto &block = clone(specPrototype);
                block.fields["coords"] = &coords;
                block.scalars["blockId"] = -1;
                block.scalars["data"] = -1;
                block.fields["material"] = &gameMaterial(legacyTerrainMaterial(blockId, blockData));
                if (branch) {
                    QByteArray ints(8, Qt::Uninitialized);
                    qToBigEndian<qint32>(branch->first, ints.data());
                    qToBigEndian<qint32>(branch->second, ints.data() + 4);
                    block.fields["branch"] = &array(type("decorationRange"), ints);
                } else {
                    block.fields["branch"] = nullptr;
                }
                const qint64 key = (qint64(x) * 1000003 + y) * 1000003 + z;
                if (const auto found = blockIndex.constFind(key); found != blockIndex.cend()) {
                    blocks[*found].second = &block;
                } else {
                    blockIndex.insert(key, blocks.size());
                    blocks.emplace_back(&coords, &block);
                }
            } else if (line == "[META]") {
                meta = true;
            }
        }
        if (blocks.empty()) { throw std::runtime_error("No blocks found in a bo2 object."); }
        auto &value = clone(prototype);
        value.fields["name"] = &string(object.name);
        value.fields["properties"] = &hashMap(field(prototype, "properties"), std::move(properties));
        value.fields["blocks"] = &hashMap(field(prototype, "blocks"), std::move(blocks));
        value.fields["origin"] = &point3i(pointPrototype, -lowX, -lowY, -lowZ);
        value.fields["dimensions"] = &point3i(pointPrototype, highX - lowX + 1, highY - lowY + 1, highZ - lowZ + 1);
        value.scalars["version"] = 3;
        value.fields["attributes"] = objectAttributes(prototype, object.attributes);
        return value;
    }

    // Bo3Object.load: "key: value" properties, Block(x,z,y,material) lines; blocks keyed by Point3i(x, y, z).
    Object &bo3Object(const Object &bo2Prototype, const CustomObject &object) {
        const auto &prototype = type("bo3Object");
        const auto &blocksPrototype = field(prototype, "blocks");
        const auto &specPrototype = [&]() -> const Object & {
            for (std::size_t i = 1; i < blocksPrototype.children.size(); i += 2) {
                if (blocksPrototype.children[i]) { return *blocksPrototype.children[i]; }
            }
            throw std::runtime_error("The Java project schema has no bo3 block.");
        }();
        const auto &pointPrototype = field(prototype, "origin");
        Entries properties, blocks;
        QHash<QString, std::size_t> propertyIndex;
        QHash<qint64, std::size_t> blockIndex;
        int lowX = INT_MAX, highX = INT_MIN, lowY = INT_MAX, highY = INT_MIN, lowZ = INT_MAX, highZ = INT_MIN;
        for (auto line : QString::fromLatin1(object.source).split('\n')) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith('#')) { continue; }
            // Like Bo3Object.load, which tests for "Block" first: BlockCheck lines become blocks too.
            if (line.startsWith("Block")) {
                const int open = int(line.indexOf('(')), close = int(line.lastIndexOf(')'));
                if (open < 0 || close < 0) { throw std::runtime_error("Invalid bo3 block line."); }
                const auto args = line.mid(open + 1, close - open - 1).split(',');
                if (args.size() < 4) { throw std::runtime_error("Invalid bo3 block line."); }
                const int x = args[0].toInt(), z = args[1].toInt(), y = args[2].toInt();
                lowX = std::min(lowX, x); highX = std::max(highX, x);
                lowY = std::min(lowY, y); highY = std::max(highY, y);
                lowZ = std::min(lowZ, z); highZ = std::max(highZ, z);
                auto &coords = point3i(pointPrototype, x, y, z);
                auto &block = clone(specPrototype);
                block.fields["coords"] = &coords;
                block.scalars["blockId"] = -1;
                block.scalars["data"] = -1;
                block.fields["branch"] = nullptr;
                block.fields["material"] = nullptr;
                block.fields["tileEntity"] = nullptr;
                block.fields["randomBlocks"] = nullptr;
                const qint64 key = (qint64(x) * 1000003 + y) * 1000003 + z;
                if (const auto found = blockIndex.constFind(key); found != blockIndex.cend()) {
                    blocks[*found].second = &block;
                } else {
                    blockIndex.insert(key, blocks.size());
                    blocks.emplace_back(&coords, &block);
                }
            } else if (line.startsWith("RandomBlock")) {
                // Bo3BlockSpec.RandomBlock is not Serializable, so WorldPainter can't save such an object either.
                throw std::runtime_error(QStringLiteral("%1 can't be saved in a Java project: WorldPainter can't save bo3 RandomBlock lines either.")
                                             .arg(object.name).toStdString());
            } else if (line.startsWith("LightCheck") || line.startsWith("Branch") || line.startsWith("WeightedBranch")) {
                continue;
            } else if (const int p = int(line.indexOf(':')); p >= 0) {
                const auto name = line.left(p).trimmed();
                const auto &entryValue = string(line.mid(p + 1).trimmed());
                if (const auto found = propertyIndex.constFind(name); found != propertyIndex.cend()) {
                    properties[*found].second = &entryValue;
                } else {
                    propertyIndex.insert(name, properties.size());
                    properties.emplace_back(&string(name), &entryValue);
                }
            }
        }
        if (blocks.empty()) { throw std::runtime_error("No blocks found in a bo3 object."); }
        // The materials as the native loader resolved them (Material.get of the file's id and data).
        if (object.size != ObjectVector{highX - lowX + 1, highY - lowY + 1, highZ - lowZ + 1}) {
            throw std::runtime_error("The bo3 file no longer matches the loaded object.");
        }
        for (auto &[key, spec] : blocks) {
            const auto &coords = *key;
            const int x = int(coords.number("x")) - lowX, y = int(coords.number("y")) - lowY, z = int(coords.number("z")) - lowZ;
            const auto index = object.blockAt(x, y, z);
            if (index < 0) { throw std::runtime_error("The bo3 file no longer matches the loaded object."); }
            const_cast<Object *>(spec)->fields["material"] = &gameMaterial(object.palette[object.firstChoice(index)]);
            // A block entity file (Bo3Object.loadTileEntity): the loaded object holds it with x, y (height) and z relative
            // to the object.
            for (const auto &compound : object.blockEntities) {
                const auto tag = nbt::read(compound);
                const auto at = [&](const char *key) { const auto found = tag.fields.find(QLatin1String(key)); return found == tag.fields.end() ? INT_MIN : int(found->second.number); };
                if (at("x") == x && at("y") == z && at("z") == y) {
                    const_cast<Object *>(spec)->fields["tileEntity"] = &nbtItem(tag, false);
                    break;
                }
            }
        }
        auto &value = clone(prototype);
        value.fields["name"] = &string(object.name);
        value.fields["properties"] = &hashMap(field(prototype, "properties"), std::move(properties));
        value.fields["blocks"] = &hashMap(blocksPrototype, std::move(blocks));
        value.fields["origin"] = &point3i(pointPrototype, -lowX, -lowY, -lowZ);
        value.fields["dimensions"] = &point3i(pointPrototype, highX - lowX + 1, highY - lowY + 1, highZ - lowZ + 1);
        value.scalars["version"] = 2;
        value.fields["attributes"] = objectAttributes(bo2Prototype, object.attributes);
        return value;
    }

    // A jnbt tag prototype from the schema's "nbtTags" compound, by its key there.
    const Object &tagPrototype(const QString &key) {
        const auto &tags = type("nbtTags");
        return namedEntry(field(tags, "value"), key);
    }

    // The org.jnbt graph of a native tag: Tag.name plus the class's value field. Lists keep their element class.
    Object &jnbtTag(const nbt::Tag &tag, const QString &name) {
        using nbt::Type;
        static const std::map<Type, const char *> keys{{Type::Byte, "byte"}, {Type::Short, "short"}, {Type::Int, "int"},
            {Type::Long, "long"}, {Type::Float, "float"}, {Type::Double, "double"}, {Type::Bytes, "bytes"}, {Type::String, "string"},
            {Type::Ints, "ints"}, {Type::Longs, "longs"}, {Type::Compound, "compound"}, {Type::List, "listIntTag"}};
        static const std::map<Type, const char *> lists{{Type::Byte, "listByteTag"}, {Type::Short, "listShortTag"},
            {Type::Int, "listIntTag"}, {Type::Long, "listLongTag"}, {Type::Float, "listFloatTag"}, {Type::Double, "listDoubleTag"},
            {Type::Bytes, "listByteArrayTag"}, {Type::String, "listStringTag"}, {Type::Ints, "listIntArrayTag"},
            {Type::Longs, "listLongArrayTag"}, {Type::Compound, "listCompoundTag"}, {Type::List, "listListTag"}, {Type::End, "listEndTag"}};
        const auto key = keys.find(tag.type);
        if (key == keys.end()) { throw std::runtime_error("An object holds an NBT tag WorldPainter can't store."); }
        const auto &prototype = tagPrototype(QLatin1String(key->second));
        auto &value = clone(prototype);
        value.fields["name"] = &string(name);
        const auto bigEndian = [](const auto &numbers) {
            using Number = std::decay_t<decltype(numbers[0])>;
            QByteArray bytes(numbers.size() * qsizetype(sizeof(Number)), Qt::Uninitialized);
            for (qsizetype i = 0; i < numbers.size(); ++i) { qToBigEndian<Number>(numbers[i], bytes.data() + i * qsizetype(sizeof(Number))); }
            return bytes;
        };
        switch (tag.type) {
        case Type::Byte: case Type::Short: case Type::Int: case Type::Long: value.scalars["value"] = tag.number; break;
        case Type::Float: value.scalars["value"] = std::bit_cast<qint32>(float(tag.real)); break;
        case Type::Double: value.scalars["value"] = std::bit_cast<qint64>(tag.real); break;
        case Type::String: value.fields["value"] = &string(tag.text); break;
        case Type::Bytes: value.fields["value"] = &array(field(prototype, "value"), tag.bytes); break;
        case Type::Ints: value.fields["value"] = &array(field(prototype, "value"), bigEndian(tag.ints)); break;
        case Type::Longs: value.fields["value"] = &array(field(prototype, "value"), bigEndian(tag.longs)); break;
        case Type::Compound: {
            Entries entries;
            const auto keysInOrder = tag.keyOrder.isEmpty() ? [&] { QStringList all; for (const auto &[k, v] : tag.fields) { all.append(k); } return all; }()
                                                            : tag.keyOrder;
            for (const auto &child : keysInOrder) {
                const auto found = tag.fields.find(child);
                if (found == tag.fields.end()) { continue; }
                entries.emplace_back(&string(child), &jnbtTag(found->second, child));
            }
            value.fields["value"] = &hashMap(field(prototype, "value"), std::move(entries));
            break;
        }
        case Type::List: {
            const auto element = lists.find(tag.children.empty() && tag.element == Type::End ? Type::End : tag.element);
            if (element == lists.end()) { throw std::runtime_error("An object holds an NBT list WorldPainter can't store."); }
            const auto &listPrototype = tagPrototype(QLatin1String(element->second));
            value.fields["type"] = &field(listPrototype, "type");
            std::vector<const Object *> items;
            for (const auto &child : tag.children) { items.push_back(&jnbtTag(child, QString())); }
            // ListTag may hold its elements in Collections.unmodifiableList(ArrayList): fill the inner list.
            const auto &valuePrototype = field(listPrototype, "value");
            if (const auto *inner = valuePrototype.get("list")) {
                auto &wrapper = clone(valuePrototype);
                auto &elements = list(*inner, items);
                wrapper.fields["list"] = &elements;
                if (wrapper.fields.contains("c")) { wrapper.fields["c"] = &elements; }
                value.fields["value"] = &wrapper;
            } else {
                value.fields["value"] = &list(valuePrototype, items);
            }
            break;
        }
        default: break;
        }
        return value;
    }

    // An org.pepsoft.minecraft.Entity or TileEntity (AbstractNBTItem) of the class Entity.fromNBT or TileEntity.fromNBT
    // picks for the tag's id.
    Object &nbtItem(const nbt::Tag &tag, bool entity, const std::optional<std::array<double, 3>> &relPos = {}) {
        const auto &kinds = type("nbtItemKinds");
        QString id;
        if (const auto found = tag.fields.find("id"); found != tag.fields.end()) { id = found->second.text; }
        int index = 0;
        if (entity) {
            index = id == u"Painting" ? 1 : id == u"Villager" ? 2 : id == u"Player" ? 3 : 0;
        } else {
            index = id == u"Chest" || id == u"minecraft:chest" ? 5 : id == u"Sign" || id == u"minecraft:sign" ? 6 : 4;
        }
        const auto *prototype = index < int(kinds.children.size()) ? kinds.children[index] : nullptr;
        if (!prototype) { throw std::runtime_error("The Java project schema has no entity classes."); }
        auto &value = clone(*prototype);
        value.fields["tag"] = &jnbtTag(tag, QString());
        value.fields["tags"] = nullptr;
        if (entity) {
            if (relPos) {
                QByteArray bytes(24, Qt::Uninitialized);
                for (int i = 0; i < 3; ++i) { qToBigEndian<quint64>(std::bit_cast<quint64>((*relPos)[i]), bytes.data() + 8 * i); }
                value.fields["relPos"] = &array(field(*kinds.children[0], "relPos"), bytes);
            } else {
                value.fields["relPos"] = nullptr;
            }
        }
        return value;
    }

    // ArrayList (Schematic, Schem) or Guava ImmutableList (Structure) of the object's entities or block entities; null
    // when there are none, as the Java loaders leave it.
    const Object *nbtItems(const CustomObject &object, bool entities, const Object &listPrototype) {
        std::vector<const Object *> items;
        if (entities) {
            for (const auto &entity : object.entities) { items.push_back(&nbtItem(nbt::read(entity.nbt), true, entity.relPos)); }
        } else {
            for (const auto &compound : object.blockEntities) { items.push_back(&nbtItem(nbt::read(compound), false)); }
        }
        if (items.empty()) { return nullptr; }
        if (listPrototype.is("java.util.ArrayList")) { return &list(listPrototype, items); }
        // ImmutableList's serialized form: ImmutableList.SerializedForm with its Object[] elements.
        auto &form = clone(listPrototype);
        auto &elements = clone(field(listPrototype, "elements"));
        elements.children = items;
        form.fields["elements"] = &elements;
        return &form;
    }

    // The NBT root of a natively loaded object file (gzipped or not).
    static nbt::Tag objectRoot(const CustomObject &object) {
        const auto bytes = object.source.size() > 2 && quint8(object.source[0]) == 0x1f && quint8(object.source[1]) == 0x8b
            ? nbt::unzip(object.source, 512 * 1024 * 1024) : object.source;
        auto root = nbt::read(bytes);
        if (root.type != nbt::Type::Compound) { throw std::runtime_error("The object file is not an NBT compound."); }
        return root;
    }

    static nbt::Tag withoutKeys(nbt::Tag tag, std::initializer_list<const char *> keys) {
        for (const auto *key : keys) {
            tag.fields.erase(QLatin1String(key));
            tag.keyOrder.removeAll(QLatin1String(key));
        }
        return tag;
    }

    // Schematic(name, tag, attributes): the whole root stays its AbstractNBTItem tag; the arrays, sizes and offsets are
    // copied out of it, and the Entities and TileEntities become Entity and TileEntity objects.
    Object &schematicObject(const Object &bo2Prototype, const CustomObject &object) {
        const auto &prototype = type("schematicObject");
        const auto root = objectRoot(object);
        const auto get = [&](const char *key) -> const nbt::Tag * {
            const auto found = root.fields.find(QLatin1String(key));
            return found == root.fields.end() ? nullptr : &found->second;
        };
        auto &value = clone(prototype);
        value.fields["tag"] = &jnbtTag(root, "Schematic");
        value.fields["tags"] = nullptr;
        value.fields["name"] = &string(object.name);
        value.fields["materials"] = &string(get("Materials") ? get("Materials")->text : QStringLiteral("Alpha"));
        const auto bytes = [&](const char *key, const char *fieldName) -> const Object * {
            const auto *tag = get(key);
            return tag ? &array(field(prototype, fieldName), tag->bytes) : nullptr;
        };
        value.fields["blocks"] = bytes("Blocks", "blocks");
        value.fields["data"] = bytes("Data", "data");
        value.fields["addBlocks"] = get("AddBlocks") ? &array(field(prototype, "blocks"), get("AddBlocks")->bytes) : nullptr;
        const auto number = [&](const char *key) { const auto *tag = get(key); return tag ? tag->number : 0; };
        value.scalars["width"] = qint16(number("Width"));
        value.scalars["length"] = qint16(number("Length"));
        value.scalars["height"] = qint16(number("Height"));
        for (const auto *key : {"WEOffsetX", "WEOffsetY", "WEOffsetZ", "WEOriginX", "WEOriginY", "WEOriginZ"}) {
            auto name = QString::fromLatin1(key);
            name = QStringLiteral("we") + name.mid(2);
            value.scalars[name] = qint32(number(key));
        }
        value.fields["entities"] = nbtItems(object, true, field(prototype, "entities"));
        value.fields["tileEntities"] = object.blockEntities.isEmpty() ? nullptr : nbtItems(object, false, field(prototype, "entities"));
        value.fields["dimensions"] = &point3i(field(prototype, "dimensions"), object.size.x, object.size.y, object.size.z);
        value.fields["origin"] = nullptr;
        value.scalars["version"] = 3;
        value.fields["attributes"] = objectAttributes(bo2Prototype, object.attributes);
        return value;
    }

    // Schem(tag, name): the root (inside "Schematic" for version 3) minus the palette, block data and entity tags; the
    // palette as Material[], the blocks as int[] (palette indexes, x fastest then z then y).
    Object &schemObject(const Object &bo2Prototype, const CustomObject &object) {
        const auto &prototype = type("schemObject");
        auto root = objectRoot(object);
        if (const auto found = root.fields.find("Schematic"); found != root.fields.end() && found->second.type == nbt::Type::Compound) {
            root = found->second;
        }
        const int version = root.fields.contains("Version") ? int(root.fields.at("Version").number) : 1;
        root = version == 3 ? withoutKeys(root, {"Blocks", "Entities"})
             : version == 2 ? withoutKeys(root, {"Palette", "BlockData", "BlockEntities", "Entities"})
                            : withoutKeys(root, {"Palette", "BlockData", "TileEntities"});
        auto &value = clone(prototype);
        value.fields["tag"] = &jnbtTag(root, "Schematic");
        value.fields["tags"] = nullptr;
        value.fields["name"] = &string(object.name);
        const int width = object.size.x, length = object.size.y, height = object.size.z;
        value.scalars["width"] = width;
        value.scalars["height"] = height;
        value.scalars["length"] = length;
        // A palette of the object's distinct materials, with plain air at the index of empty positions.
        const auto &palettePrototype = field(prototype, "palette");
        std::vector<const Object *> materials;
        QHash<qint32, qint32> indexes;
        const qint32 air = 0;
        materials.push_back(&gameMaterial(resolveTerrainMaterial("minecraft:air", {})));
        QByteArray blocks(qsizetype(width) * length * height * 4, Qt::Uninitialized);
        for (int y = 0; y < height; ++y) {
            for (int z = 0; z < length; ++z) {
                for (int x = 0; x < width; ++x) {
                    const auto block = object.blockAt(x, z, y);
                    qint32 index = air;
                    if (block >= 0) {
                        const auto paletteIndex = object.firstChoice(block);
                        const auto found = indexes.constFind(paletteIndex);
                        if (found != indexes.cend()) { index = *found; }
                        else {
                            index = qint32(materials.size());
                            indexes.insert(paletteIndex, index);
                            materials.push_back(&gameMaterial(object.palette[paletteIndex]));
                        }
                    }
                    qToBigEndian<qint32>(index, blocks.data() + 4 * (x + z * width + y * width * length));
                }
            }
        }
        auto &palette = clone(palettePrototype);
        palette.children = materials;
        value.fields["palette"] = &palette;
        value.fields["blocks"] = &array(field(prototype, "blocks"), blocks);
        value.fields["tileEntities"] = object.blockEntities.isEmpty() ? nullptr : nbtItems(object, false, field(prototype, "tileEntities"));
        value.fields["entities"] = object.entities.isEmpty() ? nullptr : nbtItems(object, true, field(prototype, "tileEntities"));
        value.fields["attributes"] = objectAttributes(bo2Prototype, object.attributes);
        return value;
    }

    // Structure.load: the root without its palette, blocks and entities, a HashMap<Point3i, Material> of the blocks and
    // ImmutableLists of the entities and block entities.
    Object &structureObject(const Object &bo2Prototype, const CustomObject &object) {
        const auto &prototype = type("structureObject");
        auto root = objectRoot(object);
        // Structure.load removes the palette, blocks and entities from the root (CompoundTag.setTag with null).
        auto &value = clone(prototype);
        auto &rootValue = jnbtTag(withoutKeys(root, {"palette", "blocks", "entities"}), QString());
        value.fields["root"] = &rootValue;
        value.fields["name"] = &string(object.name);
        const auto &blocksPrototype = field(prototype, "blocks");
        const auto &pointPrototype = [&]() -> const Object & {
            for (std::size_t i = 0; i + 1 < blocksPrototype.children.size(); i += 2) {
                if (blocksPrototype.children[i]) { return *blocksPrototype.children[i]; }
            }
            throw std::runtime_error("The Java project schema has no structure block position.");
        }();
        Entries blocks;
        for (int x = 0; x < object.size.x; ++x) {
            for (int y = 0; y < object.size.y; ++y) {
                for (int z = 0; z < object.size.z; ++z) {
                    const auto block = object.blockAt(x, y, z);
                    if (block < 0) { continue; }
                    blocks.emplace_back(&point3i(pointPrototype, x, y, z), &gameMaterial(object.palette[object.firstChoice(block)]));
                }
            }
        }
        value.fields["blocks"] = &hashMap(blocksPrototype, std::move(blocks));
        value.fields["entities"] = object.entities.isEmpty() ? nullptr : nbtItems(object, true, field(prototype, "entities"));
        const auto &listPrototype = prototype.get("tileEntities") ? *prototype.get("tileEntities") : field(prototype, "entities");
        value.fields["tileEntities"] = object.blockEntities.isEmpty() ? nullptr : nbtItems(object, false, listPrototype);
        auto attributes = object.attributes;
        value.fields["attributes"] = objectAttributes(bo2Prototype, attributes);
        return value;
    }

    // WPObject attributes that differ from their defaults (WPObject.ATTRIBUTE_*), and the file.
    const Object *objectAttributes(const Object &prototype, const CustomObjectAttributes &a) {
        const auto &map = field(prototype, "attributes");
        const Object *booleanPrototype = nullptr, *filePrototype = nullptr;
        for (std::size_t i = 1; i < map.children.size(); i += 2) {
            const auto *item = map.children[i];
            if (!item) { continue; }
            if (item->is("java.lang.Boolean")) { booleanPrototype = item; }
            if (item->is("java.io.File")) { filePrototype = item; }
        }
        if (!booleanPrototype || !filePrototype) { throw std::runtime_error("The Java project schema has no object attributes."); }
        Entries entries;
        const auto flag = [&](const char *key, bool value, bool fallback) {
            if (value == fallback) { return; }
            auto &boxed = clone(*booleanPrototype);
            boxed.scalars["value"] = value;
            entries.emplace_back(&string(QLatin1String(key)), &boxed);
        };
        const auto number = [&](const char *key, int value, int fallback) {
            if (value != fallback) { entries.emplace_back(&string(QLatin1String(key)), &integer(value)); }
        };
        if (a.offset) { entries.emplace_back(&string("WPObject.offset"), &point3i(field(prototype, "origin"), a.offset->x, a.offset->y, a.offset->z)); }
        flag("WPObject.randomRotation", a.randomRotation, true);
        flag("WPObject.needsFoundation", a.needsFoundation, true);
        flag("WPObject.spawnInWater", a.spawnInWater, false);
        flag("WPObject.spawnInLava", a.spawnInLava, false);
        flag("WPObject.spawnOnLand", a.spawnOnLand, true);
        flag("WPObject.spawnOnWater", a.spawnOnWater, false);
        flag("WPObject.spawnOnLava", a.spawnOnLava, false);
        number("WPObject.frequency", a.frequency, 100);
        flag("WPObject.spawnOnWater.noCollide", a.spawnOnWaterNoCollide, false);
        number("WPObject.collisionMode", a.collisionMode, CustomObjectAttributes::CollideSolid);
        number("WPObject.undergroundMode", a.undergroundMode, CustomObjectAttributes::CollideAll);
        number("WPObject.leafDecay", a.leafDecay, CustomObjectAttributes::LeafDecayUnchanged);
        if (a.replaceWithAir) { entries.emplace_back(&string("WPObject.replaceWithAirMaterial"), &gameMaterial(*a.replaceWithAir)); }
        flag("WPObject.extendFoundation", a.extendFoundation, false);
        flag("WPObject.randomRotationOnly", a.randomRotationOnly, false);
        flag("WPObject.randomMirroringOnly", a.randomMirroringOnly, false);
        number("WPObject.heightMode", a.heightMode, CustomObjectAttributes::HeightTerrain);
        number("WPObject.verticalOffset", a.verticalOffset, 0);
        number("WPObject.yVariation", a.yVariation, 0);
        flag("WPObject.connectBlocks", a.connectBlocks, false);
        flag("WPObject.manageWaterlogged", a.manageWaterlogged, true);
        if (!a.file.isEmpty()) {
            auto &file = clone(*filePrototype);
            file.fields["path"] = &string(a.file);
            entries.emplace_back(&string("WPObject.file"), &file);
        }
        if (entries.empty()) { return nullptr; }
        return &hashMap(map, std::move(entries));
    }

    QByteArray writeObjectLayerPreset(const QString &id, const CustomObjectLayer &layer) {
        schema_.roots = {&objectLayer(id, layer)};
        return java::write(schema_);
    }

    QByteArray write(const Project &project) {
        const auto surface = project.dimensions.constFind(Overworld);
        if (surface == project.dimensions.cend() || !surface->contains(surface->spawn)) {
            throw std::runtime_error("A Java project needs an Overworld with spawn on an existing terrain column.");
        }
        auto &root = clone(*world_);
        if (surface->maxHeight || surface->heightMapBase == 0) {
            // World2.minHeight and maxheight follow the surface dimension's build limits.
            root.scalars["minHeight"] = surface->heightMapBase;
            root.scalars["maxheight"] = surface->maxHeight ? surface->maxHeight : 256;
        }
        if (!project.options.platform.isEmpty()) {
            // Platform.readResolve looks the platform up by its id, so the bundled prototype only needs a new id.
            auto &platform = clone(field(*world_, "platform"));
            platform.fields["id"] = &string(project.options.platform);
            root.fields["platform"] = &platform;
        }
        const auto &title = string(surface->name);
        root.fields["name"] = &title;
        root.fields["spawnPoint"] = &point(surface->spawn);
        writeOptions(root, project.options);
        overworldGenerator_ = project.options.generator;
        const auto &dimensionMap = field(*world_, "dimensionsByAnchor");
        Entries dimensions;
        JavaRandom identities(qint64(quint64(surface->seed) ^ javaHash(surface->name)));
        for (auto it = project.dimensions.cbegin(); it != project.dimensions.cend(); ++it) {
            if (it->customTerrain != surface->customTerrain) {
                throw std::runtime_error("Java projects use the same custom terrain definitions in every dimension.");
            }
            const auto &dimension = makeDimension(it.key(), it.value(), root, identities);
            dimensions.emplace_back(dimension.get("anchor"), &dimension);
        }
        root.fields["dimensionsByAnchor"] = &hashMap(dimensionMap, std::move(dimensions));
        root.fields["spawnPointDimension"] = nullptr;
        if (!surface->customTerrain.isEmpty()) {
            auto &definitions = clone(field(*world_, "mixedMaterials"));
            definitions.children.resize(CustomTerrainCount);
            for (auto it = surface->customTerrain.cbegin(); it != surface->customTerrain.cend(); ++it) {
                definitions.children.at(int(it.key()) - int(Terrain::CustomFirst)) = &mixedMaterial(it.key(), it.value());
            }
            root.fields["mixedMaterials"] = &definitions;
        }

        auto &date = clone(namedEntry(*metadata_, "org.pepsoft.worldpainter.timestamp"));
        QByteArray timestamp(8, Qt::Uninitialized);
        qToBigEndian(time_, timestamp.data());
        date.annotations = {{.block = std::move(timestamp)}};
        auto &metadata = clone(*metadata_);
        for (std::size_t i = 1; i < metadata.annotations.size(); i += 2) {
            if (i + 1 == metadata.annotations.size()) { break; }
            const auto &key = metadata.annotations[i].object->text;
            if (key == "name") { metadata.annotations[i + 1].object = &title; }
            if (key == "org.pepsoft.worldpainter.timestamp") { metadata.annotations[i + 1].object = &date; }
        }
        schema_.roots = {&metadata, &root};
        return java::write(schema_);
    }

private:
    friend class ProjectEditor;

    Object &clone(const Object &prototype) {
        auto &value = schema_.create(prototype.kind);
        value = prototype;
        return value;
    }

    const Object &type(const QString &name) const { return namedEntry(*types_, name); }

    const Object &constant(const QString &typeName, const QString &name) const {
        for (const auto *value : type(typeName).children) {
            if (value && value->text == name) { return *value; }
        }
        throw std::runtime_error(QStringLiteral("Unsupported Java %1 value %2.").arg(typeName, name).toStdString());
    }

    const Object &layer(const QString &name) const {
        for (const auto *value : type("layerKeys").children) {
            if (value->descriptor->text.section('.', -1) == name) { return *value; }
        }
        throw std::runtime_error(QStringLiteral("Unsupported Java layer %1.").arg(name).toStdString());
    }

    WorldOptions::Generator overworldGenerator_ = WorldOptions::Generator::Default;

    // World2's export options. Values equal to the schema's stay shared with it, so default projects keep their bytes.
    void writeOptions(Object &root, const WorldOptions &options) {
        static const char *names[]{"SURVIVAL", "CREATIVE", "ADVENTURE", "HARDCORE"};
        const QString typeName = QString::fromLatin1(names[int(options.gameType)]);
        if (const auto *type = root.get("gameTypeObj"); type && type->text != typeName) {
            auto &value = clone(*type);
            value.text = typeName;
            value.enumName = &string(typeName);
            root.fields["gameTypeObj"] = &value;
        }
        const auto scalar = [](Object &object, const char *name, qint64 value) {
            if (object.number(name) != value) { object.scalars[name] = value; }
        };
        scalar(root, "difficulty", options.difficulty);
        scalar(root, "allowCheats", options.allowCheats);
        scalar(root, "mapFeatures", options.mapFeatures);
        scalar(root, "createGoodiesChest", options.starterChest);
        root.fields["dataPacks"] = options.dataPacks.isEmpty() ? nullptr : &dataPacks(options.dataPacks);
        const auto *border = root.get("borderSettings");
        if (!border) { return; }
        const auto &b = options.border;
        const std::pair<const char *, qint64> values[]{{"centreX", b.centreX}, {"centreY", b.centreZ}, {"size", b.size},
            {"safeZone", b.safeZone}, {"warningBlocks", b.warningBlocks}, {"warningTime", b.warningTime},
            {"sizeLerpTarget", b.sizeLerpTarget}, {"sizeLerpTime", b.sizeLerpTime},
            {"damagePerBlock", std::bit_cast<quint32>(b.damagePerBlock)}};
        if (std::all_of(std::begin(values), std::end(values), [&](const auto &entry) { return border->number(entry.first) == entry.second; })) { return; }
        auto &copy = clone(*border);
        for (const auto &[name, value] : values) { copy.scalars[name] = value; }
        root.fields["borderSettings"] = &copy;
    }

    // Dimension.customBiomes: an ArrayList of CustomBiome, or null when the dimension has none.
    const Object *customBiomes(const QVector<CustomBiomeEntry> &entries) {
        if (entries.isEmpty()) { return nullptr; }
        std::vector<const Object *> values;
        for (const auto &entry : entries) {
            auto &value = clone(type("customBiome"));
            value.fields["name"] = &string(entry.name);
            value.scalars["id"] = entry.id;
            value.scalars["colour"] = qint32(entry.colour);
            value.fields["storedPattern"] = nullptr;
            values.push_back(&value);
        }
        return &list(type("overlays"), values);
    }

    // World2.dataPacks: an ArrayList of java.io.File, as ExportWorldDialog stores it.
    Object &dataPacks(const QStringList &paths) {
        std::vector<const Object *> files;
        for (const auto &path : paths) {
            auto &file = clone(field(type("overlay"), "file"));
            file.fields["path"] = &string(path);
            files.push_back(&file);
        }
        return list(type("overlays"), files);
    }

    Object &string(QString text) {
        auto &value = schema_.create(Object::Kind::String);
        value.text = std::move(text);
        return value;
    }

    const Object *layerPalette(const QString &name) {
        if (name.isNull()) { return nullptr; }
        if (name == u"Custom Layers") { return type("groundCover").get("palette"); }
        return &string(name);
    }

    Object &point(QPoint location) {
        auto &value = clone(field(*world_, "spawnPoint"));
        value.scalars["x"] = location.x();
        value.scalars["y"] = location.y();
        return value;
    }

    Object &array(const Object &prototype, QByteArray bytes) {
        auto &value = schema_.create(Object::Kind::Array);
        value.descriptor = prototype.descriptor;
        value.arrayBytes = std::move(bytes);
        return value;
    }

    Object &hashMap(const Object &prototype, Entries entries) {
        auto &value = clone(prototype);
        setHashMap(value, std::move(entries));
        return value;
    }

    Object &integer(int number) {
        auto &value = clone(type("integer"));
        value.scalars["value"] = number;
        return value;
    }

    Object &floating(float number) {
        auto &value = clone(type("float"));
        value.scalars["value"] = std::bit_cast<qint32>(number);
        return value;
    }

    Object &annotationLayer(const QString &id, const PlantLayer &settings) {
        auto &value = clone(type("customAnnotationLayer"));
        value.fields["id"] = &string(id);
        value.fields["name"] = &string(settings.name);
        value.fields["description"] = settings.description.isNull() ? nullptr : &string(settings.description);
        value.fields["palette"] = layerPalette(settings.palette);
        value.fields["index"] = settings.exportIndex ? &integer(*settings.exportIndex) : nullptr;
        value.fields["paletteIndex"] = settings.paletteIndex ? &integer(*settings.paletteIndex) : nullptr;
        const auto &bytes = field(*tallTile_, "terrain");
        value.fields["storedIcon"] = settings.icon.isEmpty() ? nullptr : &array(bytes, settings.icon);
        value.fields["storedPattern"] = settings.pattern.isEmpty() ? nullptr : &array(bytes, settings.pattern);
        // CustomAnnotationLayer never exports but keeps CustomLayer's "export" field at its default.
        value.scalars["colour"] = qint32(settings.color);
        value.scalars["biome"] = settings.biome;
        value.scalars["discrete"] = settings.discrete;
        value.scalars["hide"] = settings.hidden;
        value.scalars["opacity"] = std::bit_cast<quint32>(settings.opacity);
        return value;
    }

    Object &plantLayer(const QString &id, const PlantLayer &settings) {
        if (id.isEmpty() || settings.name.isEmpty()) { throw std::runtime_error("Invalid Plants layer definition."); }
        if (settings.annotation) { return annotationLayer(id, settings); }
        const auto &prototype = type("plantLayer");
        auto &value = clone(prototype);
        value.fields["id"] = &string(id);
        value.fields["name"] = &string(settings.name);
        value.fields["description"] = settings.description.isNull() ? nullptr : &string(settings.description);
        value.fields["palette"] = layerPalette(settings.palette);
        value.fields["index"] = settings.exportIndex ? &integer(*settings.exportIndex) : nullptr;
        value.fields["paletteIndex"] = settings.paletteIndex ? &integer(*settings.paletteIndex) : nullptr;
        const auto &bytes = field(*tallTile_, "terrain");
        value.fields["storedIcon"] = settings.icon.isEmpty() ? nullptr : &array(bytes, settings.icon);
        value.fields["storedPattern"] = settings.pattern.isEmpty() ? nullptr : &array(bytes, settings.pattern);
        value.scalars["colour"] = qint32(settings.color);
        value.scalars["biome"] = settings.biome;
        value.scalars["discrete"] = settings.discrete;
        value.scalars["hide"] = settings.hidden;
        value.scalars["export"] = settings.exportLayer;
        value.scalars["opacity"] = std::bit_cast<quint32>(settings.opacity);
        value.scalars["generateTilledDirt"] = settings.generateFarmland;
        value.scalars["onlyOnValidBlocks"] = settings.onlyOnValidBlocks;
        const auto &plantsPrototype = field(prototype, "settings");
        const Object *settingPrototype = nullptr;
        for (const auto *child : plantsPrototype.children) { if (child) { settingPrototype = child; break; } }
        if (!settingPrototype) { throw std::runtime_error("The Java project schema has no plant settings."); }
        auto &plants = clone(plantsPrototype);
        plants.children.assign(settings.plants.size(), nullptr);
        for (std::size_t i = 0; i < std::size_t(settings.plants.size()); ++i) {
            const auto &plant = settings.plants[qsizetype(i)];
            if (!plant) { continue; }
            auto &entry = clone(*settingPrototype);
            entry.scalars["occurrence"] = qint16(plant->occurrence);
            entry.scalars["growthFrom"] = plant->growthFrom;
            entry.scalars["growthTo"] = plant->growthTo;
            entry.scalars["dataValueFrom"] = -1;
            entry.scalars["dataValueTo"] = -1;
            plants.children[i] = &entry;
        }
        value.fields["settings"] = &plants;
        return value;
    }

    Object &noiseSettings(const TunnelLayer::Noise &settings) {
        auto &noise = clone(field(type("customMaterial"), "variation"));
        noise.scalars["range"] = settings.range;
        noise.scalars["roughness"] = settings.roughness;
        noise.scalars["scale"] = std::bit_cast<quint32>(settings.scale);
        noise.scalars["seed"] = settings.seed;
        return noise;
    }

    Object &tunnelLayer(const QString &id, const TunnelLayer &settings, const QMap<Terrain, CustomTerrain> &shared) {
        if (id.isEmpty() || !validTunnelLayer(settings)) { throw std::runtime_error("Invalid Custom Cave/Tunnel layer definition."); }
        const auto &prototype = type("tunnelLayer");
        auto &value = clone(prototype);
        value.fields["id"] = &string(id);
        // TunnelLayer passes its name as the description too, so Java writes one string for both.
        const auto *name = &string(settings.name);
        value.fields["name"] = name;
        value.fields["description"] = settings.description.isNull() ? nullptr : settings.description == settings.name ? name : &string(settings.description);
        value.fields["palette"] = layerPalette(settings.palette);
        value.fields["index"] = settings.exportIndex ? &integer(*settings.exportIndex) : nullptr;
        value.fields["paletteIndex"] = settings.paletteIndex ? &integer(*settings.paletteIndex) : nullptr;
        const auto &bytes = field(*tallTile_, "terrain");
        value.fields["storedIcon"] = settings.icon.isEmpty() ? nullptr : &array(bytes, settings.icon);
        value.fields["storedPattern"] = settings.pattern.isEmpty() ? nullptr : &array(bytes, settings.pattern);
        value.scalars["colour"] = qint32(settings.color);
        value.scalars["biome"] = settings.biome;
        value.scalars["discrete"] = settings.discrete;
        value.scalars["hide"] = settings.hidden;
        value.scalars["export"] = settings.exportLayer;
        value.scalars["opacity"] = std::bit_cast<quint32>(settings.opacity);
        static constexpr const char *modes[]{"FIXED_HEIGHT", "CONSTANT_DEPTH", "INVERTED_DEPTH", "CUSTOM_DIMENSION", "FIXED_HEIGHT_ABOVE_FLOOR"};
        static constexpr const char *fills[]{"CAVE_AIR", "AIR", "LIGHT", "MIXED_MATERIAL"};
        static constexpr const char *edges[]{"SHEER", "LINEAR", "SMOOTH", "ROUNDED"};
        value.fields["roofMode"] = &constant("tunnelModes", QLatin1String(modes[int(settings.roofMode)]));
        value.fields["floorMode"] = &constant("tunnelModes", QLatin1String(modes[int(settings.floorMode)]));
        value.fields["fillMode"] = &constant("tunnelFills", QLatin1String(fills[int(settings.fill)]));
        value.fields["mode"] = &constant("tunnelLayerModes", QLatin1String(settings.floating ? "FLOATING" : "CAVE"));
        value.fields["bottomEdgeShape"] = &constant("tunnelEdges", QLatin1String(edges[int(settings.bottomEdge)]));
        value.scalars["roofLevel"] = settings.roofLevel;
        value.scalars["floorLevel"] = settings.floorLevel;
        value.scalars["floorWallDepth"] = settings.floorWallDepth;
        value.scalars["roofWallDepth"] = settings.roofWallDepth;
        value.scalars["roofMin"] = settings.roofMin;
        value.scalars["roofMax"] = settings.roofMax;
        value.scalars["floorMin"] = settings.floorMin;
        value.scalars["floorMax"] = settings.floorMax;
        value.scalars["floodLevel"] = settings.floodLevel;
        value.scalars["stalactites"] = settings.stalactites;
        value.scalars["stalagmites"] = settings.stalagmites;
        value.scalars["floodWithLava"] = settings.floodWithLava;
        value.scalars["removeWater"] = settings.removeWater;
        value.scalars["fillLightLevel"] = settings.fillLightLevel;
        value.scalars["applyBiomesAboveGround"] = settings.applyBiomesAboveGround;
        value.scalars["applyBiomesBelowGround"] = settings.applyBiomesBelowGround;
        value.scalars["biomeHeightAboveGround"] = settings.biomeHeightAboveGround;
        value.scalars["wpVersion"] = 5;
        const auto material = [&](const char *name, const std::optional<CustomTerrain> &terrain) {
            value.fields[name] = terrain ? &layerMixedMaterial(id + "." + name, *terrain, shared) : nullptr;
        };
        material("floorMaterial", settings.floorMaterial);
        material("wallMaterial", settings.wallMaterial);
        material("roofMaterial", settings.roofMaterial);
        material("fillMaterial", settings.fillMaterial);
        value.fields["floorNoise"] = settings.floorNoise ? &noiseSettings(*settings.floorNoise) : nullptr;
        value.fields["roofNoise"] = settings.roofNoise ? &noiseSettings(*settings.roofNoise) : nullptr;
        value.fields["wallNoise"] = settings.wallNoise ? &noiseSettings(*settings.wallNoise) : nullptr;
        value.fields["tunnelBiome"] = settings.tunnelBiome ? &integer(*settings.tunnelBiome) : nullptr;
        value.fields["floorDimensionId"] = settings.floorDimensionId ? &integer(*settings.floorDimensionId) : nullptr;
        value.fields["roofDimensionId"] = nullptr;
        value.fields["floorLayers"] = nullptr;
        const auto &floorList = field(prototype, "orderedFloorLayers");
        const Object *entryPrototype = nullptr;
        for (const auto *child : floorList.children) { if (child) { entryPrototype = child; break; } }
        if (const auto *items = floorList.get("elementData"); !entryPrototype && items) {
            for (const auto *child : items->children) { if (child) { entryPrototype = child; break; } }
        }
        const auto layers = [&](const QVector<TunnelLayer::LayerSettings> &entries) -> Object * {
            // An unset list (the TunnelLayer default) is written as null.
            if (entries.isEmpty()) { return nullptr; }
            std::vector<const Object *> items;
            for (const auto &entry : entries) {
                if (!entry.plants && !entry.groundCover) {
                    throw std::runtime_error("Only Plants and Ground Cover floor layers of Custom Cave/Tunnel layers can be saved to new Java projects for now.");
                }
                if (!entryPrototype) { throw std::runtime_error("The Java project schema has no tunnel layer settings."); }
                auto &item = clone(*entryPrototype);
                item.scalars["intensity"] = entry.intensity;
                item.scalars["minLevel"] = entry.minLevel;
                item.scalars["maxLevel"] = entry.maxLevel;
                item.scalars["invert"] = entry.invert;
                item.fields["variation"] = entry.variation ? &noiseSettings(*entry.variation) : nullptr;
                item.fields["layer"] = entry.plants ? &plantLayer(entry.id, *entry.plants) : &groundCover(entry.id, *entry.groundCover, shared);
                items.push_back(&item);
            }
            return &list(floorList, items);
        };
        value.fields["orderedFloorLayers"] = layers(settings.floorLayers);
        value.fields["orderedRoofLayers"] = layers(settings.roofLayers);
        return value;
    }

    Object &combinedLayer(const QString &id, const CombinedLayer &settings, const World &world) {
        auto &value = clone(type("combinedLayer"));
        value.fields["id"] = &string(id);
        value.fields["name"] = &string(settings.name);
        value.fields["description"] = settings.description.isNull() ? nullptr : &string(settings.description);
        value.fields["palette"] = layerPalette(settings.palette);
        value.fields["terrain"] = settings.terrain.isEmpty() ? nullptr : &constant("terrain", settings.terrain);
        value.scalars["biome"] = settings.biome;
        value.scalars["colour"] = qint32(settings.color);
        value.scalars["opacity"] = std::bit_cast<qint32>(settings.opacity);
        value.scalars["hide"] = settings.hidden;
        value.scalars["export"] = settings.exportLayer;
        value.scalars["applyTerrainAndBiomeOnExport"] = settings.applyTerrainAndBiome;
        if (settings.terrain.startsWith("CUSTOM_")) {
            const auto slot = std::find_if(world.customTerrain.keyBegin(), world.customTerrain.keyEnd(),
                                           [&](Terrain terrain) { return javaTerrainName(terrain) == settings.terrain; });
            if (slot == world.customTerrain.keyEnd()) { throw std::runtime_error("The Combined Layer needs its custom terrain material."); }
            value.scalars["customTerrainPresent"] = 1;
            value.annotations.push_back({.object = &mixedMaterial(*slot, world.customTerrain.constFind(*slot).value()), .declaringClass = value.descriptor});
        }
        return value;
    }

    static void bindComponents(Object &layer, Object &list, Object &factors, Entries entries) {
        std::vector<const Object *> components;
        components.reserve(entries.size());
        for (const auto &[component, factor] : entries) { components.push_back(component); }
        setArrayList(list, components);
        setHashMap(factors, std::move(entries));
        layer.fields["layers"] = &list;
        layer.fields["factors"] = &factors;
    }

    const Object &gameMaterial(const TerrainMaterial &material) {
        const auto cached = std::find_if(materials_.cbegin(), materials_.cend(), [&](const auto &entry) {
            return entry.first == material;
        });
        if (cached != materials_.cend()) { return *cached->second; }
        for (const auto *object : type("materials").children) {
            const auto &identity = field(*object, "identity");
            if (field(identity, "name").text == material.id && !identity.get("properties") && material.properties.isEmpty() &&
                object->number("blockType") == material.blockType && object->number("data") == material.blockData) {
                return *object;
            }
        }
        const auto &mix = type("customMaterial");
        const auto &prototype = field(*field(mix, "rows").children.at(0), "material");
        auto &value = clone(prototype);
        auto &identity = clone(field(prototype, "identity"));
        value.scalars["blockType"] = material.blockType;
        value.scalars["data"] = material.blockData;
        value.fields["identity"] = &identity;
        identity.fields["name"] = &string(material.id);
        identity.fields["properties"] = nullptr;
        if (!material.properties.isEmpty()) {
            // ImmutableMap.copyOf gives a single property an ImmutableBiMap, and several a plain ImmutableMap, whose
            // serialized forms differ (a BiMap refuses two properties with the same value).
            const auto &mapPrototype = material.properties.size() > 1
                ? field(field(type("multiPropertyMaterial"), "identity"), "properties") : field(field(prototype, "identity"), "properties");
            auto &properties = clone(mapPrototype);
            auto &keys = clone(field(properties, "keys"));
            auto &values = clone(field(properties, "values"));
            keys.children.clear();
            values.children.clear();
            for (const auto &key : material.orderedPropertyNames()) {
                keys.children.push_back(&string(key));
                values.children.push_back(&string(material.properties.value(key)));
            }
            properties.fields["keys"] = &keys;
            properties.fields["values"] = &values;
            identity.fields["properties"] = &properties;
        }
        materials_.emplace_back(material, &value);
        return value;
    }

    const Object &mixedMaterial(Terrain slot, const CustomTerrain &terrain) {
        if (!isCustomTerrain(slot) || !validCustomTerrain(terrain)) { throw std::runtime_error("Invalid custom terrain definition."); }
        const auto id = terrain.identity.isNull() ? QUuid::createUuidV5(QUuid("{48178085-6df7-43ce-abed-238d6bcd5551}"),
                             QByteArray::number(int(slot)) + terrain.name.toUtf8()) : terrain.identity;
        if (const auto found = mixes_.constFind(id); found != mixes_.cend()) {
            if (found->first != terrain) { throw std::runtime_error("One custom material identity has conflicting definitions."); }
            return *found->second;
        }
        auto &mixed = clone(type("customMaterial"));
        mixes_.insert(id, {terrain, &mixed});
        mixed.fields["name"] = &string(terrain.name);
        static constexpr const char *modes[]{"SIMPLE", "NOISE", "BLOBS", "LAYERED"};
        mixed.fields["mode"] = &constant("materialModes", QLatin1String(modes[int(terrain.mode)]));
        mixed.scalars["biome"] = terrain.biome ? JavaBiomeIds[int(*terrain.biome)] : terrain.javaBiomeId.value_or(-1);
        mixed.scalars["scale"] = std::bit_cast<quint32>(terrain.scale);
        mixed.scalars["repeat"] = terrain.repeat;
        mixed.scalars["layerXSlope"] = std::bit_cast<qint64>(terrain.xSlope);
        mixed.scalars["layerYSlope"] = std::bit_cast<qint64>(terrain.zSlope);
        mixed.fields["colour"] = terrain.color ? &integer(qint32(*terrain.color)) : nullptr;

        auto &uuid = clone(field(mixed, "id"));
        const auto bytes = id.toRfc4122();
        uuid.scalars["mostSigBits"] = qFromBigEndian<qint64>(bytes.constData());
        uuid.scalars["leastSigBits"] = qFromBigEndian<qint64>(bytes.constData() + 8);
        mixed.fields["id"] = &uuid;
        if (terrain.variation) {
            auto &variation = clone(field(mixed, "variation"));
            variation.scalars["range"] = terrain.variation->range;
            variation.scalars["roughness"] = terrain.variation->roughness;
            variation.scalars["scale"] = std::bit_cast<quint32>(terrain.variation->scale);
            variation.scalars["seed"] = terrain.variation->seed;
            mixed.fields["variation"] = &variation;
        } else {
            mixed.fields["variation"] = nullptr;
        }
        auto &rows = clone(field(mixed, "rows"));
        const auto &prototype = *rows.children.at(0);
        rows.children.clear();
        std::vector<Object *> rowObjects;
        for (const auto &source : terrain.rows) {
            auto &row = clone(prototype);
            row.scalars["occurrence"] = source.occurrence;
            row.scalars["scale"] = std::bit_cast<quint32>(source.scale);
            row.scalars["chance"] = 0;
            row.fields["material"] = &gameMaterial(source.material);
            rows.children.push_back(&row);
            rowObjects.push_back(&row);
        }
        if (terrain.mode == CustomTerrain::Mode::Blobs) {
            std::stable_sort(rowObjects.begin(), rowObjects.end(), [](const auto *a, const auto *b) {
                return a->number("occurrence") < b->number("occurrence");
            });
            const int total = std::accumulate(terrain.rows.cbegin(), terrain.rows.cend(), 0,
                                             [](int count, const auto &row) { return count + row.occurrence; });
            float cumulative = 0;
            for (std::size_t i = 0; i + 1 < rowObjects.size(); ++i) {
                const float share = rowObjects[i]->number("occurrence") * 1000.0f / total;
                cumulative += share * (1000 - cumulative) / 1000;
                rowObjects[i]->scalars["chance"] = std::bit_cast<quint32>(perlinThreshold(std::min(cumulative, 1000.0f)));
            }
        }
        mixed.fields["rows"] = &rows;
        return mixed;
    }


    Object &list(const Object &prototype, const std::vector<const Object *> &items) {
        auto &value = clone(prototype);
        setArrayList(value, items);
        return value;
    }

    Object &bitset(const TileMask &mask) {
        auto &value = clone(type("bitBuffer"));
        value.fields["bits"] = &array(field(value, "bits"), mask.bytes());
        return value;
    }

    Object &groundCover(const QString &id, const GroundCoverSettings &settings, const QMap<Terrain, CustomTerrain> &shared) {
        if (id.isEmpty() || !validGroundCover(settings)) { throw std::runtime_error("Invalid Ground Cover definition."); }
        auto &value = clone(type("groundCover"));
        value.fields["id"] = &string(id);
        value.fields["name"] = &string(settings.name);
        value.fields["description"] = &string(groundCoverDescription(settings));
        value.fields["palette"] = layerPalette(settings.palette);
        value.fields["index"] = settings.exportIndex ? &integer(*settings.exportIndex) : nullptr;
        value.fields["paletteIndex"] = settings.paletteIndex ? &integer(*settings.paletteIndex) : nullptr;
        const auto &bytes = field(*tallTile_, "terrain");
        value.fields["storedIcon"] = settings.icon.isEmpty() ? nullptr : &array(bytes, settings.icon);
        value.fields["storedPattern"] = settings.pattern.isEmpty() ? nullptr : &array(bytes, settings.pattern);
        value.scalars["priority"] = settings.priority;
        value.scalars["biome"] = settings.biome;
        value.scalars["discrete"] = settings.discrete;
        value.scalars["hide"] = settings.hidden;
        value.scalars["export"] = settings.exportLayer;
        value.scalars["opacity"] = std::bit_cast<quint32>(settings.opacity);
        for (auto &[field, scalar] : value.shadowScalars) {
            if (field->name == "colour") { scalar = qint32(settings.color); }
        }
        value.scalars["smooth"] = settings.smooth;
        value.scalars["thickness"] = settings.thickness;
        value.scalars["edgeWidth"] = settings.edgeWidth;
        static constexpr const char *edges[]{"SHEER", "LINEAR", "SMOOTH", "ROUNDED"};
        static constexpr const char *anchors[]{"BEDROCK", "TERRAIN", "TOP_OF_LAYER"};
        value.fields["edgeShape"] = &constant("groundCoverEdges", QLatin1String(edges[int(settings.edge)]));
        value.fields["layerAnchor"] = &constant("groundCoverAnchors", QLatin1String(anchors[int(settings.anchor)]));
        if (settings.variation) {
            auto &noise = clone(field(type("customMaterial"), "variation"));
            noise.scalars["range"] = settings.variation->range;
            noise.scalars["roughness"] = settings.variation->roughness;
            noise.scalars["scale"] = std::bit_cast<quint32>(settings.variation->scale);
            noise.scalars["seed"] = settings.variation->seed;
            value.fields["noiseSettings"] = &noise;
        }
        value.fields["mixedMaterial"] = &layerMixedMaterial(id, settings.material, shared);
        return value;
    }

    Object &undergroundPockets(const QString &id, const UndergroundPockets &settings, const QMap<Terrain, CustomTerrain> &shared) {
        if (id.isEmpty() || !validUndergroundPockets(settings)) { throw std::runtime_error("Invalid Underground Pockets definition."); }
        auto &value = clone(type("undergroundPockets"));
        value.fields["id"] = &string(id);
        value.fields["name"] = &string(settings.name);
        value.fields["description"] = &string(undergroundPocketsDescription(settings));
        value.fields["palette"] = layerPalette(settings.palette);
        value.fields["index"] = settings.exportIndex ? &integer(*settings.exportIndex) : nullptr;
        value.fields["paletteIndex"] = settings.paletteIndex ? &integer(*settings.paletteIndex) : nullptr;
        const auto &bytes = field(*tallTile_, "terrain");
        value.fields["storedIcon"] = settings.icon.isEmpty() ? nullptr : &array(bytes, settings.icon);
        value.fields["storedPattern"] = settings.pattern.isEmpty() ? nullptr : &array(bytes, settings.pattern);
        value.fields["terrain"] = settings.terrain ? &constant("terrain", javaTerrainName(*settings.terrain)) : nullptr;
        value.fields["mixedMaterial"] = settings.material ? &layerMixedMaterial(id, *settings.material, shared) : nullptr;
        value.scalars["priority"] = settings.priority;
        value.scalars["biome"] = settings.biome;
        value.scalars["colour"] = qint32(settings.color);
        value.scalars["opacity"] = std::bit_cast<quint32>(settings.opacity);
        value.scalars["hide"] = settings.hidden;
        value.scalars["export"] = settings.exportLayer;
        value.scalars["discrete"] = settings.discrete;
        value.scalars["frequency"] = settings.frequency;
        value.scalars["scale"] = settings.scale;
        value.scalars["minLevel"] = settings.minimum;
        value.scalars["maxLevel"] = settings.maximum;
        return value;
    }

    const Object &layerMixedMaterial(const QString &id, CustomTerrain material, const QMap<Terrain, CustomTerrain> &shared) {
        const auto existing = std::find_if(shared.cbegin(), shared.cend(), [&](const auto &candidate) {
            return !material.identity.isNull() && candidate.identity == material.identity;
        });
        if (existing != shared.cend()) { material = *existing; }
        if (material.identity.isNull()) {
            material.identity = QUuid::createUuidV5(QUuid("{f122669e-eacd-415b-93be-a45a8e49b90b}"), id.toUtf8());
        }
        // Java shares one MixedMaterial instance per identity, so a material used by several layers is written once and
        // referenced after that.
        const auto known = layerMaterials_.constFind(material.identity);
        if (known != layerMaterials_.cend() && known->first == material) { return *known->second; }
        const auto &written = mixedMaterial(Terrain::CustomFirst, material);
        layerMaterials_.insert(material.identity, {material, &written});
        return written;
    }

    Object *tile(const World &world, int tileX, int tileZ, int minimum, int maximum, const QMap<QString, const Object *> &covers = {},
                 const QMap<QString, const Object *> &pockets = {}, const QMap<QString, Object *> &combined = {},
                 const QMap<QString, const Object *> &objects = {}) {
        const QPoint origin(tileX * TileSize, tileZ * TileSize);
        const QRect bounds(origin, QSize(TileSize, TileSize));
        const auto overlap = bounds.intersected(world.bounds);
        if (overlap.isEmpty()) { return nullptr; }
        const bool tall = maximum - minimum > 256;
        const auto &prototype = tall ? *tallTile_ : type("shortTile");
        const char *heightsField = tall ? "tallHeightMap" : "heightMap";
        const char *watersField = tall ? "tallWaterLevel" : "waterLevel";
        QByteArray heights(TileArea * (tall ? 4 : 2), 0);
        QByteArray waters(TileArea * (tall ? 2 : 1), 0);
        QByteArray terrain(TileArea, char(JavaTerrainIds[int(Terrain::Stone)]));
        QByteArray biomes(TileArea, char(255));
        std::array<QByteArray, 9> intensities;
        std::array<bool, 9> anyIntensity{};
        for (auto &values : intensities) { values = QByteArray(TileArea / 2, 0); }
        bool anyBiome = false, anyPresent = false, anyHidden = false;
        TileMask voids(TileArea), lava(TileArea), frost(TileArea), selected(TileArea), absentBlocks(TileArea);
        TileMask absentChunks(64), protectedChunks(64), populatedChunks(64);
        std::array<int, 64> presentPerChunk{};
        // Chunks without present columns whose columns all keep their data: Java marks them NotPresent and stores
        // the factory terrain under that flag (Dimension scaling does this), without per-block absence.
        std::array<bool, 64> storedAbsentChunk;
        storedAbsentChunk.fill(true);
        for (int i = 0; i < TileArea; ++i) {
            const QPoint position = origin + QPoint(i % TileSize, i / TileSize);
            const int chunk = i / TileSize / 16 * 8 + i % TileSize / 16;
            const auto *cell = world.bounds.contains(position) ? &world.at(position) : nullptr;
            if (!cell || cell->present || !cell->hasHiddenHeightSample || cell->rawHeightOverride != Cell::NoRawOverride || !cell->storedAbsent) {
                storedAbsentChunk[chunk] = false;
            }
        }
        for (int i = 0; i < TileArea; ++i) {
            const int x = i % TileSize, z = i / TileSize;
            const QPoint position = origin + QPoint(x, z);
            const int chunk = z / 16 * 8 + x / 16;
            const auto *cell = world.bounds.contains(position) ? &world.at(position) : nullptr;
            const bool storedAbsent = storedAbsentChunk[chunk];
            if ((!cell || !cell->present) && !storedAbsent) {
                absentBlocks.set(i);
                voids.set(i);
                if (!cell || !cell->hasHiddenHeightSample) { continue; }
                anyHidden = true;
            }
            if (storedAbsent) { anyHidden = true; }
            const qint64 raw = qint64(cell->rawHeight()) + qint64(MinY - minimum) * 256;
            if (raw < (tall ? std::numeric_limits<qint32>::min() : 0) ||
                raw > (tall ? std::numeric_limits<qint32>::max() : 65535)) {
                throw std::runtime_error("A terrain height cannot be stored at this Java dimension's build height.");
            }
            if (tall) { qToBigEndian<qint32>(raw, heights.data() + i * 4); }
            else { qToBigEndian<quint16>(raw, heights.data() + i * 2); }
            if (!cell->present && !storedAbsent) { continue; }
            if (hasLayer(*cell, Layer::Snow) || hasLayer(*cell, Layer::Sand)) {
                throw std::runtime_error("Save this project as .wpnative to preserve the Snow cover and Sand cover layers.");
            }
            if (cell->present) {
                anyPresent = true;
                ++presentPerChunk[chunk];
            }
            const int water = std::clamp(int(cell->water), minimum, maximum - 1) - minimum;
            if (tall) { qToBigEndian<quint16>(water, waters.data() + i * 2); }
            else { waters[i] = char(water); }
            terrain[i] = char(javaTerrainId(cell->terrain));
            if (cell->biomeExplicit) {
                biomes[i] = char(javaBiomeId(cell->biome));
                anyBiome = true;
            }
            if (hasLayer(*cell, Layer::Void)) { voids.set(i); }
            if (hasLayer(*cell, Layer::Lava)) { lava.set(i); }
            if (hasLayer(*cell, Layer::Frost)) { frost.set(i); }
            if (cell->selected) { selected.set(i); }
            if (cell->readOnly) { protectedChunks.set(chunk); }
            if (cell->populate) { populatedChunks.set(chunk); }
            const std::array<quint8, 9> values{cell->forest[0], cell->resourceLevel, cell->cavernLevel, cell->chasmLevel,
                cell->caveLevel, cell->annotation, cell->forest[1], cell->forest[2], cell->forest[3]};
            for (int l = 0; l < int(values.size()); ++l) {
                if (values[l] == 0) { continue; }
                anyIntensity[l] = true;
                auto &packed = intensities[l].data()[i / 2];
                packed = char(quint8(packed) | (values[l] << ((i % 2) * 4)));
            }
        }
        if (!anyPresent && !anyHidden) { return nullptr; }
        for (int chunk = 0; chunk < 64; ++chunk) {
            if (presentPerChunk[chunk] == 0) { absentChunks.set(chunk); }
        }
        auto &value = clone(prototype);
        value.scalars["x"] = tileX;
        value.scalars["y"] = tileZ;
        value.scalars["minHeight"] = minimum;
        value.scalars["maxHeight"] = maximum;
        value.fields[heightsField] = &array(field(prototype, heightsField), std::move(heights));
        value.fields[watersField] = &array(field(prototype, watersField), std::move(waters));
        const auto &byteArray = field(prototype, "terrain");
        value.fields["terrain"] = &array(byteArray, std::move(terrain));

        Entries bitLayers;
        for (const auto &[name, mask] : {std::pair{"Void", &voids}, {"FloodWithLava", &lava}, {"Frost", &frost},
             {"SelectionBlock", &selected}, {"ReadOnly", &protectedChunks}, {"Populate", &populatedChunks}, {"NotPresent", &absentChunks},
             {"NotPresentBlock", &absentBlocks}}) {
            if (mask->used) { bitLayers.emplace_back(&layer(QLatin1String(name)), &bitset(*mask)); }
        }
        for (auto it = covers.cbegin(); it != covers.cend(); ++it) {
            const auto *paint = world.bitLayerPaint(it.key());
            if (!paint || paint->isEmpty()) { continue; }
            TileMask mask(TileArea);
            for (int i = 0; i < TileArea; ++i) {
                if (world.hasBitLayer(it.key(), origin + QPoint(i % TileSize, i / TileSize))) { mask.set(i); }
            }
            if (mask.used) { bitLayers.emplace_back(it.value(), &bitset(mask)); }
        }
        value.fields["bitLayerData"] = &hashMap(field(prototype, "bitLayerData"), std::move(bitLayers));
        Entries otherLayers;
        if (anyBiome) { otherLayers.emplace_back(&layer("Biome"), &array(byteArray, std::move(biomes))); }
        static constexpr const char *names[]{"DeciduousForest", "Resources", "Caverns", "Chasms", "Caves", "Annotations",
                                             "PineForest", "SwampLand", "Jungle"};
        for (int l = 0; l < int(anyIntensity.size()); ++l) {
            if (anyIntensity[l]) { otherLayers.emplace_back(&layer(QLatin1String(names[l])), &array(byteArray, std::move(intensities[l]))); }
        }
        for (auto it = pockets.cbegin(); it != pockets.cend(); ++it) {
            auto nibbles = pocketsNibbles(world, *world.undergroundPockets.constFind(it.key()), origin);
            if (!nibbles.isEmpty()) { otherLayers.emplace_back(it.value(), &array(byteArray, std::move(nibbles))); }
        }
        for (auto it = objects.cbegin(); it != objects.cend(); ++it) {
            auto nibbles = objectNibbles(world, *world.objectLayers.constFind(it.key()), origin);
            if (!nibbles.isEmpty()) { otherLayers.emplace_back(it.value(), &array(byteArray, std::move(nibbles))); }
        }
        for (auto it = combined.cbegin(); it != combined.cend(); ++it) {
            const auto &tiles = world.combinedLayers.constFind(it.key())->tiles;
            const auto paint = tiles.constFind(origin);
            if (paint != tiles.cend()) { otherLayers.emplace_back(it.value(), &array(byteArray, *paint)); }
        }
        value.fields["layerData"] = &hashMap(field(prototype, "layerData"), std::move(otherLayers));
        return &value;
    }

    // TreesExporter.TreeLayerSettings of the tree layer at index in TreeLayers.
    Object &treeLayerSettings(int index, const TreeLayerSettings &tree) {
        static constexpr const char *classes[]{"DeciduousForest", "PineForest", "SwampLand", "Jungle"};
        auto &value = clone(type("treeLayerSettings"));
        value.fields["layer"] = &layer(QLatin1String(classes[index]));
        value.scalars["minimumLevel"] = tree.minimumLevel;
        value.scalars["maxWaterDepth"] = tree.maxWaterDepth;
        value.scalars["treeChance"] = tree.treeChance;
        value.scalars["mushroomIncidence"] = tree.mushroomIncidence;
        value.scalars["layerStrengthCap"] = tree.layerStrengthCap;
        value.scalars["mushroomChance"] = std::bit_cast<quint32>(tree.mushroomChance);
        return value;
    }

    // Dimension.exportSettings: a JavaExportSettings.
    Object &javaExportSettings(const DimensionExportSettings &settings) {
        auto &value = clone(type("javaExportSettings"));
        static constexpr const char *modes[]{"DROP", "SUPPORT", "LEAVE_FLOATING"};
        const auto mode = [&](DimensionExportSettings::FloatMode floatMode) { return &constant("floatModes", QLatin1String(modes[int(floatMode)])); };
        value.fields["waterMode"] = mode(settings.water);
        value.fields["lavaMode"] = mode(settings.lava);
        value.fields["sandMode"] = mode(settings.sand);
        value.fields["gravelMode"] = mode(settings.gravel);
        value.fields["cementMode"] = mode(settings.cement);
        value.scalars["flowWater"] = settings.flowWater;
        value.scalars["flowLava"] = settings.flowLava;
        value.scalars["calculateSkyLight"] = settings.skyLight;
        value.scalars["calculateBlockLight"] = settings.blockLight;
        value.scalars["calculateLeafDistance"] = settings.leafDistance;
        value.scalars["removeFloatingLeaves"] = settings.removeFloatingLeaves;
        value.scalars["makeAllLeavesPersistent"] = settings.persistentLeaves;
        value.scalars["leavePlants"] = !settings.removePlants;
        value.scalars["version"] = 1;
        return value;
    }

    Object &annotationSettings(const AnnotationSettings &settings) {
        auto &value = clone(type("annotationSettings"));
        value.scalars["export"] = settings.exportAnnotations;
        value.scalars["defaultSize"] = settings.size;
        const auto *font = value.get("defaultFont");
        if (!font || font->text != settings.font) {
            value.fields["defaultFont"] = settings.font.isNull() ? nullptr : &string(settings.font);
        }
        return value;
    }

    const Object *resourceSettings(const SurfaceSettings &settings) {
        if (settings.deposits.isEmpty() && settings.resourceMinimum == 0) { return nullptr; }
        const auto &prototype = namedEntryByLayer(field(*dimension_, "layerSettings"), "Resources");
        auto &value = clone(prototype);
        const auto &deposits = field(prototype, "settings");
        const auto &depositPrototype = *deposits.children.at(1);
        Entries entries;
        for (const auto &deposit : settings.deposits) {
            const Object *material = nullptr;
            for (const auto *candidate : type("materials").children) {
                const auto *identity = candidate->get("identity");
                const auto *name = identity ? identity->get("name") : candidate->get("name");
                if (name && name->text == deposit.material) { material = candidate; break; }
            }
            if (!material) {
                throw std::runtime_error(QStringLiteral("The Java writer has no resource material definition for %1.")
                    .arg(deposit.material).toStdString());
            }
            auto &item = clone(depositPrototype);
            item.fields["material"] = material;
            item.scalars["minLevel"] = deposit.minY;
            item.scalars["maxLevel"] = deposit.maxY;
            item.scalars["chance"] = deposit.chance;
            item.scalars["seedOffset"] = deposit.seedOffset;
            entries.emplace_back(material, &item);
        }
        value.scalars["minimumLevel"] = settings.resourceMinimum;
        value.fields["settings"] = &hashMap(deposits, std::move(entries));
        return &value;
    }

    const Object &namedEntryByLayer(const Object &map, const QString &name) const {
        for (std::size_t i = 0; i + 1 < map.children.size(); i += 2) {
            if (map.children[i] && map.children[i]->descriptor->text.section('.', -1) == name) {
                return *map.children[i + 1];
            }
        }
        throw std::runtime_error("Missing export settings from the Java project schema.");
    }

    Object &caveSettings(const QString &name, const CaveLayerSettings &settings) {
        auto &result = clone(type(name + "Settings"));
        result.scalars["floodWithLava"] = settings.floodWithLava;
        result.scalars["surfaceBreaking"] = settings.surfaceBreaking;
        result.scalars["leaveWater"] = settings.leaveWater;
        if (result.scalars.contains("glassCeiling")) { result.scalars["glassCeiling"] = settings.glassCeiling; }
        result.scalars["minimumLevel"] = settings.minimumY;
        result.scalars["maximumLevel"] = settings.maximumY;
        result.scalars["waterLevel"] = settings.waterLevel;
        result.scalars[name + "EverywhereLevel"] = settings.minimumIntensity;
        auto &decoration = clone(type("decorationSettings"));
        const auto &enabled = field(decoration, "enabledDecorations");
        Entries entries;
        const auto addDecoration = [&](const Object *key, const CaveLayerSettings::ElevationRange &range) {
            const Object *value = nullptr;
            if (range != CaveLayerSettings::ElevationRange{}) {
                QByteArray encoded(8, Qt::Uninitialized);
                qToBigEndian<qint32>(range.bottom, encoded.data());
                qToBigEndian<qint32>(range.top, encoded.data() + 4);
                value = &array(type("decorationRange"), std::move(encoded));
            }
            entries.emplace_back(key, value);
        };
        for (std::size_t i = 0; i < enabled.children.size(); i += 2) {
            const auto *key = enabled.children[i];
            const auto &range = key->text == "BROWN_MUSHROOM" ? settings.mushrooms : settings.lichen;
            if (range) { addDecoration(key, *range); }
        }
        if (settings.dripstone || settings.lush) {
            Entries noises;
            const auto addPatch = [&](const std::optional<CaveLayerSettings::Patch> &patch, const QString &prototype) {
                if (!patch) { return; }
                if (!patch->valid()) { throw std::runtime_error("Invalid cave patch settings."); }
                const auto &noiseSettings = field(type(prototype), "noiseSettingsMap");
                const auto *key = noiseSettings.children.at(0);
                auto &noise = clone(*noiseSettings.children.at(1));
                noise.scalars["range"] = patch->noise.range;
                noise.scalars["roughness"] = patch->noise.roughness;
                noise.scalars["scale"] = std::bit_cast<quint32>(patch->noise.scale);
                noise.scalars["seed"] = patch->noise.seed;
                noises.emplace_back(key, &noise);
                addDecoration(key, patch->elevations);
            };
            addPatch(settings.dripstone, "dripstoneSettings");
            addPatch(settings.lush, "lushCaveSettings");
            decoration.fields["noiseSettingsMap"] = &hashMap(field(type("dripstoneSettings"), "noiseSettingsMap"), std::move(noises));
        }
        decoration.fields["enabledDecorations"] = &hashMap(enabled, std::move(entries));
        result.fields["decorationSettings"] = &decoration;
        return result;
    }

    Object &factoryTheme(const TileFactorySettings &settings, qint64 seed, int minimum, int maximum) {
        auto &theme = clone(field(type("noiseFactory"), "theme"));
        const int water = std::clamp(settings.waterLevel, minimum, maximum - 1);
        theme.scalars["seed"] = seed;
        theme.scalars["waterHeight"] = water;
        theme.scalars["minHeight"] = minimum;
        theme.scalars["maxHeight"] = maximum;
        theme.scalars["beaches"] = settings.beaches;
        theme.scalars["randomise"] = settings.shape == TileFactorySettings::Shape::Noise;

        const float factor = std::min(maximum, 320) / 128.0f;
        const std::array levels{minimum - 1, water + int(32 * factor), water + int(48 * factor), water + int(80 * factor)};
        const std::array materials{settings.topTerrain, Terrain::CoarseDirt, Terrain::StoneMix, Terrain::Snow};
        auto &ranges = clone(field(theme, "terrainRanges"));
        QByteArray size(4, Qt::Uninitialized);
        qToBigEndian<quint32>(levels.size(), size.data());
        ranges.annotations = {{.block = std::move(size)}};
        ranges.children.clear();
        std::array<const Object *, 4> terrains{};
        for (std::size_t i = 0; i < levels.size(); ++i) {
            const auto &level = integer(levels[i]);
            terrains[i] = &constant("terrain", javaTerrainName(materials[i]));
            ranges.annotations.push_back({.object = &level});
            ranges.annotations.push_back({.object = terrains[i]});
            ranges.children.insert(ranges.children.end(), {&level, terrains[i]});
        }
        theme.fields["terrainRanges"] = &ranges;
        auto &table = clone(field(theme, "terrainRangesTable"));
        table.children.clear();
        for (int y = minimum; y < maximum; ++y) {
            const auto entry = std::lower_bound(levels.begin(), levels.end(), y) - levels.begin() - 1;
            table.children.push_back(terrains[entry]);
        }
        theme.fields["terrainRangesTable"] = &table;

        const int frostHeight = water + int(64 * factor);
        const int start = frostHeight > minimum ? std::max(frostHeight - 2, minimum) : minimum;
        const int fullStart = frostHeight > minimum ? frostHeight + 2 : minimum;
        const int end = maximum - 1;
        const auto &layerMap = field(theme, "layerMap");
        auto &filter = clone(*layerMap.children.at(0));
        filter.scalars["start"] = start;
        filter.scalars["fullStart"] = fullStart;
        filter.scalars["fullEnd"] = end;
        filter.scalars["end"] = end;
        filter.scalars["startHeight"] = frostHeight;
        filter.scalars["stopHeight"] = maximum;
        const auto &frost = layer("Frost");
        theme.fields["layerMap"] = &hashMap(layerMap, {{&filter, &frost}});

        auto &layerCache = clone(field(theme, "bitLayerCache"));
        layerCache.children = {&frost};
        theme.fields["bitLayerCache"] = &layerCache;
        auto &levelCache = clone(field(theme, "bitLayerLevelCache"));
        QByteArray values((maximum - minimum) * 4, Qt::Uninitialized);
        for (int y = minimum; y < maximum; ++y) {
            qToBigEndian<qint32>(javaHeightFilterLevel(y, start, fullStart, end, end), values.data() + (y - minimum) * 4);
        }
        levelCache.children = {&array(*levelCache.children.at(0), std::move(values))};
        theme.fields["bitLayerLevelCache"] = &levelCache;
        return theme;
    }

    Object &authoredFactory(const TileFactorySettings &settings, qint64 seed, int minimum, int maximum) {
        if (!isValidTileFactory(settings)) { throw std::runtime_error("Invalid WorldPainter tile factory settings."); }
        const bool flat = settings.shape == TileFactorySettings::Shape::Flat;
        auto &factory = clone(flat ? field(*dimension_, "tileFactory") : type("noiseFactory"));
        factory.scalars["seed"] = seed;
        factory.scalars["minHeight"] = minimum;
        factory.scalars["maxHeight"] = maximum;
        factory.scalars["floodWithLava"] = settings.floodWithLava;
        factory.fields["theme"] = &factoryTheme(settings, seed, minimum, maximum);

        auto &height = clone(field(factory, "heightMap"));
        factory.fields["heightMap"] = &height;
        if (flat) {
            height.scalars["dHeight"] = std::bit_cast<qint64>(double(settings.baseHeight));
            height.scalars["seed"] = seed;
            return factory;
        }
        auto &children = clone(field(height, "children"));
        auto &base = clone(*children.children.at(0));
        auto &noise = clone(*children.children.at(1));
        base.scalars["dHeight"] = std::bit_cast<qint64>(double(settings.baseHeight));
        base.scalars["seed"] = seed;
        noise.scalars["seed"] = seed;
        noise.scalars["dHeight"] = std::bit_cast<qint64>(double(settings.range));
        noise.scalars["scale"] = std::bit_cast<qint64>(settings.scale);
        base.fields["parent"] = &height;
        noise.fields["parent"] = &height;
        children.children = {&base, &noise};
        height.fields["children"] = &children;
        height.fields["indices"] = &clone(field(height, "indices"));
        height.fields["roles"] = &clone(field(height, "roles"));

        auto &perlin = clone(field(noise, "perlinNoise"));
        perlin.scalars["seed"] = seed;
        auto &fastPerlin = clone(field(perlin, "fastPerlin"));
        const auto pairs = PerlinNoise(seed).permutationPairs();
        QByteArray bytes(pairs.size() * 2, Qt::Uninitialized);
        for (std::size_t i = 0; i < pairs.size(); ++i) { qToBigEndian(pairs[i], bytes.data() + i * 2); }
        fastPerlin.fields["permPair"] = &array(field(fastPerlin, "permPair"), std::move(bytes));
        perlin.fields["fastPerlin"] = &fastPerlin;
        noise.fields["perlinNoise"] = &perlin;
        return factory;
    }

    Object &tileFactory(const World &world, DimensionKey key, qint64 seed, int minimum, int maximum) {
        if (world.tileFactory) { return authoredFactory(*world.tileFactory, seed, minimum, maximum); }
        const auto &prototype = key.id == Overworld.id ?
            (world.flatFactoryHeight ? field(*dimension_, "tileFactory") : type("noiseFactory")) : type("shortFactory");
        auto &factory = clone(prototype);
        factory.scalars["seed"] = seed;
        auto &theme = clone(field(prototype, "theme"));
        theme.scalars["waterHeight"] = std::clamp(world.seaLevel, minimum, maximum - 1);
        factory.fields["theme"] = &theme;
        if (world.flatFactoryHeight || key.id != Overworld.id) {
            auto &height = clone(field(prototype, "heightMap"));
            height.scalars["dHeight"] = std::bit_cast<qint64>(double(world.flatFactoryHeight.value_or(58)));
            factory.fields["heightMap"] = &height;
        }
        return factory;
    }

    Object &makeDimension(DimensionKey key, const World &world, const Object &root, JavaRandom &identities) {
        if (key.id < Overworld.id || key.id > End.id || world.bounds.isEmpty() ||
            world.bounds.width() > MaxExtent || world.bounds.height() > MaxExtent ||
            world.cells.size() != qsizetype(world.bounds.width()) * world.bounds.height()) {
            throw std::runtime_error("The Java project contains an unsupported dimension or invalid terrain bounds.");
        }
        // Explicit build limits (Change height), otherwise the standard ones: an Overworld whose heights start at 0
        // (a project for Minecraft 1.17 or earlier) keeps 0 to 256.
        const bool legacyOverworld = key.id == Overworld.id && !world.maxHeight && world.heightMapBase == 0;
        const int minimum = world.maxHeight ? world.heightMapBase : key.id == Overworld.id && !legacyOverworld ? MinY : 0;
        const int maximum = world.maxHeight ? world.maxHeight : key.id == Overworld.id && !legacyOverworld ? MaxY + 1 : 256;
        const auto settings = world.surfaceSettings.value_or(SurfaceSettings{.terrainSeed = world.seed});
        auto &dimension = clone(*dimension_);
        dimension.fields["world"] = &root;
        dimension.fields["name"] = key == Overworld ? dimension_->get("name") : &string(dimensionName(key));
        dimension.scalars["seed"] = settings.terrainSeed;
        dimension.scalars["minecraftSeed"] = world.seed;
        dimension.scalars["minHeight"] = minimum;
        dimension.scalars["maxHeight"] = maximum;
        dimension.scalars["ceilingHeight"] = world.ceilingHeight.value_or(maximum);
        dimension.scalars["scale"] = std::bit_cast<quint32>(key.role == DimensionKey::Role::Master ? 16.0f : 1.0f);
        dimension.scalars["topLayerMinDepth"] = settings.minimumTopDepth;
        dimension.scalars["topLayerVariation"] = settings.topDepthVariation;
        dimension.scalars["coverSteepTerrain"] = settings.coverSteepTerrain;
        dimension.scalars["bottomless"] = settings.bottomless;
        if (settings.undergroundBiome) {
            dimension.fields["undergroundBiome"] = &integer(javaBiomeId(*settings.undergroundBiome));
        }
        dimension.fields["subsurfaceMaterial"] = &constant("terrain", javaTerrainName(settings.subsurface.value_or(Terrain::Stone)));
        dimension.fields["topLayerAnchor"] = &constant("layerAnchors", settings.topLayersFollowTerrain ? "TERRAIN" : "BEDROCK");
        dimension.fields["subsurfaceLayerAnchor"] = &constant("layerAnchors", settings.subsurfaceLayersFollowTerrain ? "TERRAIN" : "BEDROCK");
        auto &id = clone(field(*dimension_, "id"));
        id.scalars["mostSigBits"] = qint64((quint64(identities.nextLong()) & 0xffffffffffff0fffULL) | 0x4000);
        id.scalars["leastSigBits"] = qint64((quint64(identities.nextLong()) & 0x3fffffffffffffffULL) | 0x8000000000000000ULL);
        dimension.fields["id"] = &id;
        auto &anchor = clone(field(*dimension_, "anchor"));
        static constexpr const char *roles[]{"DETAIL", "MASTER", "CAVE_FLOOR", "FLOATING_FLOOR"};
        anchor.fields["role"] = &constant("roles", QLatin1String(roles[int(key.role)]));
        anchor.scalars["dim"] = key.id;
        anchor.scalars["id"] = key.layer;
        anchor.scalars["invert"] = key.inverted;
        dimension.fields["anchor"] = &anchor;

        if (key.role == DimensionKey::Role::Detail) {
            const auto *generator = key.id == Nether.id ? &type("netherGenerator") :
                key.id == End.id ? &type("endGenerator") : dimension_->get("generator");
            auto &value = clone(*generator);
            value.scalars["seed"] = world.seed;
            if (key == Overworld && overworldGenerator_ != WorldOptions::Generator::Default &&
                overworldGenerator_ != WorldOptions::Generator::LargeBiomes && overworldGenerator_ != WorldOptions::Generator::Amplified) {
                throw std::runtime_error("New Java projects support the Default, Large Biomes and Amplified generators only.");
            }
            if (key == Overworld && overworldGenerator_ != WorldOptions::Generator::Default) {
                // SeededGenerator.type: the Generator enum constant.
                if (const auto *kind = value.get("type")) {
                    auto &constant = clone(*kind);
                    constant.text = overworldGenerator_ == WorldOptions::Generator::LargeBiomes ? "LARGE_BIOMES" : "AMPLIFIED";
                    constant.enumName = &string(constant.text);
                    value.fields["type"] = &constant;
                }
            }
            dimension.fields["generator"] = &value;
        } else {
            dimension.fields["generator"] = nullptr;
        }
        dimension.fields["tileFactory"] = &tileFactory(world, key, settings.terrainSeed, minimum, maximum);

        static constexpr const char *borders[]{"", "VOID", "WATER", "LAVA", "BARRIER", "ENDLESS_VOID", "ENDLESS_WATER",
                                                "ENDLESS_LAVA", "ENDLESS_BARRIER"};
        const auto wall = [&](DimensionEdges::Boundary kind) -> const Object * {
            if (kind == DimensionEdges::Boundary::None) { return nullptr; }
            return &constant("walls", kind == DimensionEdges::Boundary::Bedrock ? "BEDROCK" : "BARIER");
        };
        dimension.fields["border"] = world.edges.border == DimensionEdges::Border::None ? nullptr :
            &constant("borders", QLatin1String(borders[int(world.edges.border)]));
        dimension.scalars["borderLevel"] = world.edges.level;
        dimension.scalars["borderSize"] = world.edges.width;
        dimension.fields["wallType"] = wall(world.edges.wall);
        dimension.fields["roofType"] = wall(world.edges.roof);
        dimension.scalars["overlayEnabled"] = world.showOverlays;
        dimension.scalars["populate"] = world.populate;
        dimension.fields["customBiomes"] = customBiomes(world.customBiomes);
        std::vector<const Object *> overlays;
        for (const auto &overlay : world.overlays) {
            auto &entry = clone(type("overlay"));
            auto &file = clone(field(entry, "file"));
            file.fields["path"] = &string(overlay.path);
            entry.fields["file"] = &file;
            entry.scalars["enabled"] = overlay.visible;
            entry.scalars["offsetX"] = overlay.origin.x();
            entry.scalars["offsetY"] = overlay.origin.y();
            entry.scalars["scale"] = std::bit_cast<quint32>(overlay.scale);
            entry.scalars["transparency"] = std::bit_cast<quint32>(1.0f - overlay.opacity);
            overlays.push_back(&entry);
        }
        dimension.fields["overlays"] = &list(type("overlays"), overlays);

        Entries layerSettings;
        if (const auto *resources = resourceSettings(settings)) { layerSettings.emplace_back(&layer("Resources"), resources); }
        for (const auto &[name, caves] : {std::pair{"caverns", &world.cavernSettings}, {"chasms", &world.chasmSettings}, {"caves", &world.caveSettings}}) {
            if (!*caves) { continue; }
            auto layerName = QString::fromLatin1(name);
            layerName[0] = layerName.front().toUpper();
            layerSettings.emplace_back(&layer(layerName), &caveSettings(QLatin1String(name), caves->value()));
        }
        if (world.frostSettings) {
            auto &frost = clone(type("frostSettings"));
            frost.scalars["mode"] = int(world.frostSettings->mode);
            frost.scalars["frostEverywhere"] = world.frostSettings->everywhere;
            frost.scalars["snowUnderTrees"] = world.frostSettings->underTrees;
            layerSettings.emplace_back(&layer("Frost"), &frost);
        }
        if (world.annotationSettings) { layerSettings.emplace_back(&layer("Annotations"), &annotationSettings(*world.annotationSettings)); }
        for (int i = 0; i < int(TreeLayers.size()); ++i) {
            if (!world.treeSettings[i]) { continue; }
            auto &value = treeLayerSettings(i, *world.treeSettings[i]);
            layerSettings.emplace_back(value.get("layer"), &value);
        }
        dimension.fields["layerSettings"] = &hashMap(field(*dimension_, "layerSettings"), std::move(layerSettings));
        dimension.fields["exportSettings"] = world.exportSettings ? &javaExportSettings(*world.exportSettings) : nullptr;

        QMap<QString, const Object *> covers;
        std::vector<const Object *> customLayers;
        for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
            const auto *definition = &groundCover(it.key(), it->settings, world.customTerrain);
            covers.insert(it.key(), definition);
            customLayers.push_back(definition);
        }
        for (auto it = world.plantLayers.cbegin(); it != world.plantLayers.cend(); ++it) {
            const auto *definition = &plantLayer(it.key(), it.value());
            covers.insert(it.key(), definition);
            customLayers.push_back(definition);
        }
        for (auto it = world.tunnelLayers.cbegin(); it != world.tunnelLayers.cend(); ++it) {
            const auto *definition = &tunnelLayer(it.key(), it.value(), world.customTerrain);
            covers.insert(it.key(), definition);
            customLayers.push_back(definition);
        }
        QMap<QString, const Object *> pockets;
        for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
            const auto *definition = &undergroundPockets(it.key(), it.value(), world.customTerrain);
            pockets.insert(it.key(), definition);
            customLayers.push_back(definition);
        }
        QMap<QString, const Object *> objects;
        for (auto it = world.objectLayers.cbegin(); it != world.objectLayers.cend(); ++it) {
            const auto *definition = &objectLayer(it.key(), it.value());
            objects.insert(it.key(), definition);
            customLayers.push_back(definition);
        }
        QMap<QString, Object *> combined;
        for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
            auto *definition = &combinedLayer(it.key(), it.value(), world);
            combined.insert(it.key(), definition);
            customLayers.push_back(definition);
        }
        for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
            Entries entries;
            for (const auto &component : it->components) {
                const Object *key = combined.value(component.id);
                if (!key) { key = covers.value(component.id); }
                if (!key) { key = pockets.value(component.id); }
                if (!key) { key = objects.value(component.id); }
                if (!key) { key = &layer(combinedBuiltinClass(component.id)); }
                entries.emplace_back(key, &floating(component.factor));
            }
            bindComponents(*combined.value(it.key()), clone(type("overlays")), clone(field(*dimension_, "layerSettings")), std::move(entries));
        }
        if (!customLayers.empty()) { dimension.fields["customLayers"] = &list(type("overlays"), customLayers); }

        Entries tiles;
        QRect tileBounds;
        for (int z = world.bounds.top() >> 7; z <= world.bounds.bottom() >> 7; ++z) {
            for (int x = world.bounds.left() >> 7; x <= world.bounds.right() >> 7; ++x) {
                if (const auto *value = tile(world, x, z, minimum, maximum, covers, pockets, combined, objects)) {
                    tiles.emplace_back(&point({x, z}), value);
                    tileBounds |= QRect(x, z, 1, 1);
                }
            }
        }
        if (tiles.empty()) { throw std::runtime_error("A Java dimension must contain at least one tile."); }
        dimension.scalars["lowestX"] = tileBounds.left();
        dimension.scalars["highestX"] = tileBounds.right();
        dimension.scalars["lowestY"] = tileBounds.top();
        dimension.scalars["highestY"] = tileBounds.bottom();
        dimension.fields["tiles"] = &hashMap(field(*dimension_, "tiles"), std::move(tiles));
        return dimension;
    }

    java::Stream schema_;
    std::vector<std::unique_ptr<java::Stream>> foreign_;
    std::vector<std::pair<TerrainMaterial, const Object *>> materials_;
    QHash<QUuid, std::pair<CustomTerrain, const Object *>> layerMaterials_;
    QMap<QUuid, std::pair<CustomTerrain, const Object *>> mixes_;
    qint64 time_;
    const Object *metadata_ = nullptr;
    const Object *world_ = nullptr;
    const Object *types_ = nullptr;
    const Object *dimension_ = nullptr;
    const Object *tallTile_ = nullptr;
};

bool sameDescriptor(const Object &left, const Object &right) {
    if (left.serialVersion != right.serialVersion || left.flags != right.flags || left.definitions.size() != right.definitions.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.definitions.size(); ++i) {
        const auto &a = left.definitions[i], &b = right.definitions[i];
        if (a.type != b.type || a.name != b.name || (a.signature && (!b.signature || a.signature->text != b.signature->text))) {
            return false;
        }
    }
    return true;
}

class ProjectEditor {
public:
    explicit ProjectEditor(java::Stream &target) : target_(target), builder_(projectSchema(), 0) {
        defaultPaletteSource_ = builder_.type("groundCover").get("palette");
        for (const auto &value : target_.objects) {
            if (value->kind == Object::Kind::Descriptor) {
                descriptors_.emplace(value->text, value.get());
                for (const auto &definition : value->definitions) {
                    if (definition.signature) { signatures_.try_emplace(definition.signature->text, definition.signature); }
                }
            }
            if (value->kind == Object::Kind::Instance &&
                value->descriptor->text.startsWith("org.pepsoft.worldpainter.layers.")) {
                existingLayers_.try_emplace(value->descriptor->text.section('.', -1), value.get());
                if (const auto *palette = value->get("palette"); !defaultPalette_ && palette && palette->text == u"Custom Layers") {
                    defaultPalette_ = palette;
                }
                if (value->is(GroundCoverClass)) {
                    if (const auto *id = value->get("id")) { existingGroundCover_.try_emplace(id->text, value.get()); }
                    else if (const auto *name = value->get("name")) { existingGroundCover_.try_emplace(name->text, value.get()); }
                } else if (value->is(UndergroundPocketsClass)) {
                    if (const auto *id = value->get("id")) { existingPockets_.try_emplace(id->text, value.get()); }
                    else if (const auto *name = value->get("name")) { existingPockets_.try_emplace(name->text, value.get()); }
                } else if (value->is(CombinedLayerClass)) {
                    if (const auto *id = value->get("id")) { existingCombined_.try_emplace(id->text, value.get()); }
                    else if (const auto *name = value->get("name")) { existingCombined_.try_emplace(name->text, value.get()); }
                }
            }
            if (value->kind == Object::Kind::Enum) {
                existingEnums_.try_emplace(std::pair{value->descriptor->text, value->text}, value.get());
            }
            if (value->is("org.pepsoft.minecraft.Material")) {
                existingMaterials_.emplace_back(readJavaMaterial(*value), value.get());
            }
        }
    }

    // World2.dataPacks of an existing project: null for none.
    void setDataPacks(const Object &root, const QStringList &paths) {
        auto &world = const_cast<Object &>(root);
        world.fields["dataPacks"] = paths.isEmpty() ? nullptr : transplant(&builder_.dataPacks(paths));
    }

    void put(JavaTileLayerBuffer buffer) {
        auto &map = edit(field(*buffer.tile, buffer.bitLayer ? "bitLayerData" : "layerData"));
        if (!map.is("java.util.HashMap") || map.children.size() % 2 != 0) {
            throw std::runtime_error("This Java tile uses an unsupported layer map.");
        }
        Entries entries;
        bool removed = false;
        for (std::size_t i = 0; i < map.children.size(); i += 2) {
            const auto *key = map.children[i];
            const auto *value = map.children[i + 1];
            if (buffer.custom ? isCustomLayer(key, buffer.layer, buffer.bitLayer) :
                                key && key->descriptor && key->descriptor->text.section('.', -1) == buffer.layer) {
                if (buffer.remove) { removed = true; continue; }
                if (!value) { continue; }
                auto &array = edit(buffer.bitLayer ? field(*value, "bits") : *value);
                array.arrayBytes = std::move(buffer.bytes);
                return;
            }
            entries.emplace_back(key, value);
        }
        if (buffer.remove) {
            if (removed) { setHashMap(map, std::move(entries)); }
            return;
        }
        const auto *custom = buffer.custom ? findCustomLayer(buffer.dimension, buffer.layer, buffer.bitLayer) : nullptr;
        if (buffer.custom && !custom) { throw std::runtime_error("The Java custom layer definition is missing."); }
        const auto &key = custom ? *custom : layer(buffer.layer);
        auto &array = target_.create(Object::Kind::Array);
        array.arrayBytes = std::move(buffer.bytes);
        if (buffer.bitLayer) {
            const auto &prototype = builder_.type("bitBuffer");
            auto &bitset = target_.create(Object::Kind::Instance);
            bitset.descriptor = transplant(prototype.descriptor);
            array.descriptor = transplant(field(prototype, "bits").descriptor);
            bitset.fields["bits"] = &array;
            entries.emplace_back(&key, &bitset);
        } else {
            array.descriptor = field(*buffer.tile, "terrain").descriptor;
            entries.emplace_back(&key, &array);
        }
        setHashMap(map, std::move(entries));
    }

    void updateCustomLayer(const JavaCustomLayerEdit &update) {
        auto &dimension = edit(*update.dimension);
        const auto *cover = std::get_if<std::optional<GroundCoverSettings>>(&update.original);
        const auto *plants = std::get_if<std::optional<PlantLayer>>(&update.original);
        const auto *objectLayer = std::get_if<std::optional<CustomObjectLayer>>(&update.original);
        const bool bitLayer = cover != nullptr || plants != nullptr;
        const auto *original = findCustomLayer(&dimension, update.id, bitLayer);
        const Object *replacement = nullptr;
        if (objectLayer) {
            const auto edited = update.world->objectLayers.constFind(update.id);
            if (edited != update.world->objectLayers.cend()) { replacement = transplant(&builder_.objectLayer(update.id, edited.value())); }
        } else if (plants) {
            const auto edited = update.world->plantLayers.constFind(update.id);
            if (edited != update.world->plantLayers.cend()) { replacement = transplant(&builder_.plantLayer(update.id, edited.value())); }
        } else if (cover) {
            const auto edited = update.world->groundCover.constFind(update.id);
            if (edited != update.world->groundCover.cend()) {
                const auto &source = builder_.groundCover(update.id, edited->settings, update.world->customTerrain);
                replacement = original && *cover ? &editGroundCover(*original, source, **cover, edited->settings) : transplant(&source);
            }
        } else {
            const auto &pockets = std::get<std::optional<UndergroundPockets>>(update.original);
            const auto edited = update.world->undergroundPockets.constFind(update.id);
            if (edited != update.world->undergroundPockets.cend()) {
                const auto &source = builder_.undergroundPockets(update.id, edited.value(), update.world->customTerrain);
                replacement = original && pockets ? &editUndergroundPockets(*original, source, *pockets, edited.value()) : transplant(&source);
            }
        }
        const auto *existing = dimension.get("customLayers");
        auto layers = existing ? existing->children : std::vector<const Object *>{};
        const auto entry = std::find_if(layers.begin(), layers.end(), [&](const auto *layer) { return isCustomLayer(layer, update.id, bitLayer); });
        if (entry != layers.end()) {
            if (replacement) { *entry = replacement; }
            else { layers.erase(entry); }
        } else if (replacement) {
            layers.push_back(replacement);
        }
        if (existing || replacement) {
            const auto *prototype = transplant(&builder_.type("overlays"));
            auto &list = target_.create(Object::Kind::Instance);
            list = existing && existing->is("java.util.ArrayList") ? *existing : *prototype;
            setArrayList(list, layers);
            dimension.fields["customLayers"] = &list;
        }
        if (!original) { return; }
        for (const auto &[position, tile] : mapEntries(field(dimension, "tiles"))) {
            const auto *bits = tile->get(bitLayer ? "bitLayerData" : "layerData");
            if (!bits) { continue; }
            auto entries = mapEntries(*bits);
            const auto match = std::find_if(entries.begin(), entries.end(), [&](const auto &pair) { return isCustomLayer(pair.first, update.id, bitLayer); });
            if (match == entries.end()) { continue; }
            if (replacement) { match->first = replacement; }
            else { entries.erase(match); }
            setHashMap(edit(*bits), std::move(entries));
        }
    }

    void updateCombinedLayers(const JavaCombinedLayerEdit &update) {
        auto &dimension = edit(*update.dimension);
        const auto *custom = dimension.get("customLayers");
        auto palette = custom ? custom->children : std::vector<const Object *>{};
        QMap<QString, Object *> changed;
        bool paletteChanged = false;
        for (auto it = update.original.cbegin(); it != update.original.cend(); ++it) {
            const auto *original = it.value() ? findCustomLayer(&dimension, it.key(), false) : nullptr;
            const auto after = update.world->combinedLayers.constFind(it.key());
            if (after == update.world->combinedLayers.cend()) {
                if (original) { paletteChanged |= std::erase(palette, original) != 0; }
                continue;
            }
            const auto &source = builder_.combinedLayer(it.key(), after.value(), *update.world);
            if (!original) {
                auto *created = &edit(*transplant(&source));
                changed.insert(it.key(), created);
                palette.push_back(created);
                paletteChanged = true;
                continue;
            }
            const auto &before = it->value();
            auto &target = edit(*original);
            const auto setField = [&](const char *name, bool edited) {
                if (edited) { target.fields[name] = transplant(source.get(name)); }
            };
            setField("name", before.name != after->name);
            setField("description", before.description != after->description || before.description.isNull() != after->description.isNull());
            setField("palette", before.palette != after->palette || before.palette.isNull() != after->palette.isNull());
            setField("terrain", before.terrain != after->terrain);
            if (before.color != after->color) {
                target.fields["storedIcon"] = nullptr;
                target.fields["storedPattern"] = nullptr;
            }
            for (const char *scalar : {"version", "biome", "colour", "opacity", "hide", "export", "applyTerrainAndBiomeOnExport",
                                       "customTerrainPresent"}) {
                target.scalars[scalar] = source.number(scalar);
            }
            std::erase_if(target.annotations, [&](const auto &part) { return part.declaringClass == target.descriptor; });
            for (const auto &part : source.annotations) {
                target.annotations.push_back({.object = transplant(part.object), .declaringClass = target.descriptor});
            }
            if (before.components != after->components) { changed.insert(it.key(), &target); }
        }
        if (paletteChanged) {
            const auto *prototype = transplant(&builder_.type("overlays"));
            auto &list = target_.create(Object::Kind::Instance);
            list = custom && custom->is("java.util.ArrayList") ? *custom : *prototype;
            setArrayList(list, palette);
            dimension.fields["customLayers"] = &list;
        }
        for (auto it = changed.cbegin(); it != changed.cend(); ++it) {
            const auto &definition = update.world->combinedLayers.constFind(it.key()).value();
            Entries entries;
            for (const auto &component : definition.components) {
                const Object *key = changed.value(component.id);
                if (!key) { key = findCustomLayer(&dimension, component.id, component.size == CombinedLayer::Component::Size::Bit); }
                if (!key) {
                    if (const auto *existing = it.value()->get("layers")) {
                        for (const auto *candidate : existing->children) {
                            const auto *id = candidate ? candidate->get("id") : nullptr;
                            if (id && id->text == component.id) { key = candidate; break; }
                        }
                    }
                }
                if (!key) { key = &layer(combinedBuiltinClass(component.id)); }
                entries.emplace_back(key, transplant(&builder_.floating(component.factor)));
            }
            auto &components = target_.create(Object::Kind::Instance);
            components = *transplant(&builder_.type("overlays"));
            auto &factors = target_.create(Object::Kind::Instance);
            factors = *transplant(&field(*builder_.dimension_, "layerSettings"));
            ProjectWriter::bindComponents(*it.value(), components, factors, std::move(entries));
        }
    }

    void resize(const JavaTileMapEdit &update) {
        const auto &dimension = *update.dimension;
        auto &map = edit(field(dimension, "tiles"));
        auto tiles = mapEntries(map);
        const auto matchesBounds = [&](const Object &tile) {
            const QPoint origin(int(tile.number("x")) * TileSize, int(tile.number("y")) * TileSize);
            return update.world->bounds.intersects(QRect(origin, QSize(TileSize, TileSize)));
        };
        const auto originalCount = tiles.size();
        std::erase_if(tiles, [&](const auto &entry) {
            return entry.second && entry.second->is("org.pepsoft.worldpainter.Tile") && !matchesBounds(*entry.second);
        });
        if (tiles.size() == originalCount && update.addedTiles.empty()) { return; }
        const auto prototype = std::find_if(map.children.cbegin(), map.children.cend(), [](const auto *value) {
            return value && value->is("org.pepsoft.worldpainter.Tile");
        });
        if (prototype == map.children.cend()) { throw std::runtime_error("The Java dimension has no tile prototype."); }
        const int minimum = dimension.number("minHeight", (*prototype)->number("minHeight"));
        const int maximum = dimension.number("maxHeight", (*prototype)->number("maxHeight", 128));
        if (maximum <= minimum || maximum - minimum > 65536) {
            throw std::runtime_error("This Java dimension has an invalid build height.");
        }
        for (const QPoint coord : update.addedTiles) {
            const auto *tile = builder_.tile(*update.world, coord.x(), coord.y(), minimum, maximum);
            if (!tile) { continue; }
            const auto *added = transplant(tile);
            tiles.emplace_back(transplant(&builder_.point(coord)), added);
            const QPoint origin(coord.x() * TileSize, coord.y() * TileSize);
            for (auto layer = update.world->groundCover.cbegin(); layer != update.world->groundCover.cend(); ++layer) {
                if (layer->painted.isEmpty()) { continue; }
                TileMask mask(TileArea);
                for (int i = 0; i < TileArea; ++i) {
                    if (update.world->hasGroundCover(layer.value(), origin + QPoint(i % TileSize, i / TileSize))) { mask.set(i); }
                }
                if (mask.used) { put({added, layer.key(), true, mask.bytes(), true, &dimension}); }
            }
            for (auto layer = update.world->undergroundPockets.cbegin(); layer != update.world->undergroundPockets.cend(); ++layer) {
                auto nibbles = pocketsNibbles(*update.world, layer.value(), origin);
                if (!nibbles.isEmpty()) { put({added, layer.key(), false, std::move(nibbles), true, &dimension}); }
            }
            for (auto layer = update.world->combinedLayers.cbegin(); layer != update.world->combinedLayers.cend(); ++layer) {
                const auto paint = layer->tiles.constFind(origin);
                if (paint != layer->tiles.cend()) { put({added, layer.key(), false, *paint, true, &dimension}); }
            }
        }
        QRect bounds;
        for (const auto &[key, tile] : tiles) {
            if (tile && tile->is("org.pepsoft.worldpainter.Tile")) {
                bounds |= QRect(int(tile->number("x")), int(tile->number("y")), 1, 1);
            }
        }
        if (bounds.isEmpty()) { throw std::runtime_error("A Java dimension must contain at least one tile."); }
        if (bounds.width() * TileSize > MaxExtent || bounds.height() * TileSize > MaxExtent) {
            throw std::runtime_error("The resized Java tile grid exceeds the 4096-block import extent.");
        }
        auto &fields = edit(dimension).scalars;
        fields["lowestX"] = bounds.left();
        fields["highestX"] = bounds.right();
        fields["lowestY"] = bounds.top();
        fields["highestY"] = bounds.bottom();
        setHashMap(map, std::move(tiles));
    }

    void addDimensions(const Object &root, const std::vector<JavaNewDimension> &updates) {
        if (updates.empty()) { return; }
        auto &map = edit(field(root, "dimensionsByAnchor"));
        auto entries = mapEntries(map);
        transplanted_.emplace(&root, &root);
        JavaRandom identities(QDateTime::currentMSecsSinceEpoch());
        for (const auto &[key, world] : updates) {
            const auto *dimension = transplant(&builder_.makeDimension(key, *world, root, identities));
            if (dimension->number("minHeight") < root.number("minHeight", MinY) ||
                dimension->number("maxHeight") > root.number("maxheight", MaxY + 1)) {
                throw std::runtime_error("The added dimension's build height is outside the source Java project's range.");
            }
            entries.emplace_back(dimension->get("anchor"), dimension);
        }
        setHashMap(map, std::move(entries));
    }

    void setAnnotations(const JavaAnnotationEdit &update) {
        auto &map = edit(field(*update.dimension, "layerSettings"));
        auto entries = mapEntries(map);
        const auto previous = std::find_if(entries.begin(), entries.end(), [](const auto &item) {
            return item.first && item.first->is("org.pepsoft.worldpainter.layers.Annotations");
        });
        const auto &settings = *update.settings;
        if (previous != entries.end()) {
            if (settings && previous->second) {
                auto &value = edit(*previous->second);
                value.scalars["export"] = settings->exportAnnotations;
                value.scalars["defaultSize"] = settings->size;
                const auto *font = value.get("defaultFont");
                if (!font || font->text != settings->font) {
                    value.fields["defaultFont"] = settings->font.isNull() ? nullptr : transplant(&builder_.string(settings->font));
                }
            } else if (settings) {
                previous->second = transplant(&builder_.annotationSettings(*settings));
                setHashMap(map, std::move(entries));
            } else {
                entries.erase(previous);
                setHashMap(map, std::move(entries));
            }
        } else if (settings) {
            entries.emplace_back(&layer("Annotations"), transplant(&builder_.annotationSettings(*settings)));
            setHashMap(map, std::move(entries));
        }
    }

    // Dimension.transform: wrap the tile factory's height map in TransformingHeightMaps, as WorldPainter does when it
    // scales, rotates or shifts a dimension. The wrapped map becomes the wrapper's child and its parent.
    void addFactoryTransforms(const JavaFactoryTransformEdit &update) {
        const auto *factoryObject = update.dimension ? update.dimension->get("tileFactory") : nullptr;
        if (!factoryObject || !factoryObject->get("heightMap")) {
            throw std::runtime_error("This Java dimension's tile factory cannot be transformed.");
        }
        auto &factory = edit(*factoryObject);
        const Object *current = factory.get("heightMap");
        for (const auto &transform : *update.transforms) {
            auto &wrapper = builder_.clone(builder_.type(transform.translateOnly() ? "translatedHeightMap" : "transformingHeightMap"));
            auto &children = builder_.clone(field(wrapper, "children"));
            children.children = {nullptr};
            wrapper.fields["children"] = &children;
            wrapper.fields["parent"] = nullptr;
            wrapper.fields["name"] = nullptr;
            wrapper.scalars["seed"] = 0;
            wrapper.scalars["offsetX"] = transform.offsetX;
            wrapper.scalars["offsetY"] = transform.offsetY;
            wrapper.scalars["scaleX"] = std::bit_cast<qint32>(transform.scaleX);
            wrapper.scalars["scaleY"] = std::bit_cast<qint32>(transform.scaleY);
            wrapper.scalars["rotation"] = std::bit_cast<qint32>(transform.rotation);
            wrapper.scalars["translateOnly"] = transform.translateOnly();
            if (!transform.translateOnly()) {
                auto &affine = builder_.clone(field(wrapper, "transform"));
                const auto m = transform.matrix();
                const char *names[]{"m00", "m10", "m01", "m11", "m02", "m12"};
                for (int i = 0; i < 6; ++i) { affine.scalars[QString::fromLatin1(names[i])] = std::bit_cast<qint64>(m[i]); }
                wrapper.fields["transform"] = &affine;
            } else {
                wrapper.fields["transform"] = nullptr;
            }
            auto *placed = const_cast<Object *>(transplant(&wrapper));
            const_cast<Object *>(placed->get("children"))->children[0] = current;
            if (transform.copyName) { placed->fields["name"] = current->get("name"); }
            edit(*current).fields["parent"] = placed;
            current = placed;
        }
        factory.fields["heightMap"] = current;
    }

    void setPopulate(Object &dimension, bool populate) { edit(dimension).scalars["populate"] = populate; }

    void setCustomBiomes(Object &dimension, const QVector<CustomBiomeEntry> &entries) {
        const auto *value = builder_.customBiomes(entries);
        edit(dimension).fields["customBiomes"] = value ? transplant(value) : nullptr;
    }

    void setExportSettings(Object &dimension, const std::optional<DimensionExportSettings> &settings) {
        edit(dimension).fields["exportSettings"] = settings ? transplant(&builder_.javaExportSettings(*settings)) : nullptr;
    }

    void setTreeSettings(const JavaTreeSettingsEdit &update) {
        static constexpr const char *classes[]{"DeciduousForest", "PineForest", "SwampLand", "Jungle"};
        auto &map = edit(field(*update.dimension, "layerSettings"));
        auto entries = mapEntries(map);
        for (int i = 0; i < int(TreeLayers.size()); ++i) {
            const auto type = QStringLiteral("org.pepsoft.worldpainter.layers.") + QLatin1String(classes[i]);
            const auto previous = std::find_if(entries.begin(), entries.end(), [&](const auto &item) { return item.first && item.first->is(type); });
            const auto &desired = (*update.settings)[i];
            if (desired) {
                const auto *value = transplant(&builder_.treeLayerSettings(i, *desired));
                if (previous != entries.end()) { previous->second = value; }
                else { entries.emplace_back(&layer(QLatin1String(classes[i])), value); }
            } else if (previous != entries.end()) {
                entries.erase(previous);
            }
        }
        setHashMap(map, std::move(entries));
    }

    void setCavePatches(const JavaCavePatchEdit &update) {
        const auto layerName = QString::fromLatin1(name(update.layer));
        auto &map = edit(field(*update.dimension, "layerSettings"));
        auto entries = mapEntries(map);
        const auto previous = std::find_if(entries.begin(), entries.end(), [&](const auto &item) {
            return item.first && item.first->is(QStringLiteral("org.pepsoft.worldpainter.layers.") + layerName);
        });
        const auto &desired = builder_.caveSettings(layerName.toLower(), *update.settings);
        if (previous == entries.end()) {
            entries.emplace_back(&layer(layerName), transplant(&desired));
            setHashMap(map, std::move(entries));
            return;
        }
        if (!previous->second) {
            previous->second = transplant(&desired);
            setHashMap(map, std::move(entries));
            return;
        }
        auto &settings = edit(*previous->second);
        const auto &desiredDecoration = field(desired, "decorationSettings");
        const auto *prior = settings.get("decorationSettings");
        if (!prior) {
            settings.fields["decorationSettings"] = transplant(&desiredDecoration);
            return;
        }
        auto &decoration = edit(*prior);
        static constexpr std::array kinds{u"DRIPSTONE_CAVE_PATCHES", u"LUSH_CAVE_PATCHES"};
        for (const char *name : {"enabledDecorations", "noiseSettingsMap"}) {
            const auto &desiredMap = field(desiredDecoration, name);
            const auto *priorMap = decoration.get(name);
            if (!priorMap) {
                decoration.fields[name] = transplant(&desiredMap);
                continue;
            }
            auto &target = edit(*priorMap);
            auto settings = mapEntries(target);
            const auto desiredEntries = mapEntries(desiredMap);
            for (std::size_t i = 0; i < kinds.size(); ++i) {
                if (!update.changes[i]) { continue; }
                const auto key = [&](const auto &item) { return item.first && item.first->text == kinds[i]; };
                const auto incoming = std::find_if(desiredEntries.cbegin(), desiredEntries.cend(), key);
                const auto existing = std::find_if(settings.begin(), settings.end(), key);
                if (incoming != desiredEntries.cend()) {
                    const auto *value = transplant(incoming->second);
                    if (existing != settings.end()) { existing->second = value; }
                    else { settings.emplace_back(transplant(incoming->first), value); }
                } else if (existing != settings.end()) {
                    settings.erase(existing);
                }
            }
            setHashMap(target, std::move(settings));
        }
    }

    void updateCustomTerrain(const Object &root, const std::vector<JavaCustomTerrainEdit> &updates) {
        if (updates.empty()) { return; }
        const bool mixed = root.fields.contains("mixedMaterials");
        const char *name = mixed ? "mixedMaterials" : "customMaterials";
        const auto *existing = root.get(QLatin1String(name));
        if (!existing && !mixed) { throw std::runtime_error("This Java project format does not have a writable custom terrain array."); }
        auto &array = existing ? edit(*existing) : edit(*transplant(&field(*builder_.world_, "mixedMaterials")));
        array.children.resize(std::max(std::size_t(CustomTerrainCount), array.children.size()));
        for (const auto &[slot, definition] : updates) {
            auto &target = array.children.at(int(slot) - int(Terrain::CustomFirst));
            if (!definition) { target = nullptr; continue; }
            if (!mixed) {
                if (definition->mode != CustomTerrain::Mode::Simple || definition->rows.size() != 1) {
                    throw std::runtime_error("This historical Java project format stores single block materials only.");
                }
                target = transplant(&builder_.gameMaterial(definition->rows.front().material));
                continue;
            }
            const auto &source = builder_.mixedMaterial(slot, *definition);
            if (const auto mapped = transplanted_.find(&source); mapped != transplanted_.end()) {
                target = mapped->second;
                continue;
            }
            const auto &id = field(source, "id");
            const auto *originalId = target ? target->get("id") : nullptr;
            if (originalId && id.scalars == originalId->scalars) {
                transplanted_[&source] = target;
                transplanted_[&id] = originalId;
                auto &record = edit(*target);
                for (const auto &[fieldName, scalar] : source.scalars) { record.scalars[fieldName] = scalar; }
                for (const auto &[fieldName, value] : source.fields) { record.fields[fieldName] = transplant(value); }
            } else {
                target = transplant(&source);
            }
        }
        edit(root).fields[QLatin1String(name)] = &array;
    }

    void setTerrainLayers(const JavaTerrainLayerEdit &update) {
        const auto &settings = *update.settings;
        auto &dimension = edit(*update.dimension);
        const auto setField = [&](const char *name, const char *type, const QString &value, bool required) {
            const auto key = QLatin1String(name);
            if (dimension.fields.contains(key)) { dimension.fields[key] = transplant(&builder_.constant(QLatin1String(type), value)); }
            else if (required) { throw std::runtime_error("This historical Java dimension cannot store these terrain layer settings."); }
        };
        if (update.subsurfaceChanged) {
            setField("subsurfaceMaterial", "terrain", javaTerrainName(settings.subsurface.value_or(Terrain::Stone)), true);
        }
        setField("topLayerAnchor", "layerAnchors", settings.topLayersFollowTerrain ? "TERRAIN" : "BEDROCK", settings.topLayersFollowTerrain);
        setField("subsurfaceLayerAnchor", "layerAnchors", settings.subsurfaceLayersFollowTerrain ? "TERRAIN" : "BEDROCK",
                 settings.subsurfaceLayersFollowTerrain);
    }

private:
    static Object &edit(const Object &object) { return const_cast<Object &>(object); }

    const Object *findCustomLayer(const Object *dimension, const QString &id, bool bitLayer) const {
        if (const auto *layers = dimension ? dimension->get("customLayers") : nullptr) {
            const auto found = std::find_if(layers->children.cbegin(), layers->children.cend(), [&](const auto *layer) {
                return isCustomLayer(layer, id, bitLayer);
            });
            if (found != layers->children.cend()) { return *found; }
        }
        const auto &layers = bitLayer ? existingGroundCover_ : existingPockets_;
        const auto found = layers.find(id);
        if (found != layers.end()) { return found->second; }
        if (!bitLayer) {
            const auto combined = existingCombined_.find(id);
            if (combined != existingCombined_.end()) { return combined->second; }
        }
        return nullptr;
    }

    Object &editGroundCover(const Object &original, const Object &source, const GroundCoverSettings &before, const GroundCoverSettings &after) {
        auto &value = target_.create(Object::Kind::Instance);
        value = original;
        const auto setField = [&](const char *name, bool changed) {
            if (changed) { value.fields[name] = transplant(source.get(name)); }
        };
        setField("name", before.name != after.name);
        setField("description", groundCoverDescription(before) != groundCoverDescription(after));
        setField("palette", before.palette != after.palette || before.palette.isNull() != after.palette.isNull());
        setField("index", before.exportIndex != after.exportIndex);
        setField("paletteIndex", before.paletteIndex != after.paletteIndex);
        setField("storedIcon", before.icon != after.icon);
        setField("storedPattern", before.pattern != after.pattern);
        setField("edgeShape", before.edge != after.edge);
        setField("layerAnchor", before.anchor != after.anchor);
        setField("noiseSettings", before.variation != after.variation);
        if (before.material != after.material) {
            value.fields["material"] = nullptr;
            setField("mixedMaterial", true);
        }
        const auto setScalar = [&](const char *name, bool changed) {
            if (changed) { value.scalars[name] = source.number(name); }
        };
        setScalar("priority", before.priority != after.priority);
        setScalar("biome", before.biome != after.biome);
        setScalar("discrete", before.discrete != after.discrete);
        setScalar("thickness", before.thickness != after.thickness);
        setScalar("edgeWidth", before.edgeWidth != after.edgeWidth);
        setScalar("smooth", before.smooth != after.smooth);
        setScalar("export", before.exportLayer != after.exportLayer);
        setScalar("hide", before.hidden != after.hidden);
        setScalar("opacity", before.opacity != after.opacity);
        if (before.color != after.color) {
            value.scalars["colour"] = 0;
            for (auto &[field, number] : value.shadowScalars) {
                if (field->name == "colour") { number = qint32(after.color); }
            }
        }
        return value;
    }

    Object &editUndergroundPockets(const Object &original, const Object &source, const UndergroundPockets &before,
                                    const UndergroundPockets &after) {
        auto &value = target_.create(Object::Kind::Instance);
        value = original;
        const auto setField = [&](const char *name, bool changed) {
            if (changed) { value.fields[name] = transplant(source.get(name)); }
        };
        setField("name", before.name != after.name);
        setField("description", undergroundPocketsDescription(before) != undergroundPocketsDescription(after));
        setField("palette", before.palette != after.palette || before.palette.isNull() != after.palette.isNull());
        setField("index", before.exportIndex != after.exportIndex);
        setField("paletteIndex", before.paletteIndex != after.paletteIndex);
        setField("storedIcon", before.icon != after.icon);
        setField("storedPattern", before.pattern != after.pattern);
        setField("terrain", before.terrain != after.terrain);
        if (before.material != after.material) {
            value.fields["material"] = nullptr;
            setField("mixedMaterial", true);
        }
        const auto setScalar = [&](const char *name, bool changed) {
            if (changed) { value.scalars[name] = source.number(name); }
        };
        setScalar("priority", before.priority != after.priority);
        setScalar("biome", before.biome != after.biome);
        setScalar("colour", before.color != after.color);
        setScalar("opacity", before.opacity != after.opacity);
        setScalar("export", before.exportLayer != after.exportLayer);
        setScalar("hide", before.hidden != after.hidden);
        setScalar("discrete", before.discrete != after.discrete);
        setScalar("frequency", before.frequency != after.frequency);
        setScalar("scale", before.scale != after.scale);
        setScalar("minLevel", before.minimum != after.minimum);
        setScalar("maxLevel", before.maximum != after.maximum);
        return value;
    }

    static Entries mapEntries(const Object &map) {
        if (!map.is("java.util.HashMap") || map.children.size() % 2 != 0) {
            throw std::runtime_error("This Java project uses an unsupported map layout.");
        }
        Entries entries;
        for (std::size_t i = 0; i < map.children.size(); i += 2) {
            entries.emplace_back(map.children[i], map.children[i + 1]);
        }
        return entries;
    }

    const Object &layer(const QString &name) {
        if (const auto entry = existingLayers_.find(name); entry != existingLayers_.end()) { return *entry->second; }
        return *transplant(&builder_.layer(name));
    }

    const Object *transplant(const Object *value) {
        if (!value) { return nullptr; }
        if (const auto entry = transplanted_.find(value); entry != transplanted_.end()) { return entry->second; }
        if (defaultPalette_ && value == defaultPaletteSource_) { return defaultPalette_; }
        if (value->is("org.pepsoft.minecraft.Material")) {
            const auto material = readJavaMaterial(*value);
            const auto entry = std::find_if(existingMaterials_.cbegin(), existingMaterials_.cend(),
                                            [&](const auto &candidate) { return candidate.first == material; });
            if (entry != existingMaterials_.cend()) { return entry->second; }
        }
        QString layerName;
        if (value->kind == Object::Kind::Enum) {
            const auto entry = existingEnums_.find(std::pair{value->descriptor->text, value->text});
            if (entry != existingEnums_.end()) { return entry->second; }
        } else if (value->kind == Object::Kind::Instance &&
                   value->descriptor->text.startsWith("org.pepsoft.worldpainter.layers.") &&
                   !value->is(GroundCoverClass) && !value->is(UndergroundPocketsClass) && !value->is(CombinedLayerClass) && !value->is(PlantLayerClass) && !value->is(TunnelLayerClass) && !value->is(AnnotationLayerClass) && !value->is(ObjectLayerClass) &&
                   value->get("id") && value->get("id")->kind == Object::Kind::String) {
            layerName = value->descriptor->text.section('.', -1);
            const auto entry = existingLayers_.find(layerName);
            if (entry != existingLayers_.end()) { return entry->second; }
        }
        if (value->kind == Object::Kind::Descriptor) {
            const auto [first, last] = descriptors_.equal_range(value->text);
            for (auto it = first; it != last; ++it) {
                if (sameDescriptor(*value, *it->second)) {
                    transplanted_.emplace(value, it->second);
                    return it->second;
                }
            }
        }
        auto &copy = target_.create(value->kind);
        copy = *value;
        transplanted_.emplace(value, &copy);
        if (!layerName.isEmpty()) { existingLayers_.emplace(layerName, &copy); }
        if (copy.kind == Object::Kind::Enum) { existingEnums_.emplace(std::pair{copy.descriptor->text, copy.text}, &copy); }
        if (copy.kind == Object::Kind::Descriptor) { descriptors_.emplace(copy.text, &copy); }
        if (copy.kind == Object::Kind::Array && !copy.data.isEmpty()) { copy.arrayBytes = copy.data.toByteArray(); }
        copy.descriptor = transplant(copy.descriptor);
        copy.enumName = transplant(copy.enumName);
        for (auto &definition : copy.definitions) {
            if (!definition.signature) { continue; }
            const auto signature = signatures_.find(definition.signature->text);
            if (signature == signatures_.end()) {
                definition.signature = transplant(definition.signature);
                signatures_.emplace(definition.signature->text, definition.signature);
            } else {
                definition.signature = signature->second;
            }
        }
        for (auto &field : copy.fields) { field.second = transplant(field.second); }
        for (auto &child : copy.children) { child = transplant(child); }
        for (auto &annotation : copy.annotations) {
            annotation.object = transplant(annotation.object);
            annotation.declaringClass = transplant(annotation.declaringClass);
        }
        if (!value->shadowFields.empty() || !value->shadowScalars.empty()) {
            copy.shadowFields.clear();
            copy.shadowScalars.clear();
            for (auto *type = value->descriptor; type; type = type->descriptor) {
                const auto *targetType = transplant(type);
                for (std::size_t i = 0; i < type->definitions.size(); ++i) {
                    const auto *original = &type->definitions[i], *field = &targetType->definitions[i];
                    if (const auto entry = value->shadowFields.find(original); entry != value->shadowFields.end()) {
                        copy.shadowFields[field] = transplant(entry->second);
                    }
                    if (const auto entry = value->shadowScalars.find(original); entry != value->shadowScalars.end()) {
                        copy.shadowScalars[field] = entry->second;
                    }
                }
            }
        }
        return &copy;
    }

    java::Stream &target_;
    ProjectWriter builder_;
    const Object *defaultPaletteSource_ = nullptr;
    const Object *defaultPalette_ = nullptr;
    std::map<QString, const Object *> existingLayers_;
    std::map<QString, const Object *> existingGroundCover_;
    std::map<QString, const Object *> existingPockets_;
    std::map<QString, const Object *> existingCombined_;
    std::vector<std::pair<TerrainMaterial, const Object *>> existingMaterials_;
    std::map<std::pair<QString, QString>, const Object *> existingEnums_;
    std::multimap<QString, const Object *> descriptors_;
    std::map<QString, const Object *> signatures_;
    std::map<const Object *, const Object *> transplanted_;
};

} // namespace

static void writeJavaFile(QByteArrayView data, const QString &path) {
    const auto bytes = nbt::zip(data, true);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        throw std::runtime_error(file.errorString().toStdString());
    }
}

void writeJavaProject(const Project &project, const QString &path, std::optional<qint64> clockMillis) {
    writeJavaFile(ProjectWriter(projectSchema(), clockMillis.value_or(QDateTime::currentMSecsSinceEpoch())).write(project), path);
}

void writeJavaTerrainPreset(const CustomTerrain &terrain, const QString &path) {
    writeJavaFile(ProjectWriter(projectSchema(), 0).writeTerrainPreset(terrain), path);
}

void writeJavaObjectLayerPreset(const CustomObjectLayer &layer, const QString &path) {
    // A layer read from Java keeps its exact Java form; others are rebuilt from their bo2 files.
    if (!layer.java.isEmpty()) { writeJavaFile(layer.java, path); return; }
    writeJavaFile(ProjectWriter(projectSchema(), 0).writeObjectLayerPreset(QUuid::createUuid().toString(QUuid::WithoutBraces), layer), path);
}

void writeJavaTunnelLayerPreset(const QString &id, const TunnelLayer &layer, const QString &path) {
    // A layer read from Java keeps its exact Java form; others are written from their settings.
    writeJavaFile(layer.java.isEmpty() ? ProjectWriter(projectSchema(), 0).writeTunnelLayerPreset(id, layer) : layer.java, path);
}

void writeJavaPlantLayerPreset(const QString &id, const PlantLayer &settings, const QString &path) {
    writeJavaFile(ProjectWriter(projectSchema(), 0).writePlantLayerPreset(id, settings), path);
}

void writeJavaCombinedLayerPreset(const QString &id, const World &world, const QString &path) {
    writeJavaFile(ProjectWriter(projectSchema(), 0).writeCombinedLayerPreset(id, world), path);
}

void writeJavaGroundCoverPreset(const QString &id, const GroundCoverSettings &settings, const QString &path) {
    writeJavaFile(ProjectWriter(projectSchema(), 0).writeGroundCoverPreset(id, settings), path);
}

void writeJavaUndergroundPocketsPreset(const QString &id, const UndergroundPockets &settings, const QString &path) {
    writeJavaFile(ProjectWriter(projectSchema(), 0).writeUndergroundPocketsPreset(id, settings), path);
}

void patchJavaProject(java::Stream &graph, const java::Object &root, std::vector<JavaTileLayerBuffer> buffers,
                      const std::vector<JavaTileMapEdit> &tileMaps, const std::vector<JavaNewDimension> &dimensions,
                      const std::vector<JavaCustomTerrainEdit> &materials,
                      const std::vector<JavaTerrainLayerEdit> &terrainLayers, const std::vector<JavaCustomLayerEdit> &customLayers,
                      const std::vector<JavaCombinedLayerEdit> &combinedLayers,
                      const std::vector<JavaAnnotationEdit> &annotations, const std::vector<JavaCavePatchEdit> &cavePatches,
                      const std::vector<JavaTreeSettingsEdit> &treeSettings, const std::optional<QStringList> &dataPacks,
                      const std::vector<JavaFactoryTransformEdit> &factoryTransforms,
                      const std::vector<JavaExportSettingsEdit> &exportSettings) {
    ProjectEditor editor(graph);
    for (const auto &edit : exportSettings) {
        auto &dimension = *const_cast<java::Object *>(edit.dimension);
        if (edit.settings) { editor.setExportSettings(dimension, *edit.settings); }
        if (edit.populate) { editor.setPopulate(dimension, *edit.populate); }
        if (edit.customBiomes) { editor.setCustomBiomes(dimension, *edit.customBiomes); }
    }
    if (dataPacks) { editor.setDataPacks(root, *dataPacks); }
    for (const auto &edit : factoryTransforms) { editor.addFactoryTransforms(edit); }
    for (const auto &layer : customLayers) { editor.updateCustomLayer(layer); }
    for (const auto &layer : combinedLayers) { editor.updateCombinedLayers(layer); }
    for (auto &buffer : buffers) { editor.put(std::move(buffer)); }
    for (const auto &tileMap : tileMaps) { editor.resize(tileMap); }
    editor.addDimensions(root, dimensions);
    for (const auto &layers : terrainLayers) { editor.setTerrainLayers(layers); }
    for (const auto &layer : annotations) { editor.setAnnotations(layer); }
    for (const auto &layer : cavePatches) { editor.setCavePatches(layer); }
    for (const auto &trees : treeSettings) { editor.setTreeSettings(trees); }
    editor.updateCustomTerrain(root, materials);
}

} // namespace wp
