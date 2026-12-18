#include "custom_terrain.h"
#include "nbt.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <stdexcept>

static void initMinecraftMaterials() {
    Q_INIT_RESOURCE(minecraft_materials);
}

namespace wp {
namespace {

void check(bool valid) {
    if (!valid) { throw std::runtime_error("Invalid custom terrain in the native project."); }
}

QJsonObject materialJson(const TerrainMaterial &material) {
    QJsonObject properties;
    for (auto it = material.properties.cbegin(); it != material.properties.cend(); ++it) {
        properties.insert(it.key(), it.value());
    }
    QJsonObject entry{{"name", material.id}, {"properties", properties}, {"blockId", material.blockType}, {"dataValue", material.blockData}};
    if (!material.propertyOrder.isEmpty()) { entry["propertyOrder"] = QJsonArray::fromStringList(material.orderedPropertyNames()); }
    return entry;
}

TerrainMaterial materialFromJson(const QJsonObject &object) {
    TerrainMaterial material{object["name"].toString(), {}, object["blockId"].toInt(-1), object["dataValue"].toInt()};
    const auto properties = object["properties"].toObject();
    for (auto it = properties.begin(); it != properties.end(); ++it) {
        check(it.value().isString());
        material.properties.insert(it.key(), it.value().toString());
    }
    for (const auto key : object["propertyOrder"].toArray()) {
        const auto name = key.toString();
        if (material.properties.contains(name) && !material.propertyOrder.contains(name)) { material.propertyOrder.append(name); }
    }
    return material;
}

QByteArray readData(const QString &name) {
    initMinecraftMaterials();
    QFile file(QStringLiteral(":/worldpainter/") + name);
    if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error("The Minecraft material data is unavailable."); }
    return file.readAll();
}

QList<QByteArray> csvFields(QByteArrayView line) {
    QList<QByteArray> fields;
    QByteArray field;
    bool quoted = false;
    for (const char ch : line) {
        if (ch == '"') { quoted = !quoted; }
        else if (ch == ',' && !quoted) { fields.append(std::move(field)); field.clear(); }
        else { field.append(ch); }
    }
    fields.append(std::move(field));
    return fields;
}

struct MaterialRow {
    QString discriminator;
    TerrainMaterialInfo info;
};

const QMap<int, TerrainMaterial> &legacyMaterials() {
    static const auto materials = [] {
        QMap<int, TerrainMaterial> result;
        const auto records = QJsonDocument::fromJson(readData("legacy-mc-blocks.json")).array();
        for (const auto element : records) {
            if (!element.isObject()) { continue; }
            auto material = materialFromJson(element.toObject());
            result.insert(material.blockType * 16 + material.blockData, std::move(material));
        }
        return result;
    }();
    return materials;
}

} // namespace

QStringList TerrainMaterial::orderedPropertyNames() const {
    QStringList names;
    names.reserve(properties.size());
    for (const auto &name : propertyOrder) {
        if (properties.contains(name) && !names.contains(name)) { names.append(name); }
    }
    for (auto it = properties.cbegin(); it != properties.cend(); ++it) {
        if (!names.contains(it.key())) { names.append(it.key()); }
    }
    return names;
}

bool TerrainMaterial::operator==(const TerrainMaterial &other) const {
    return id == other.id && properties == other.properties && blockType == other.blockType && blockData == other.blockData;
}

bool validCustomTerrain(const CustomTerrain &terrain) {
    if (terrain.mode > CustomTerrain::Mode::Layered || terrain.rows.size() > 1024 ||
        (terrain.mode == CustomTerrain::Mode::Simple ? terrain.rows.size() != 1 : terrain.rows.size() < 2) ||
        (terrain.biome && *terrain.biome >= Biome::Count) || (terrain.javaBiomeId && (terrain.biome || *terrain.javaBiomeId < 0)) ||
        terrain.name.size() > 4096 ||
        !std::isfinite(terrain.scale) || terrain.scale <= 0 ||
        !std::isfinite(terrain.xSlope) || !std::isfinite(terrain.zSlope)) { return false; }
    if (terrain.variation && (terrain.variation->range < 0 || terrain.variation->roughness < 0 ||
        terrain.variation->roughness > 9 || !std::isfinite(terrain.variation->scale) || terrain.variation->scale <= 0)) { return false; }
    int total = 0;
    for (const auto &row : terrain.rows) {
        if (row.occurrence < 0 || row.occurrence > 1000000 - total || !std::isfinite(row.scale) || row.scale <= 0 ||
            row.material.id.isEmpty() || row.material.id.size() > 1024 || row.material.properties.size() > 128 ||
            row.material.blockType < -1 || row.material.blockType > 4095 ||
            row.material.blockData < (row.material.blockType < 0 ? -1 : 0) || row.material.blockData > 15) { return false; }
        total += row.occurrence;
    }
    return total > 0 || terrain.mode == CustomTerrain::Mode::Simple;
}

static QJsonObject terrainJson(const CustomTerrain &value) {
    check(validCustomTerrain(value));
    QJsonArray rows;
    for (const auto &row : value.rows) {
        rows.append(QJsonObject{{"material", materialJson(row.material)}, {"occurrence", row.occurrence}, {"scale", row.scale}});
    }
    QJsonObject entry{{"name", value.name}, {"mode", int(value.mode)}, {"scale", value.scale},
                      {"repeat", value.repeat}, {"xSlope", value.xSlope}, {"zSlope", value.zSlope}, {"rows", rows}};
    if (value.biome) { entry["biome"] = int(*value.biome); }
    if (value.javaBiomeId) { entry["javaBiomeId"] = *value.javaBiomeId; }
    if (value.color) { entry["color"] = QString::number(*value.color, 16); }
    if (!value.identity.isNull()) { entry["id"] = value.identity.toString(QUuid::WithoutBraces); }
    if (value.variation) {
        entry["variation"] = QJsonObject{{"range", value.variation->range}, {"roughness", value.variation->roughness},
                                          {"scale", value.variation->scale}, {"seed", QString::number(value.variation->seed)}};
    }
    return entry;
}

static CustomTerrain terrainFromJson(const QJsonObject &entry) {
    const int mode = entry["mode"].toInt(-1);
    check(mode >= 0 && mode <= int(CustomTerrain::Mode::Layered) && entry["rows"].isArray());
    CustomTerrain material{.name = entry["name"].toString(), .mode = CustomTerrain::Mode(mode),
        .scale = float(entry["scale"].toDouble()), .repeat = entry["repeat"].toBool(),
        .xSlope = entry["xSlope"].toDouble(), .zSlope = entry["zSlope"].toDouble()};
    for (const auto row : entry["rows"].toArray()) {
        const auto value = row.toObject();
        material.rows.append({materialFromJson(value["material"].toObject()), value["occurrence"].toInt(), float(value["scale"].toDouble())});
    }
    if (entry.contains("biome")) {
        const int biome = entry["biome"].toInt(-1);
        check(biome >= 0 && biome < int(Biome::Count));
        material.biome = Biome(biome);
    }
    if (entry.contains("javaBiomeId")) { material.javaBiomeId = entry["javaBiomeId"].toInt(-1); }
    if (entry.contains("color")) {
        bool valid = false;
        material.color = entry["color"].toString().toUInt(&valid, 16);
        check(valid);
    }
    if (entry.contains("id")) {
        material.identity = QUuid::fromString(entry["id"].toString());
        check(!material.identity.isNull());
    }
    if (const auto variation = entry["variation"].toObject(); !variation.isEmpty()) {
        material.variation = CustomTerrain::Variation{variation["range"].toInt(), variation["roughness"].toInt(),
            float(variation["scale"].toDouble()), variation["seed"].toString().toLongLong()};
    }
    check(validCustomTerrain(material));
    return material;
}

QByteArray encodeCustomTerrain(const QMap<Terrain, CustomTerrain> &terrain) {
    QJsonArray materials;
    for (auto it = terrain.cbegin(); it != terrain.cend(); ++it) {
        check(isCustomTerrain(it.key()));
        auto entry = terrainJson(it.value());
        entry["slot"] = int(it.key());
        materials.append(entry);
    }
    return QJsonDocument(materials).toJson(QJsonDocument::Compact);
}

QMap<Terrain, CustomTerrain> decodeCustomTerrain(QByteArrayView bytes) {
    const auto document = QJsonDocument::fromJson(bytes.toByteArray());
    check(document.isArray() && document.array().size() <= CustomTerrainCount);
    QMap<Terrain, CustomTerrain> materials;
    for (const auto object : document.array()) {
        const auto entry = object.toObject();
        const int slot = entry["slot"].toInt(-1);
        check(slot >= int(Terrain::CustomFirst) && slot < int(Terrain::CustomEnd) && !materials.contains(Terrain(slot)));
        materials.insert(Terrain(slot), terrainFromJson(entry));
    }
    return materials;
}

bool validGroundCover(const GroundCoverSettings &layer) {
    if (layer.name.size() > 4096 || layer.palette.size() > 4096 || layer.description.size() > 32768 ||
        layer.icon.size() > 16 * 1024 * 1024 || layer.pattern.size() > 16 * 1024 * 1024 || layer.thickness == 0 ||
        layer.thickness < -4096 || layer.thickness > 4096 || layer.edgeWidth < 1 || layer.edgeWidth > 4096 ||
        layer.edge > GroundCoverSettings::Edge::Rounded || layer.anchor > GroundCoverSettings::Anchor::Top ||
        !std::isfinite(layer.opacity) || layer.opacity < 0 || layer.opacity > 1 || !validCustomTerrain(layer.material)) { return false; }
    const auto &variation = layer.variation;
    return !variation || (variation->range >= 0 && variation->range <= 4096 && variation->roughness >= 0 &&
        variation->roughness <= 9 && std::isfinite(variation->scale) && variation->scale > 0);
}

QByteArray encodeGroundCover(const QMap<QString, GroundCoverLayer> &layers, qsizetype columns) {
    QJsonArray array;
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        const auto &settings = it->settings;
        check(!it.key().isEmpty() && it.key().size() <= 4096 && validGroundCover(settings) &&
              (it->painted.isEmpty() || it->painted.size() == columns));
        QJsonObject entry{{"id", it.key()}, {"name", settings.name}, {"priority", settings.priority},
            {"color", QString::number(settings.color, 16)}, {"opacity", double(settings.opacity)},
            {"hidden", settings.hidden}, {"export", settings.exportLayer}, {"thickness", settings.thickness},
            {"width", settings.edgeWidth}, {"edge", int(settings.edge)}, {"anchor", int(settings.anchor)},
            {"smooth", settings.smooth}, {"material", terrainJson(settings.material)}};
        if (!settings.palette.isNull()) { entry["palette"] = settings.palette; }
        if (!settings.description.isNull()) { entry["description"] = settings.description; }
        if (settings.exportIndex) { entry["index"] = *settings.exportIndex; }
        if (settings.paletteIndex) { entry["paletteIndex"] = *settings.paletteIndex; }
        if (settings.biome != -1) { entry["biome"] = settings.biome; }
        if (settings.discrete) { entry["discrete"] = true; }
        if (!settings.icon.isEmpty()) { entry["icon"] = QString::fromLatin1(settings.icon.toBase64()); }
        if (!settings.pattern.isEmpty()) { entry["pattern"] = QString::fromLatin1(settings.pattern.toBase64()); }
        if (settings.variation) {
            entry["variation"] = QJsonObject{{"range", settings.variation->range}, {"roughness", settings.variation->roughness},
                {"scale", settings.variation->scale}, {"seed", QString::number(settings.variation->seed)}};
        }
        if (!it->painted.isEmpty()) {
            entry["painted"] = QString::fromLatin1(nbt::zip(QByteArrayView(it->painted.bits(), (columns + 7) / 8), false).toBase64());
        }
        array.append(entry);
    }
    return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

QMap<QString, GroundCoverLayer> decodeGroundCover(QByteArrayView bytes, qsizetype columns) {
    const auto document = QJsonDocument::fromJson(bytes.toByteArray());
    check(document.isArray() && document.array().size() <= 1024);
    QMap<QString, GroundCoverLayer> layers;
    for (const auto object : document.array()) {
        const auto entry = object.toObject();
        const auto id = entry["id"].toString();
        const auto edge = entry["edge"].toInt(-1), anchor = entry["anchor"].toInt(-1);
        check(!id.isEmpty() && id.size() <= 4096 && !layers.contains(id) && edge >= 0 && edge < 4 && anchor >= 0 && anchor < 3);
        GroundCoverLayer layer;
        auto &settings = layer.settings;
        settings.name = entry["name"].toString();
        settings.palette = entry["palette"].toString();
        settings.description = entry["description"].toString();
        settings.material = terrainFromJson(entry["material"].toObject());
        if (entry.contains("index")) { settings.exportIndex = entry["index"].toInt(); }
        if (entry.contains("paletteIndex")) { settings.paletteIndex = entry["paletteIndex"].toInt(); }
        settings.biome = entry["biome"].toInt(-1);
        settings.discrete = entry["discrete"].toBool();
        settings.icon = QByteArray::fromBase64(entry["icon"].toString().toLatin1());
        settings.pattern = QByteArray::fromBase64(entry["pattern"].toString().toLatin1());
        settings.priority = entry["priority"].toInt(30);
        settings.color = entry["color"].toString().toUInt(nullptr, 16);
        settings.opacity = float(entry["opacity"].toDouble(1));
        settings.hidden = entry["hidden"].toBool();
        settings.exportLayer = entry["export"].toBool(true);
        settings.thickness = entry["thickness"].toInt();
        settings.edgeWidth = entry["width"].toInt();
        settings.edge = GroundCoverSettings::Edge(edge);
        settings.anchor = GroundCoverSettings::Anchor(anchor);
        settings.smooth = entry["smooth"].toBool();
        if (const auto variation = entry["variation"].toObject(); !variation.isEmpty()) {
            settings.variation = CustomTerrain::Variation{variation["range"].toInt(), variation["roughness"].toInt(),
                float(variation["scale"].toDouble()), variation["seed"].toString().toLongLong()};
        }
        check(validGroundCover(settings));
        if (entry.contains("painted")) {
            const auto compressed = QByteArray::fromBase64(entry["painted"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            const auto data = nbt::unzip(compressed, (columns + 7) / 8);
            check(data.size() == (columns + 7) / 8);
            layer.painted = QBitArray::fromBits(data.constData(), columns);
        }
        layers.insert(id, std::move(layer));
    }
    return layers;
}

bool validUndergroundPockets(const UndergroundPockets &pockets) {
    return pockets.name.size() <= 4096 && pockets.palette.size() <= 4096 && pockets.minimum <= pockets.maximum &&
        pockets.description.size() <= 32768 && pockets.icon.size() <= 16 * 1024 * 1024 && pockets.pattern.size() <= 16 * 1024 * 1024 &&
        pockets.frequency >= 1 && pockets.frequency <= 1000 && pockets.scale >= 0 && std::isfinite(pockets.opacity) &&
        pockets.opacity >= 0 && pockets.opacity <= 1 &&
        (pockets.material ? validCustomTerrain(*pockets.material) : pockets.terrain && *pockets.terrain < Terrain::Count);
}

QByteArray encodeUndergroundPockets(const QMap<QString, UndergroundPockets> &layers, qsizetype columns) {
    QJsonArray array;
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        const auto &layer = it.value();
        check(!it.key().isEmpty() && it.key().size() <= 4096 && validUndergroundPockets(layer) &&
              (layer.painted.isEmpty() || layer.painted.size() == (columns + 1) / 2));
        QJsonObject entry{{"id", it.key()}, {"name", layer.name}, {"priority", layer.priority},
            {"color", QString::number(layer.color, 16)}, {"opacity", double(layer.opacity)}, {"frequency", layer.frequency},
            {"minimum", layer.minimum}, {"maximum", layer.maximum}, {"scale", layer.scale}, {"hidden", layer.hidden},
            {"export", layer.exportLayer}, {"discrete", layer.discrete}};
        if (!layer.palette.isNull()) { entry["palette"] = layer.palette; }
        if (!layer.description.isNull()) { entry["description"] = layer.description; }
        if (layer.exportIndex) { entry["index"] = *layer.exportIndex; }
        if (layer.paletteIndex) { entry["paletteIndex"] = *layer.paletteIndex; }
        if (layer.biome != -1) { entry["biome"] = layer.biome; }
        if (!layer.icon.isEmpty()) { entry["icon"] = QString::fromLatin1(layer.icon.toBase64()); }
        if (!layer.pattern.isEmpty()) { entry["pattern"] = QString::fromLatin1(layer.pattern.toBase64()); }
        if (layer.material) { entry["material"] = terrainJson(*layer.material); }
        if (layer.terrain) { entry["terrain"] = int(*layer.terrain); }
        if (!layer.painted.isEmpty()) { entry["painted"] = QString::fromLatin1(nbt::zip(layer.painted, false).toBase64()); }
        array.append(entry);
    }
    return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

QMap<QString, UndergroundPockets> decodeUndergroundPockets(QByteArrayView bytes, qsizetype columns) {
    const auto document = QJsonDocument::fromJson(bytes.toByteArray());
    check(document.isArray() && document.array().size() <= 1024);
    QMap<QString, UndergroundPockets> layers;
    for (const auto object : document.array()) {
        const auto entry = object.toObject();
        const auto id = entry["id"].toString();
        check(!id.isEmpty() && id.size() <= 4096 && !layers.contains(id));
        UndergroundPockets layer{.name = entry["name"].toString(), .palette = entry["palette"].toString(),
            .priority = entry["priority"].toInt(15), .color = entry["color"].toString().toUInt(nullptr, 16),
            .opacity = float(entry["opacity"].toDouble(1)), .frequency = entry["frequency"].toInt(),
            .minimum = entry["minimum"].toInt(), .maximum = entry["maximum"].toInt(), .scale = entry["scale"].toInt(-1),
            .hidden = entry["hidden"].toBool(), .exportLayer = entry["export"].toBool(true), .discrete = entry["discrete"].toBool()};
        if (entry.contains("index")) { layer.exportIndex = entry["index"].toInt(); }
        layer.description = entry["description"].toString();
        layer.biome = entry["biome"].toInt(-1);
        if (entry.contains("paletteIndex")) { layer.paletteIndex = entry["paletteIndex"].toInt(); }
        layer.icon = QByteArray::fromBase64(entry["icon"].toString().toLatin1());
        layer.pattern = QByteArray::fromBase64(entry["pattern"].toString().toLatin1());
        if (entry.contains("material")) { layer.material = terrainFromJson(entry["material"].toObject()); }
        if (entry.contains("terrain")) {
            const int index = entry["terrain"].toInt(-1);
            check(index >= 0 && index < int(Terrain::Count));
            layer.terrain = Terrain(index);
        }
        if (entry.contains("painted")) {
            const auto buffer = QByteArray::fromBase64(entry["painted"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            check(!buffer.isEmpty());
            layer.painted = nbt::unzip(buffer, (columns + 1) / 2);
            check(layer.painted.size() == (columns + 1) / 2);
        }
        check(validUndergroundPockets(layer));
        layers.insert(id, std::move(layer));
    }
    return layers;
}

TerrainMaterial legacyTerrainMaterial(int blockType, int data) {
    const auto &materials = legacyMaterials();
    const auto it = materials.constFind(blockType * 16 + data);
    if (it != materials.cend()) { return *it; }
    return {QStringLiteral("legacy:block_%1").arg(blockType), {{"data_value", QString::number(data)}}, blockType, data};
}

TerrainMaterial resolveTerrainMaterial(QString id, QMap<QString, QString> properties) {
    // Material.get(identity): an identity equal to a legacy material's is the last legacy material registered with it;
    // other identities take the first legacy block spec of that name whose properties they all match.
    static const auto byName = [] {
        QHash<QString, QVector<const TerrainMaterial *>> result;
        for (const auto &material : legacyMaterials()) { result[material.id].append(&material); }
        return result;
    }();
    // Material keeps the legacy block specs of a name in a HashSet of the JSON maps, so partial matches are tried in
    // that set's iteration order.
    static const auto specOrder = [] {
        const auto hash = [](const QString &text) {
            quint32 value = 0;
            for (const auto letter : text) { value = value * 31 + letter.unicode(); }
            return value;
        };
        QHash<QString, QVector<const TerrainMaterial *>> result;
        for (auto it = byName.cbegin(); it != byName.cend(); ++it) {
            std::vector<std::pair<quint32, const TerrainMaterial *>> specs;
            for (const auto *material : it.value()) {
                quint32 code = (hash("blockId") ^ quint32(material->blockType)) + (hash("dataValue") ^ quint32(material->blockData)) +
                               (hash("name") ^ hash(material->id));
                if (!material->properties.isEmpty()) {
                    quint32 properties = 0;
                    for (auto p = material->properties.cbegin(); p != material->properties.cend(); ++p) { properties += hash(p.key()) ^ hash(p.value()); }
                    code += hash("properties") ^ properties;
                }
                specs.emplace_back(code, material);
            }
            // HashSet insertion with the default capacity of 16, doubling past three quarters full.
            int capacity = 16;
            while (int(specs.size()) > capacity * 3 / 4) { capacity *= 2; }
            const auto bucket = [&](quint32 code) { return (code ^ (code >> 16)) & quint32(capacity - 1); };
            std::stable_sort(specs.begin(), specs.end(), [&](const auto &a, const auto &b) { return bucket(a.first) < bucket(b.first); });
            auto &order = result[it.key()];
            for (const auto &[code, material] : specs) { order.append(material); }
        }
        return result;
    }();
    const auto candidates = byName.constFind(id);
    if (candidates != byName.cend()) {
        for (auto it = candidates->crbegin(); it != candidates->crend(); ++it) {
            if ((*it)->properties == properties) { return **it; }
        }
        for (const auto *candidate : *specOrder.constFind(id)) {
            if (candidate->properties.isEmpty() ||
                (!properties.isEmpty() && std::all_of(candidate->properties.keyValueBegin(), candidate->properties.keyValueEnd(), [&](const auto &entry) {
                    return properties.value(entry.first) == entry.second && properties.contains(entry.first);
                }))) {
                return {std::move(id), std::move(properties), candidate->blockType, candidate->blockData};
            }
        }
    }
    if (id.startsWith(u"legacy:block_") && properties.size() == 1 && properties.contains("data_value")) {
        bool idOk = false, dataOk = false;
        const int block = id.sliced(13).toInt(&idOk), data = properties.value("data_value").toInt(&dataOk);
        if (idOk && dataOk && data >= 0 && data < 16) { return {std::move(id), std::move(properties), block, data}; }
    }
    return {std::move(id), std::move(properties), -1, -1};
}

float perlinThreshold(float promillage) {
    static constexpr float lookup[]{
#include "data/noise_thresholds.inc"
    };
    static_assert(std::size(lookup) == 10001);
    const float scaled = promillage * 10;
    const int lower = int(scaled);
    if (scaled == lower) { return lookup[lower]; }
    return lookup[lower] + (lookup[lower + 1] - lookup[lower]) * (scaled - lower);
}

static QStringList propertyNames(const QByteArray &descriptors) {
    QStringList names;
    int depth = 0;
    QByteArray current;
    for (const char c : descriptors) {
        if (c == '[') { ++depth; }
        else if (c == ']') { --depth; }
        else if (c == ',' && depth == 0) { names.append(QString::fromUtf8(current.left(current.indexOf(':')))); current.clear(); continue; }
        if (depth == 0 && c != ']') { current.append(c); }
    }
    if (!current.isEmpty()) { names.append(QString::fromUtf8(current.left(current.indexOf(':')))); }
    return names;
}

const QStringList &knownBlockIds() {
    static const auto ids = [] {
        QStringList result;
        const auto lines = readData("mc-materials.csv").split('\n');
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const auto fields = csvFields(lines[i]);
            if (fields.size() < 18 || !fields[0].startsWith("minecraft:")) { continue; }
            const auto id = QString::fromUtf8(fields[0]);
            if (result.isEmpty() || result.constLast() != id) { result.append(id); }
        }
        result.removeDuplicates();
        result.sort();
        return result;
    }();
    return ids;
}

const QHash<QString, QSet<QString>> &tileEntityBlocks() {
    // Material.TILE_ENTITY_MAP: the block names each tile entity id belongs to (mc-materials.csv tileEntityId).
    static const auto map = [] {
        QHash<QString, QSet<QString>> result;
        const auto lines = readData("mc-materials.csv").split('\n');
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const auto fields = csvFields(lines[i]);
            if (fields.size() < 18 || fields[10].isEmpty()) { continue; }
            result[QString::fromUtf8(fields[10])].insert(QString::fromUtf8(fields[0]));
        }
        return result;
    }();
    return map;
}

TerrainMaterialInfo terrainMaterialInfo(const TerrainMaterial &material) {
    static const auto materials = [] {
        QMap<QString, QList<MaterialRow>> result;
        const auto lines = readData("mc-materials.csv").split('\n');
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const auto fields = csvFields(lines[i]);
            if (fields.size() < 18) { continue; }
            auto &rows = result[QString::fromUtf8(fields[0])];
            rows.append({QString::fromUtf8(fields[1]), {fields[3].toInt(), fields[13].toInt(), fields[6] == "true", fields[7] == "true",
                fields[15] == "true", fields[0].endsWith("_leaves"), fields[16].toUInt(nullptr, 16), fields[4] == "true", fields[14] == "true", fields[12] == "true", propertyNames(fields[2]),
                fields[5] == "true", fields[8] == "true", fields[9] == "true", fields[11] == "true", true}});
        }
        return result;
    }();
    const auto found = materials.constFind(material.id);
    if (found == materials.cend()) { return {}; }
    TerrainMaterialInfo defaults;
    for (const auto &row : found.value()) {
        if (row.discriminator.isEmpty()) { defaults = row.info; continue; }
        const auto split = row.discriminator.indexOf('=');
        if (split > 0 && material.properties.value(row.discriminator.left(split)) == row.discriminator.mid(split + 1)) {
            return row.info;
        }
    }
    return defaults;
}

} // namespace wp
