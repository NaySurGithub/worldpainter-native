#include <set>
#include <QDir>
#include "java_random.h"
#include <QRandomGenerator>
#include <QDateTime>
#include <mutex>
#include "custom_objects.h"

#include "custom_terrain.h"
#include "java_project.h"
#include "nbt.h"

#include <QFileInfo>
#include <QDataStream>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <functional>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>

namespace wp {

namespace {

using java::Object;

int blockHeight(const Cell &cell) { return int(std::floor(double(cell.height) + 0.5)); }

// Material.rotate and Material.mirror use the horizontal orientation schemes the block's own properties imply.
enum class Scheme { Axis, Cardinal, Facing, Rotation, Shape, StairCorner, Type, Hinge };

bool hasValue(const TerrainMaterial &material, const QString &name, std::initializer_list<const char *> values) {
    const auto found = material.properties.constFind(name);
    if (found == material.properties.cend()) { return false; }
    return std::any_of(values.begin(), values.end(), [&](const char *value) { return *found == QLatin1String(value); });
}

std::vector<Scheme> schemes(const TerrainMaterial &material) {
    std::vector<Scheme> result;
    const auto &p = material.properties;
    if (p.isEmpty()) { return result; }
    if (p.contains("north") && p.contains("east") && p.contains("south") && p.contains("west")) { result.push_back(Scheme::Cardinal); }
    if (hasValue(material, "axis", {"x", "y", "z"})) { result.push_back(Scheme::Axis); }
    if (hasValue(material, "facing", {"north", "east", "south", "west"})) { result.push_back(Scheme::Facing); }
    if (hasValue(material, "rotation", {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15"})) {
        result.push_back(Scheme::Rotation);
    }
    if (hasValue(material, "shape", {"east_west", "south_west", "north_south", "north_east", "north_west", "south_east", "ascending_north",
                                     "ascending_east", "ascending_south", "ascending_west"})) {
        result.push_back(Scheme::Shape);
    }
    if (hasValue(material, "shape", {"inner_left", "inner_right", "outer_left", "outer_right"})) { result.push_back(Scheme::StairCorner); }
    if (hasValue(material, "type", {"left", "right"})) { result.push_back(Scheme::Type); }
    if (hasValue(material, "hinge", {"left", "right"})) { result.push_back(Scheme::Hinge); }
    return result;
}

const QStringList Directions{"north", "east", "south", "west"};

QString rotateDirection(const QString &direction, int steps) {
    const auto index = Directions.indexOf(direction);
    return index < 0 ? direction : Directions[(index + steps) & 3];
}

// Direction.mirror: axis 0 is SOUTH (north/south axis), axis 1 is EAST.
QString mirrorDirection(const QString &direction, int axis) {
    const bool northSouth = direction == u"north" || direction == u"south";
    const bool eastWest = direction == u"east" || direction == u"west";
    if ((axis == 1 && northSouth) || (axis == 0 && eastWest)) { return rotateDirection(direction, 2); }
    return direction;
}

int mod(int value, int modulus) { return ((value % modulus) + modulus) % modulus; }

TerrainMaterial setProperty(const TerrainMaterial &material, const QString &name, const QString &value) {
    return withProperty(material, name, value);
}

TerrainMaterial rotateWith(const TerrainMaterial &material, Scheme scheme, int steps) {
    switch (scheme) {
        case Scheme::Axis: {
            if (steps % 2 == 0) { return material; }
            const auto axis = material.properties.value("axis");
            if (axis == u"x") { return setProperty(material, "axis", "z"); }
            if (axis == u"z") { return setProperty(material, "axis", "x"); }
            return material;
        }
        case Scheme::Cardinal: {
            QStringList values{material.properties.value("north"), material.properties.value("east"), material.properties.value("south"),
                               material.properties.value("west")};
            // Collections.rotate(list, steps): the element at i moves to (i + steps) % 4.
            QStringList rotated(4);
            for (int i = 0; i < 4; ++i) { rotated[mod(i + steps, 4)] = values[i]; }
            auto result = material;
            for (int i = 0; i < 4; ++i) { result = setProperty(result, Directions[i], rotated[i]); }
            return result;
        }
        case Scheme::Facing: return setProperty(material, "facing", rotateDirection(material.properties.value("facing"), steps));
        case Scheme::Rotation:
            return setProperty(material, "rotation", QString::number(mod(material.properties.value("rotation").toInt() + steps * 4, 16)));
        case Scheme::Shape: {
            static const QStringList values{"south_west", "ascending_north", "east_west", "north_west", "ascending_east", "north_south",
                                            "north_east", "ascending_south", "east_west", "south_east", "ascending_west", "north_south"};
            const auto index = values.indexOf(material.properties.value("shape"));
            return setProperty(material, "shape", values[mod(index + steps * 3, 12)]);
        }
        default: return material;
    }
}

TerrainMaterial mirrorWith(const TerrainMaterial &material, Scheme scheme, int axis) {
    const auto &p = material.properties;
    switch (scheme) {
        case Scheme::Cardinal: {
            auto north = p.value("north"), east = p.value("east"), south = p.value("south"), west = p.value("west");
            if (axis == 1) { std::swap(north, south); } else { std::swap(west, east); }
            auto result = setProperty(material, "north", north);
            result = setProperty(result, "east", east);
            result = setProperty(result, "south", south);
            return setProperty(result, "west", west);
        }
        case Scheme::Facing: return setProperty(material, "facing", mirrorDirection(p.value("facing"), axis));
        case Scheme::Rotation: {
            const int rotation = p.value("rotation").toInt();
            if (axis == 0) { return rotation == 0 || rotation == 8 ? material : setProperty(material, "rotation", QString::number(16 - rotation)); }
            if (rotation == 4 || rotation == 12) { return material; }
            return setProperty(material, "rotation", QString::number(rotation <= 8 ? 8 - rotation : 24 - rotation));
        }
        case Scheme::Shape: {
            static const std::map<QString, QString> northSouth{{"south_west", "south_east"}, {"north_west", "north_east"},
                {"north_east", "north_west"}, {"south_east", "south_west"}, {"ascending_east", "ascending_west"}, {"ascending_west", "ascending_east"}};
            static const std::map<QString, QString> eastWest{{"south_west", "north_west"}, {"north_west", "south_west"},
                {"north_east", "south_east"}, {"south_east", "north_east"}, {"ascending_north", "ascending_south"}, {"ascending_south", "ascending_north"}};
            const auto &table = axis == 0 ? northSouth : eastWest;
            const auto found = table.find(p.value("shape"));
            return found == table.end() ? material : setProperty(material, "shape", found->second);
        }
        case Scheme::StairCorner: {
            static const std::map<QString, QString> swap{{"inner_left", "inner_right"}, {"inner_right", "inner_left"},
                                                          {"outer_left", "outer_right"}, {"outer_right", "outer_left"}};
            const auto found = swap.find(p.value("shape"));
            return found == swap.end() ? material : setProperty(material, "shape", found->second);
        }
        case Scheme::Type: return setProperty(material, "type", p.value("type") == u"left" ? "right" : "left");
        case Scheme::Hinge: return setProperty(material, "hinge", p.value("hinge") == u"left" ? "right" : "left");
        default: return material;
    }
}

bool legacy(const TerrainMaterial &material) { return material.blockType != -1; }

QString materialKey(const TerrainMaterial &material) {
    QString key = material.id;
    for (auto it = material.properties.cbegin(); it != material.properties.cend(); ++it) { key += '|' + it.key() + '=' + it.value(); }
    return key;
}

// Material identities WorldPainter creates before it loads a project: the legacy materials and its material constants.
bool preexistingMaterial(const TerrainMaterial &material) {
    static const QSet<QString> extras = [] {
        static constexpr const char *names[]{
#include "data/preexisting_materials.inc"
        };
        QSet<QString> result;
        for (const auto *name : names) { result.insert(QString::fromUtf8(name)); }
        return result;
    }();
    if (material.id.startsWith(u"legacy:block_")) { return true; }
    const auto exact = resolveTerrainMaterial(material.id, material.properties);
    if (exact.blockType >= 0 && legacyTerrainMaterial(exact.blockType, exact.blockData).properties == material.properties &&
        legacyTerrainMaterial(exact.blockType, exact.blockData).id == material.id) {
        return true;
    }
    return extras.contains(materialKey(material));
}

// --- Java objects -------------------------------------------------------------------------------------------------

const Object *listItems(const Object *list) {
    if (!list) { return nullptr; }
    if (const auto *inner = list->get("list")) { return inner; }
    if (const auto *inner = list->get("c")) { return inner; }
    return list;
}

std::optional<qint64> boxed(const Object *value) {
    if (!value || value->kind != Object::Kind::Instance || !value->scalars.contains("value")) { return std::nullopt; }
    return value->number("value");
}

ObjectVector point(const Object &value) { return {int(value.number("x")), int(value.number("y")), int(value.number("z"))}; }

bool readAttributes(const Object *map, CustomObjectAttributes &attributes) {
    if (!map) { return true; }
    for (std::size_t i = 1; i < map->children.size(); i += 2) {
        const auto *key = map->children[i - 1];
        const auto *value = map->children[i];
        if (!key || key->kind != Object::Kind::String) { continue; }
        const auto &name = key->text;
        const auto flag = [&](bool &target) { if (const auto v = boxed(value)) { target = *v != 0; } };
        const auto number = [&](int &target) { if (const auto v = boxed(value)) { target = int(*v); } };
        if (name == u"WPObject.offset") { if (value) { attributes.offset = point(*value); } }
        else if (name == u"WPObject.randomRotation") { flag(attributes.randomRotation); }
        else if (name == u"WPObject.needsFoundation") { flag(attributes.needsFoundation); }
        else if (name == u"WPObject.spawnInWater") { flag(attributes.spawnInWater); }
        else if (name == u"WPObject.spawnInLava") { flag(attributes.spawnInLava); }
        else if (name == u"WPObject.spawnOnLand") { flag(attributes.spawnOnLand); }
        else if (name == u"WPObject.spawnOnWater") { flag(attributes.spawnOnWater); }
        else if (name == u"WPObject.spawnOnLava") { flag(attributes.spawnOnLava); }
        else if (name == u"WPObject.frequency") { number(attributes.frequency); }
        else if (name == u"WPObject.spawnOnWater.noCollide") { flag(attributes.spawnOnWaterNoCollide); }
        else if (name == u"WPObject.collisionMode") { number(attributes.collisionMode); }
        else if (name == u"WPObject.undergroundMode") { number(attributes.undergroundMode); }
        else if (name == u"WPObject.leafDecay") { number(attributes.leafDecay); }
        else if (name == u"WPObject.replaceWithAirMaterial") { if (value) { attributes.replaceWithAir = readJavaMaterial(*value); } }
        else if (name == u"WPObject.replaceWithAir") {
            // An int[] of block ID and data value; the material attribute takes precedence.
            if (value && value->kind == Object::Kind::Array && !attributes.replaceWithAir) {
                const auto bytes = value->primitiveArray();
                if (bytes.size() >= 8) {
                    attributes.replaceWithAir = legacyTerrainMaterial(qFromBigEndian<qint32>(bytes.data()), qFromBigEndian<qint32>(bytes.data() + 4));
                }
            }
        }
        else if (name == u"WPObject.extendFoundation") { flag(attributes.extendFoundation); }
        else if (name == u"WPObject.randomRotationOnly") { flag(attributes.randomRotationOnly); }
        else if (name == u"WPObject.randomMirroringOnly") { flag(attributes.randomMirroringOnly); }
        else if (name == u"WPObject.heightMode") { number(attributes.heightMode); }
        else if (name == u"WPObject.verticalOffset") { number(attributes.verticalOffset); }
        else if (name == u"WPObject.yVariation") { number(attributes.yVariation); }
        else if (name == u"WPObject.connectBlocks") { flag(attributes.connectBlocks); }
        else if (name == u"WPObject.manageWaterlogged") { flag(attributes.manageWaterlogged); }
        else if (name == u"WPObject.file") { if (value) { if (const auto *path = value->get("path")) { attributes.file = path->text; } } }
    }
    return true;
}

void setBlock(CustomObject &object, std::map<QString, int> &palette, int x, int y, int z, const TerrainMaterial &material) {
    QString key = material.id + '|' + QString::number(material.blockType) + ':' + QString::number(material.blockData);
    for (const auto &name : material.orderedPropertyNames()) { key += '|' + name + '=' + material.properties.value(name); }
    auto found = palette.find(key);
    if (found == palette.end()) {
        found = palette.emplace(key, int(object.palette.size())).first;
        object.palette.push_back(material);
    }
    object.blocks[(qsizetype(x) * object.size.y + y) * object.size.z + z] = found->second;
}

void allocate(CustomObject &object, ObjectVector size) {
    if (size.x <= 0 || size.y <= 0 || size.z <= 0 || qint64(size.x) * size.y * size.z > 64LL * 1024 * 1024) {
        throw std::runtime_error("The custom object has an invalid size.");
    }
    object.size = size;
    object.blocks.fill(-1, qsizetype(size.x) * size.y * size.z);
}

std::optional<CustomObject> readBo2Object(const Object &value) {
    CustomObject object;
    object.kind = CustomObject::Kind::Bo2;
    if (const auto *name = value.get("name")) { object.name = name->text; }
    const auto *origin = value.get("origin");
    const auto *dimensions = value.get("dimensions");
    const auto *blocks = value.get("blocks");
    if (!origin || !dimensions || !blocks) { return std::nullopt; }
    const auto offset = point(*origin);
    allocate(object, point(*dimensions));
    std::map<QString, int> palette;
    for (std::size_t i = 1; i < blocks->children.size(); i += 2) {
        const auto *key = blocks->children[i - 1];
        const auto *spec = blocks->children[i];
        if (!key || !spec) { continue; }
        const auto at = point(*key);
        TerrainMaterial material;
        if (const auto *stored = spec->get("material")) { material = readJavaMaterial(*stored); }
        else { material = legacyTerrainMaterial(int(spec->number("blockId")), int(spec->number("data"))); }
        const int x = at.x + offset.x, y = at.y + offset.y, z = at.z + offset.z;
        if (x < 0 || y < 0 || z < 0 || x >= object.size.x || y >= object.size.y || z >= object.size.z) { return std::nullopt; }
        setBlock(object, palette, x, y, z, material);
    }
    readAttributes(value.get("attributes"), object.attributes);
    const int version = int(value.number("version"));
    if (version < 2 && !value.get("attributes")) { return std::nullopt; }
    if (version < 2) {
        bool hasLeafDecay = false;
        if (const auto *map = value.get("attributes")) {
            for (std::size_t i = 0; i < map->children.size(); i += 2) {
                if (map->children[i] && map->children[i]->text == u"WPObject.leafDecay") { hasLeafDecay = true; }
            }
        }
        if (!hasLeafDecay) { object.attributes.leafDecay = CustomObjectAttributes::LeafDecayOn; }
    }
    return object;
}

// --- java.util.HashMap iteration order for String keys -------------------------------------------------------------

quint32 stringHash(const QString &value) {
    quint32 hash = 0;
    for (const auto letter : value) { hash = hash * 31 + letter.unicode(); }
    return hash;
}

int tableSizeFor(int capacity) {
    int n = 1;
    while (n < capacity) { n <<= 1; }
    return std::max(1, n);
}

// The table size HashMap.readObject allocates for a number of mappings (measured on Java 25).
int readCapacity(int mappings) {
    return std::max(16, tableSizeFor(int(std::ceil(double(mappings) / 0.75))));
}

// A HashMap<String, ?> as far as its iteration order is concerned.
class JavaStringMap {
public:
    static JavaStringMap empty() { return JavaStringMap(0); }
    // new HashMap<>(map)
    static JavaStringMap copyOf(const QStringList &keys) {
        JavaStringMap map(keys.isEmpty() ? 0 : tableSizeFor(int(float(keys.size()) / 0.75f + 1.0f)));
        for (const auto &key : keys) { map.put(key); }
        return map;
    }
    // HashMap.readObject
    static JavaStringMap deserialized(const QStringList &keys) {
        JavaStringMap map(readCapacity(int(keys.size())));
        for (const auto &key : keys) { map.put(key); }
        return map;
    }
    void put(const QString &key) {
        if (capacity_ == 0) { resize(16); }
        auto &bucket = table_[index(key, capacity_)];
        if (std::find(bucket.begin(), bucket.end(), key) != bucket.end()) { return; }
        bucket.push_back(key);
        if (++size_ > capacity_ * 3 / 4) { resize(capacity_ * 2); }
    }
    void remove(const QString &key) {
        if (capacity_ == 0) { return; }
        auto &bucket = table_[index(key, capacity_)];
        const auto found = std::find(bucket.begin(), bucket.end(), key);
        if (found != bucket.end()) { bucket.erase(found); --size_; }
    }
    QStringList keys() const {
        QStringList result;
        for (const auto &bucket : table_) { for (const auto &key : bucket) { result.append(key); } }
        return result;
    }

private:
    explicit JavaStringMap(int capacity) { if (capacity) { resize(capacity); } }
    static int index(const QString &key, int capacity) {
        const auto hash = stringHash(key);
        return int((hash ^ (hash >> 16)) & quint32(capacity - 1));
    }
    void resize(int capacity) {
        std::vector<std::vector<QString>> table(capacity);
        for (const auto &bucket : table_) { for (const auto &key : bucket) { table[index(key, capacity)].push_back(key); } }
        table_ = std::move(table);
        capacity_ = capacity;
    }
    std::vector<std::vector<QString>> table_;
    int capacity_ = 0, size_ = 0;
};

// CompoundTag.clone(): a new HashMap filled in iteration order, recursively.
void cloneOrder(nbt::Tag &tag) {
    if (tag.type == nbt::Type::Compound) {
        auto map = JavaStringMap::empty();
        for (const auto &key : tag.keyOrder) { map.put(key); }
        tag.keyOrder = map.keys();
        for (auto &[name, child] : tag.fields) { cloneOrder(child); }
    } else if (tag.type == nbt::Type::List) {
        for (auto &child : tag.children) { cloneOrder(child); }
    }
}

// --- JNBT tags in Java projects -------------------------------------------------------------------------------------

std::optional<nbt::Tag> jnbt(const Object *value) {
    if (!value || value->kind != Object::Kind::Instance || !value->descriptor) { return std::nullopt; }
    const auto type = value->descriptor->text;
    nbt::Tag tag;
    const auto *payload = value->get("value");
    const auto primitive = [&]() { return payload ? payload->primitiveArray() : QByteArrayView{}; };
    if (type == u"org.jnbt.ByteTag") { tag.type = nbt::Type::Byte; tag.number = qint8(value->number("value")); }
    else if (type == u"org.jnbt.ShortTag") { tag.type = nbt::Type::Short; tag.number = qint16(value->number("value")); }
    else if (type == u"org.jnbt.IntTag") { tag.type = nbt::Type::Int; tag.number = qint32(value->number("value")); }
    else if (type == u"org.jnbt.LongTag") { tag.type = nbt::Type::Long; tag.number = value->number("value"); }
    else if (type == u"org.jnbt.FloatTag") { tag.type = nbt::Type::Float; tag.real = std::bit_cast<float>(quint32(value->number("value"))); }
    else if (type == u"org.jnbt.DoubleTag") { tag.type = nbt::Type::Double; tag.real = std::bit_cast<double>(quint64(value->number("value"))); }
    else if (type == u"org.jnbt.StringTag") { tag.type = nbt::Type::String; tag.text = payload ? payload->text : QString(); }
    else if (type == u"org.jnbt.ByteArrayTag") { tag.type = nbt::Type::Bytes; tag.bytes = primitive().toByteArray(); }
    else if (type == u"org.jnbt.IntArrayTag") {
        tag.type = nbt::Type::Ints;
        const auto bytes = primitive();
        for (qsizetype i = 0; i + 4 <= bytes.size(); i += 4) { tag.ints.append(qFromBigEndian<qint32>(bytes.data() + i)); }
    } else if (type == u"org.jnbt.LongArrayTag") {
        tag.type = nbt::Type::Longs;
        const auto bytes = primitive();
        for (qsizetype i = 0; i + 8 <= bytes.size(); i += 8) { tag.longs.append(qFromBigEndian<qint64>(bytes.data() + i)); }
    } else if (type == u"org.jnbt.ListTag") {
        tag.type = nbt::Type::List;
        static const std::map<QString, nbt::Type> elements{{"org.jnbt.ByteTag", nbt::Type::Byte}, {"org.jnbt.ShortTag", nbt::Type::Short},
            {"org.jnbt.IntTag", nbt::Type::Int}, {"org.jnbt.LongTag", nbt::Type::Long}, {"org.jnbt.FloatTag", nbt::Type::Float},
            {"org.jnbt.DoubleTag", nbt::Type::Double}, {"org.jnbt.ByteArrayTag", nbt::Type::Bytes}, {"org.jnbt.StringTag", nbt::Type::String},
            {"org.jnbt.ListTag", nbt::Type::List}, {"org.jnbt.CompoundTag", nbt::Type::Compound}, {"org.jnbt.IntArrayTag", nbt::Type::Ints},
            {"org.jnbt.LongArrayTag", nbt::Type::Longs}};
        if (const auto *element = value->get("type")) {
            const auto name = element->kind == Object::Kind::Class && element->descriptor ? element->descriptor->text : element->text;
            const auto found = elements.find(name);
            tag.element = found == elements.end() ? nbt::Type::End : found->second;
        }
        if (const auto *items = listItems(payload)) {
            for (const auto *item : items->children) {
                auto child = jnbt(item);
                if (!child) { return std::nullopt; }
                tag.children.push_back(std::move(*child));
            }
        }
    } else if (type == u"org.jnbt.CompoundTag") {
        tag.type = nbt::Type::Compound;
        QStringList keys;
        if (payload) {
            for (std::size_t i = 1; i < payload->children.size(); i += 2) {
                const auto *key = payload->children[i - 1];
                auto child = jnbt(payload->children[i]);
                if (!key || !child) { return std::nullopt; }
                tag.fields[key->text] = std::move(*child);
                keys.append(key->text);
            }
        }
        // HashMap.readObject re-inserts the serialized entries into a table sized for their count.
        tag.keyOrder = JavaStringMap::deserialized(keys).keys();
    } else {
        return std::nullopt;
    }
    return tag;
}

void readBlockEntities(const Object *list, CustomObject &object) {
    const auto *items = listItems(list);
    if (!items) { return; }
    const auto *elements = items->get("elements") ? items->get("elements") : items;
    for (const auto *item : elements->children) {
        if (!item) { continue; }
        auto tag = jnbt(item->get("tag"));
        if (tag && tag->type == nbt::Type::Compound) { object.blockEntities.append(nbt::write(*tag)); }
    }
}

// org.pepsoft.minecraft.Entity objects: their tag and relPos.
void readEntities(const Object *list, CustomObject &object) {
    const auto *items = listItems(list);
    if (!items) { return; }
    const auto *elements = items->get("elements") ? items->get("elements") : items;
    for (const auto *item : elements->children) {
        if (!item) { continue; }
        auto tag = jnbt(item->get("tag"));
        if (!tag || tag->type != nbt::Type::Compound) { continue; }
        ObjectEntity entity;
        entity.nbt = nbt::write(*tag);
        entity.deserialized = true;
        if (const auto *relPos = item->get("relPos")) {
            const auto values = relPos->primitiveArray();
            if (values.size() == 24) {
                for (int i = 0; i < 3; ++i) { entity.relPos[i] = std::bit_cast<double>(qFromBigEndian<quint64>(values.data() + 8 * i)); }
            }
        }
        object.entities.append(entity);
    }
}

ObjectVector guessOffset(const CustomObject &object, const std::function<bool(int, int, int)> &mask) {
    int offsetZ = INT_MIN, lowX = 0, highX = 0, lowY = 0, highY = 0;
    for (int z = 0; z < object.size.z && offsetZ == INT_MIN; ++z) {
        for (int x = 0; x < object.size.x; ++x) {
            for (int y = 0; y < object.size.y; ++y) {
                if (!mask(x, y, z)) { continue; }
                if (offsetZ == INT_MIN) {
                    offsetZ = z;
                    lowX = highX = x;
                    lowY = highY = y;
                } else {
                    if (x < lowX) { lowX = x; } else if (x > highX) { highX = x; }
                    if (y < lowY) { lowY = y; } else if (y > highY) { highY = y; }
                }
            }
        }
    }
    if (offsetZ == INT_MIN) { return {}; }
    return {-(lowX + highX) / 2, -(lowY + highY) / 2, -offsetZ};
}

bool isPlainAir(const TerrainMaterial &material) { return material.id == u"minecraft:air" && material.properties.isEmpty(); }

std::optional<CustomObject> readSchematic(const Object &value) {
    CustomObject object;
    object.kind = CustomObject::Kind::Schematic;
    if (const auto *name = value.get("name")) { object.name = name->text; }
    const int width = int(value.number("width")), length = int(value.number("length")), height = int(value.number("height"));
    allocate(object, {width, length, height});
    const auto blocks = value.get("blocks") ? value.get("blocks")->primitiveArray() : QByteArrayView{};
    const auto data = value.get("data") ? value.get("data")->primitiveArray() : QByteArrayView{};
    const auto add = value.get("addBlocks") ? value.get("addBlocks")->primitiveArray() : QByteArrayView{};
    const qsizetype count = qsizetype(width) * length * height;
    if (blocks.size() < count || data.size() < count) { return std::nullopt; }
    std::map<QString, int> palette;
    for (int z = 0; z < height; ++z) {
        for (int y = 0; y < length; ++y) {
            for (int x = 0; x < width; ++x) {
                const int offset = x + width * y + width * length * z;
                if (blocks[offset] == 0) { continue; }
                int id = quint8(blocks[offset]);
                if (!add.isEmpty() && offset / 2 < add.size()) {
                    id |= offset % 2 == 0 ? (quint8(add[offset / 2]) & 0x0f) << 8 : (quint8(add[offset / 2]) & 0xf0) << 4;
                }
                setBlock(object, palette, x, y, z, legacyTerrainMaterial(id, quint8(data[offset]) & 15));
            }
        }
    }
    readAttributes(value.get("attributes"), object.attributes);
    if (const auto *origin = value.get("origin")) {
        const auto at = point(*origin);
        object.attributes.offset = ObjectVector{-at.x, -at.y, -at.z};
    }
    if (value.number("version") < 1 && !value.get("attributes")) { return std::nullopt; }
    readBlockEntities(value.get("tileEntities"), object);
    readEntities(value.get("entities"), object);
    return object;
}

std::optional<CustomObject> readSchem(const Object &value) {
    CustomObject object;
    object.kind = CustomObject::Kind::Schem;
    if (const auto *name = value.get("name")) { object.name = name->text; }
    const int width = int(value.number("width")), length = int(value.number("length")), height = int(value.number("height"));
    allocate(object, {width, length, height});
    const auto *palette = value.get("palette");
    const auto blocks = value.get("blocks") ? value.get("blocks")->primitiveArray() : QByteArrayView{};
    if (!palette || blocks.size() < qsizetype(width) * length * height * 4) { return std::nullopt; }
    std::vector<std::optional<TerrainMaterial>> materials;
    for (const auto *entry : palette->children) {
        materials.push_back(entry ? std::optional(readJavaMaterial(*entry)) : std::nullopt);
    }
    std::map<QString, int> indexes;
    for (int z = 0; z < height; ++z) {
        for (int y = 0; y < length; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto index = qFromBigEndian<qint32>(blocks.data() + 4 * (x + y * width + z * width * length));
                if (index < 0 || index >= qint32(materials.size())) { return std::nullopt; }
                const auto &material = materials[index];
                if (!material || isPlainAir(*material)) { continue; }
                setBlock(object, indexes, x, y, z, *material);
            }
        }
    }
    readAttributes(value.get("attributes"), object.attributes);
    readBlockEntities(value.get("tileEntities"), object);
    return object;
}

std::optional<CustomObject> readStructure(const Object &value) {
    CustomObject object;
    object.kind = CustomObject::Kind::Structure;
    if (const auto *name = value.get("name")) { object.name = name->text; }
    const auto root = jnbt(value.get("root"));
    if (!root || root->type != nbt::Type::Compound || !root->fields.contains("size")) { return std::nullopt; }
    const auto &size = root->fields.at("size").children;
    if (size.size() != 3) { return std::nullopt; }
    allocate(object, {int(size[0].number), int(size[2].number), int(size[1].number)});
    const auto *blocks = value.get("blocks");
    if (!blocks) { return std::nullopt; }
    std::map<QString, int> palette;
    for (std::size_t i = 1; i < blocks->children.size(); i += 2) {
        const auto *key = blocks->children[i - 1];
        const auto *material = blocks->children[i];
        if (!key) { continue; }
        const auto at = point(*key);
        if (at.x < 0 || at.y < 0 || at.z < 0 || at.x >= object.size.x || at.y >= object.size.y || at.z >= object.size.z) { return std::nullopt; }
        // A null material keeps the position masked in without a block; treat it as air.
        setBlock(object, palette, at.x, at.y, at.z, material ? readJavaMaterial(*material) : resolveTerrainMaterial("minecraft:air", {}));
    }
    readAttributes(value.get("attributes"), object.attributes);
    object.ignoreAir = true;
    if (const auto *map = value.get("attributes")) {
        for (std::size_t i = 1; i < map->children.size(); i += 2) {
            if (map->children[i - 1] && map->children[i - 1]->text == u"Structure.ignoreAir") {
                if (const auto flag = boxed(map->children[i])) { object.ignoreAir = *flag != 0; }
            }
        }
    }
    readBlockEntities(value.get("tileEntities"), object);
    readEntities(value.get("entities"), object);
    return object;
}

std::optional<CustomObject> readBo3Object(const Object &value) {
    CustomObject object;
    object.kind = CustomObject::Kind::Bo3;
    if (const auto *name = value.get("name")) { object.name = name->text; }
    const auto *origin = value.get("origin");
    const auto *dimensions = value.get("dimensions");
    const auto *blocks = value.get("blocks");
    if (!origin || !dimensions || !blocks) { return std::nullopt; }
    const auto offset = point(*origin);
    allocate(object, point(*dimensions));
    std::map<QString, int> palette;
    for (std::size_t i = 1; i < blocks->children.size(); i += 2) {
        const auto *key = blocks->children[i - 1];
        const auto *spec = blocks->children[i];
        if (!key || !spec) { continue; }
        const auto *stored = spec->get("material");
        const auto *random = spec->get("randomBlocks");
        if (!stored && !random) { return std::nullopt; }
        const auto at = point(*key);
        const int x = at.x + offset.x, y = at.y + offset.y, z = at.z + offset.z;
        if (x < 0 || y < 0 || z < 0 || x >= object.size.x || y >= object.size.y || z >= object.size.z) { return std::nullopt; }
        if (!stored) {
            // Bo3BlockSpec.RandomBlock alternatives; all of their tile entities are placed whichever block is picked.
            QVector<CustomObject::RandomChoice> choices;
            for (const auto *alternative : random->children) {
                const auto *material = alternative ? alternative->get("material") : nullptr;
                if (!material) { return std::nullopt; }
                setBlock(object, palette, x, y, z, readJavaMaterial(*material));
                choices.append({object.blockAt(x, y, z), int(alternative->number("chance"))});
                if (const auto *entity = alternative->get("tileEntity")) {
                    if (auto tag = jnbt(entity->get("tag")); tag && tag->type == nbt::Type::Compound) {
                        for (const auto &[field, number] : std::initializer_list<std::pair<const char *, int>>{{"x", x}, {"y", z}, {"z", y}}) {
                            tag->fields[field] = nbt::integer(number);
                        }
                        object.blockEntities.append(nbt::write(*tag));
                    }
                }
            }
            if (choices.isEmpty()) { return std::nullopt; }
            object.blocks[(qsizetype(x) * object.size.y + y) * object.size.z + z] = CustomObject::RandomBlock + qint32(object.randomBlocks.size());
            object.randomBlocks.append(choices);
            continue;
        }
        setBlock(object, palette, x, y, z, readJavaMaterial(*stored));
        if (const auto *entity = spec->get("tileEntity")) {
            if (auto tag = jnbt(entity->get("tag")); tag && tag->type == nbt::Type::Compound) {
                for (const auto &[field, number] : std::initializer_list<std::pair<const char *, int>>{{"x", x}, {"y", z}, {"z", y}}) {
                    tag->fields[field] = nbt::integer(number);
                }
                object.blockEntities.append(nbt::write(*tag));
            }
        }
    }
    readAttributes(value.get("attributes"), object.attributes);
    return object;
}

} // namespace

TerrainMaterial rotateMaterial(const TerrainMaterial &material, int steps, bool nameBased) {
    if (steps % 4 == 0) { return material; }
    auto list = schemes(material);
    if (list.empty()) { return material; }
    if (!nameBased) {
        std::erase_if(list, [&](Scheme scheme) {
            return !legacy(rotateWith(material, scheme, 1)) || !legacy(rotateWith(material, scheme, 2)) || !legacy(rotateWith(material, scheme, 3));
        });
    }
    auto result = material;
    for (const auto scheme : list) { result = rotateWith(result, scheme, steps); }
    return result;
}

TerrainMaterial invertMaterial(const TerrainMaterial &material, bool nameBased) {
    if (material.properties.isEmpty()) { return material; }
    enum class Vertical { None, Half, Type, Up, UpDown, Direction } scheme = Vertical::None;
    if (hasValue(material, "half", {"top", "bottom"})) { scheme = Vertical::Half; }
    else if (hasValue(material, "up", {"true", "false"})) { scheme = hasValue(material, "down", {"true", "false"}) ? Vertical::UpDown : Vertical::Up; }
    else if (hasValue(material, "type", {"top", "bottom"})) { scheme = Vertical::Type; }
    else if (hasValue(material, "vertical_direction", {"up", "down"})) { scheme = Vertical::Direction; }
    const auto flip = [&](const char *name, const char *one, const char *other) {
        return withProperty(material, name, material.properties.value(name) == QLatin1String(one) ? other : one);
    };
    TerrainMaterial inverted;
    switch (scheme) {
        case Vertical::None: return material;
        case Vertical::Half: inverted = flip("half", "top", "bottom"); break;
        case Vertical::Type: inverted = flip("type", "top", "bottom"); break;
        case Vertical::Up: inverted = flip("up", "true", "false"); break;
        case Vertical::UpDown:
            inverted = withProperty(withProperty(material, "up", material.properties.value("down")), "down", material.properties.value("up"));
            break;
        case Vertical::Direction:
            // Java's legacy check has no case for vertical_direction; that block has no block ID anyway.
            if (!nameBased) { return material; }
            inverted = flip("vertical_direction", "up", "down");
            break;
    }
    if (!nameBased && !legacy(inverted)) { return material; }
    return inverted;
}

InvertedObjectWorld::InvertedObjectWorld(ObjectWorld &world, int delta)
    : world_(world), maxZ_(world.maxHeight() + world.minHeight() - delta - 1),
      air_(describeBlock(resolveTerrainMaterial("minecraft:air", {}))) {}

const ObjectBlock &InvertedObjectWorld::blockAt(int x, int y, int z) {
    if (!inside(z)) { return air_; }
    const auto &block = world_.blockAt(x, y, maxZ_ - z);
    auto flipped = invertMaterial(block.material, nameBased());
    if (flipped == block.material) { return block; }
    const auto key = materialKey(flipped);
    auto found = inverted_.find(key);
    if (found == inverted_.end()) { found = inverted_.emplace(key, describeBlock(flipped)).first; }
    return found->second;
}

void InvertedObjectWorld::setBlock(int x, int y, int z, const TerrainMaterial &material) {
    if (inside(z)) { world_.setBlock(x, y, maxZ_ - z, invertMaterial(material, nameBased())); }
}

int InvertedObjectWorld::highestNonAirBlock(int x, int y) {
    const int highest = world_.highestNonAirBlock(x, y);
    if (highest < 0) { return std::numeric_limits<int>::min(); }
    for (int z = minHeight(); z < highest; ++z) {
        const auto &block = world_.blockAt(x, y, z);
        if (!(block.named(u"minecraft:air") && block.material.properties.isEmpty())) { return maxZ_ - z; }
    }
    return maxZ_ - highest;
}

void InvertedObjectWorld::addEntity(double x, double y, double height, const QByteArray &compound) {
    world_.addEntity(x, y, maxZ_ - height, compound);
}

void InvertedObjectWorld::addBlockEntity(int x, int y, const QByteArray &compound) {
    auto tag = nbt::read(compound);
    const auto found = tag.fields.find("y");
    if (found == tag.fields.end()) { return; }
    const int height = int(found->second.number);
    if (height > maxZ_) { return; }
    found->second = nbt::integer(maxZ_ - height);
    world_.addBlockEntity(x, y, nbt::write(tag));
}

TerrainMaterial mirrorMaterial(const TerrainMaterial &material, int axis, bool nameBased) {
    auto list = schemes(material);
    if (list.empty()) { return material; }
    if (!nameBased) {
        // Direction.NORTH and Direction.EAST.
        std::erase_if(list, [&](Scheme scheme) { return !legacy(mirrorWith(material, scheme, 0)) || !legacy(mirrorWith(material, scheme, 1)); });
    }
    auto result = material;
    for (const auto scheme : list) { result = mirrorWith(result, scheme, axis); }
    return result;
}

namespace {
std::mutex bo3RandomLock;
JavaRandom &bo3Random() {
    static JavaRandom random(QDateTime::currentMSecsSinceEpoch() ^ qint64(QRandomGenerator::global()->generate64()));
    return random;
}
} // namespace

namespace {
std::mutex uuidLock;
std::optional<JavaRandom> uuidRandom;
// The entities whose own compound WorldPainter has given a UUID during this export: setUUID changes the object's map,
// and later clones of it carry the keys.
std::set<std::pair<const void *, int>> mutatedEntities;
} // namespace

void seedEntityUuids(std::optional<qint64> seed) {
    std::lock_guard lock(uuidLock);
    uuidRandom = seed ? std::optional(JavaRandom(*seed)) : std::nullopt;
    mutatedEntities.clear();
}

// UUID.randomUUID: 16 random bytes with the version 4 and IETF variant bits set; most and least significant halves.
std::pair<qint64, qint64> nextEntityUuid() {
    std::array<quint8, 16> bytes{};
    {
        std::lock_guard lock(uuidLock);
        if (uuidRandom) {
            uuidRandom->nextBytes(bytes.data(), int(bytes.size()));
        } else {
            QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), 4);
        }
    }
    bytes[6] = quint8((bytes[6] & 0x0f) | 0x40);
    bytes[8] = quint8((bytes[8] & 0x3f) | 0x80);
    quint64 most = 0, least = 0;
    for (int i = 0; i < 8; ++i) { most = (most << 8) | bytes[i]; }
    for (int i = 8; i < 16; ++i) { least = (least << 8) | bytes[i]; }
    return {qint64(most), qint64(least)};
}

void seedBo3Random(qint64 seed) {
    std::lock_guard lock(bo3RandomLock);
    bo3Random() = JavaRandom(seed);
}

qint32 PlacedObject::material(qint32 value) const {
    if (value < CustomObject::RandomBlock) { return value; }
    const auto &choices = randomBlocks[value - CustomObject::RandomBlock];
    std::lock_guard lock(bo3RandomLock);
    for (const auto &choice : choices) {
        if (choice.chance >= 100 || bo3Random().nextInt(100) < choice.chance) { return choice.palette; }
    }
    return choices.back().palette;
}

PlacedObject placeObject(const CustomObject &object) {
    PlacedObject placed{object.size, object.attributes, object.blocks, object.palette, {}, object.randomBlocks};
    if (object.ignoreAir) {
        for (auto &block : placed.blocks) {
            if (block >= 0 && block < CustomObject::RandomBlock && isPlainAir(object.palette[block])) { block = -1; }
        }
    }
    for (const auto &entity : object.blockEntities) { placed.blockEntities.push_back(nbt::read(entity)); }
    for (int i = 0; i < object.entities.size(); ++i) {
        const auto &entity = object.entities[i];
        placed.entities.push_back({nbt::read(entity.nbt), entity.relPos, entity.deserialized, {}, &object, i});
    }
    return placed;
}

namespace {

// TileEntity.setX/setY/setZ: replace the value, or add the key to the HashMap.
void setInt(nbt::Tag &tag, const QString &key, int value) {
    if (!tag.fields.contains(key)) {
        auto map = JavaStringMap::empty();
        for (const auto &name : tag.keyOrder) { map.put(name); }
        map.put(key);
        tag.keyOrder = map.keys();
    }
    tag.fields[key] = nbt::integer(value);
}

int intField(const nbt::Tag &tag, const char *key) {
    const auto found = tag.fields.find(key);
    return found == tag.fields.end() ? 0 : int(found->second.number);
}

// --- Entities (org.pepsoft.minecraft.Entity) ---------------------------------------------------------------------

// How WorldPainter holds an entity's compound: its own map (new HashMap(map) for a file, HashMap.readObject for a
// project) or a clone (CompoundTag.clone, a default HashMap).
enum class MapState { Loaded, Deserialized, Cloned };

JavaStringMap mapOf(const nbt::Tag &tag, MapState state) {
    switch (state) {
        case MapState::Loaded: return JavaStringMap::copyOf(tag.keyOrder);
        case MapState::Deserialized: return JavaStringMap::deserialized(tag.keyOrder);
        case MapState::Cloned: break;
    }
    auto map = JavaStringMap::empty();
    for (const auto &key : tag.keyOrder) { map.put(key); }
    return map;
}

void putEntityKey(nbt::Tag &tag, MapState state, const QString &key, nbt::Tag value) {
    if (!tag.fields.contains(key)) {
        auto map = mapOf(tag, state);
        map.put(key);
        tag.keyOrder = map.keys();
    }
    tag.fields[key] = std::move(value);
}

void removeEntityKey(nbt::Tag &tag, const QString &key) {
    if (tag.fields.erase(key)) { tag.keyOrder.removeAll(key); }
}

// MathUtils.mod(float, float).
float javaMod(float a, float b) {
    if (a < 0) { return a + float(std::ceil(double(-a / b))) * b; }
    if (a >= b) { return a - float(std::floor(double(a / b))) * b; }
    return a;
}

std::array<float, 2> rotationOf(const nbt::Tag &tag) {
    std::array<float, 2> rotation{};
    if (const auto found = tag.fields.find("Rotation"); found != tag.fields.end() && found->second.type == nbt::Type::List) {
        for (int i = 0; i < 2 && i < int(found->second.children.size()); ++i) { rotation[i] = float(found->second.children[i].real); }
    }
    return rotation;
}

nbt::Tag floatList(std::initializer_list<float> values) {
    nbt::Tag::List children;
    for (const float value : values) { children.push_back(nbt::floating(value)); }
    return nbt::list(nbt::Type::Float, std::move(children));
}

nbt::Tag doubleList(std::initializer_list<double> values) {
    nbt::Tag::List children;
    for (const double value : values) { children.push_back(nbt::decimal(value)); }
    return nbt::list(nbt::Type::Double, std::move(children));
}

std::optional<int> byteField(const nbt::Tag &tag, const char *key) {
    const auto found = tag.fields.find(key);
    if (found == tag.fields.end()) { return std::nullopt; }
    return int(qint8(found->second.number));
}

// Entity.rotate on a clone.
void rotateEntity(nbt::Tag &tag, int steps) {
    auto rotation = rotationOf(tag);
    rotation[0] = javaMod(rotation[0] + float(steps) * 90.0f, 360.0f);
    putEntityKey(tag, MapState::Cloned, "Rotation", floatList({rotation[0], rotation[1]}));
    if (const auto facing = byteField(tag, "facing"); facing && *facing >= 0 && *facing <= 3) {
        putEntityKey(tag, MapState::Cloned, "facing", nbt::byte(qint8((*facing + steps) & 3)));
    }
    if (const auto facing = byteField(tag, "Facing"); facing && *facing >= 2 && *facing <= 5) {
        static constexpr int Values[]{3, 4, 2, 5};
        const int index = int(std::find(std::begin(Values), std::end(Values), *facing) - std::begin(Values));
        putEntityKey(tag, MapState::Cloned, "Facing", nbt::byte(qint8(Values[(index + steps) & 3])));
    }
}

// Entity.mirror on a clone.
void mirrorEntity(nbt::Tag &tag, bool yAxis) {
    std::array<double, 3> velocity{};
    if (const auto found = tag.fields.find("Motion"); found != tag.fields.end() && found->second.type == nbt::Type::List) {
        for (int i = 0; i < 3 && i < int(found->second.children.size()); ++i) { velocity[i] = found->second.children[i].real; }
    }
    if (yAxis) { velocity[2] = -velocity[2]; } else { velocity[0] = -velocity[0]; }
    putEntityKey(tag, MapState::Cloned, "Motion", doubleList({velocity[0], velocity[1], velocity[2]}));
    auto rotation = rotationOf(tag);
    rotation[0] = yAxis ? javaMod(180.0f - rotation[0], 360.0f) : javaMod(-rotation[0], 360.0f);
    putEntityKey(tag, MapState::Cloned, "Rotation", floatList({rotation[0], rotation[1]}));
    if (const auto facing = byteField(tag, "facing")) {
        int value = *facing;
        if (yAxis) { value = value == 0 ? 2 : value == 2 ? 0 : value; } else { value = value == 1 ? 3 : value == 3 ? 1 : value; }
        putEntityKey(tag, MapState::Cloned, "facing", nbt::byte(qint8(value)));
    }
    if (const auto facing = byteField(tag, "Facing")) {
        int value = *facing;
        if (yAxis) { value = value == 2 ? 3 : value == 3 ? 2 : value; } else { value = value == 4 ? 5 : value == 5 ? 4 : value; }
        putEntityKey(tag, MapState::Cloned, "Facing", nbt::byte(qint8(value)));
    }
}

// Entity.setUUID.
void setEntityUuid(nbt::Tag &tag, MapState state, std::pair<qint64, qint64> uuid) {
    putEntityKey(tag, state, "UUIDMost", nbt::longInt(uuid.first));
    putEntityKey(tag, state, "UUIDLeast", nbt::longInt(uuid.second));
    removeEntityKey(tag, "UUID");
}

} // namespace

PlacedObject transformObject(const PlacedObject &object, int mirror, int rotateSteps, bool nameBased) {
    PlacedObject current = object;
    const auto setOffset = [](CustomObjectAttributes &attributes, ObjectVector offset) {
        if (offset.x || offset.y || offset.z) { attributes.offset = offset; } else { attributes.offset.reset(); }
    };
    if (mirror) {
        const bool yAxis = mirror == 2;
        PlacedObject next{current.size, current.attributes, QVector<qint32>(current.blocks.size()), current.palette, current.blockEntities, current.randomBlocks};
        const auto dims = current.size;
        for (auto &entity : next.blockEntities) {
            cloneOrder(entity);
            if (yAxis) { setInt(entity, "z", dims.y - intField(entity, "z") - 1); }
            else { setInt(entity, "x", dims.x - intField(entity, "x") - 1); }
        }
        // MirroredObject.getEntities.
        next.entities = current.entities;
        for (auto &entity : next.entities) {
            entity.ops.emplace_back(0, yAxis ? 1 : 0);
            if (yAxis) { entity.relPos[2] = dims.y - entity.relPos[2]; } else { entity.relPos[0] = dims.x - entity.relPos[0]; }
        }
        const auto offset = current.offset();
        setOffset(next.attributes, yAxis ? ObjectVector{offset.x, -(dims.y - (-offset.y) - 1), offset.z}
                                         : ObjectVector{-(dims.x - (-offset.x) - 1), offset.y, offset.z});
        for (auto &material : next.palette) { material = mirrorMaterial(material, yAxis ? 1 : 0, nameBased); }
        for (int x = 0; x < dims.x; ++x) {
            for (int y = 0; y < dims.y; ++y) {
                for (int z = 0; z < dims.z; ++z) {
                    next.blocks[(qsizetype(x) * dims.y + y) * dims.z + z] =
                        yAxis ? current.blockAt(x, dims.y - y - 1, z) : current.blockAt(dims.x - x - 1, y, z);
                }
            }
        }
        current = std::move(next);
    }
    const int steps = rotateSteps & 3;
    if (steps) {
        const auto orig = current.size;
        auto offset = current.offset();
        ObjectVector dims = steps % 2 ? ObjectVector{orig.y, orig.x, orig.z} : orig;
        switch (steps) {
            case 1: offset = {-(orig.y - (-offset.y) - 1), offset.x, offset.z}; break;
            case 2: offset = {-(orig.x - (-offset.x) - 1), -(orig.y - (-offset.y) - 1), offset.z}; break;
            case 3: offset = {offset.y, -(orig.x - (-offset.x) - 1), offset.z}; break;
        }
        PlacedObject next{dims, current.attributes, QVector<qint32>(current.blocks.size()), current.palette, current.blockEntities, current.randomBlocks};
        setOffset(next.attributes, offset);
        // RotatedObject.getEntities.
        next.entities = current.entities;
        for (auto &entity : next.entities) {
            entity.ops.emplace_back(1, steps);
            const auto orig = entity.relPos;
            switch (steps) {
                case 1: entity.relPos[0] = dims.x - orig[2]; entity.relPos[2] = orig[0]; break;
                case 2: entity.relPos[0] = dims.x - orig[0]; entity.relPos[2] = dims.y - orig[2]; break;
                case 3: entity.relPos[0] = orig[2]; entity.relPos[2] = dims.y - orig[0]; break;
            }
        }
        for (auto &entity : next.blockEntities) {
            cloneOrder(entity);
            const int ex = intField(entity, "x"), ez = intField(entity, "z");
            switch (steps) {
                case 1: setInt(entity, "x", dims.x - ez - 1); setInt(entity, "z", ex); break;
                case 2: setInt(entity, "x", dims.x - ex - 1); setInt(entity, "z", dims.y - ez - 1); break;
                case 3: setInt(entity, "x", ez); setInt(entity, "z", dims.y - ex - 1); break;
            }
        }
        for (auto &material : next.palette) { material = rotateMaterial(material, steps, nameBased); }
        for (int x = 0; x < dims.x; ++x) {
            for (int y = 0; y < dims.y; ++y) {
                for (int z = 0; z < dims.z; ++z) {
                    qint32 block = -1;
                    switch (steps) {
                        case 1: block = current.blockAt(y, dims.x - x - 1, z); break;
                        case 2: block = current.blockAt(dims.x - x - 1, dims.y - y - 1, z); break;
                        case 3: block = current.blockAt(dims.y - y - 1, x, z); break;
                    }
                    next.blocks[(qsizetype(x) * dims.y + y) * dims.z + z] = block;
                }
            }
        }
        current = std::move(next);
    }
    return current;
}

std::optional<nbt::Tag> readJavaNbtTag(const Object *object) { return jnbt(object); }

std::optional<CustomObject> readJavaCustomObject(const Object &value) {
    const auto flagged = [](std::optional<CustomObject> object) {
        if (object) {
            object->deserializedNames.clear();
            for (const auto &material : object->palette) { object->deserializedNames.append(!preexistingMaterial(material)); }
        }
        return object;
    };
    try {
        if (value.is("org.pepsoft.worldpainter.layers.bo2.Bo2Object")) { return flagged(readBo2Object(value)); }
        if (value.is("org.pepsoft.worldpainter.layers.bo2.Schematic")) { return flagged(readSchematic(value)); }
        if (value.is("org.pepsoft.worldpainter.layers.bo2.Schem")) { return flagged(readSchem(value)); }
        if (value.is("org.pepsoft.worldpainter.layers.bo2.Structure")) { return flagged(readStructure(value)); }
        if (value.is("org.pepsoft.worldpainter.layers.bo2.Bo3Object")) { return flagged(readBo3Object(value)); }
    } catch (const std::exception &) {}
    return std::nullopt;
}

namespace {

std::optional<quint32> javaKeyHash(const Object *key) {
    if (!key) { return 0u; }
    if (key->kind == Object::Kind::String) { return stringHash(key->text); }
    if (key->is("javax.vecmath.Point3i") || key->is("javax.vecmath.Tuple3i")) {
        qint64 bits = 1;
        bits = 31 * bits + qint32(key->number("x"));
        bits = 31 * bits + qint32(key->number("y"));
        bits = 31 * bits + qint32(key->number("z"));
        return quint32(qint32(bits ^ (bits >> 32)));
    }
    return std::nullopt;
}

class Reserializer {
public:
    explicit Reserializer(java::Stream &stream) : stream_(stream) {}
    const Object *copy(const Object *value) {
        if (!value || value->kind == Object::Kind::Descriptor || value->kind == Object::Kind::String ||
            value->kind == Object::Kind::Enum || value->kind == Object::Kind::Class) {
            return value;
        }
        if (const auto found = copies_.find(value); found != copies_.end()) { return found->second; }
        // Material.readResolve returns the single instance for an identity, with the legacy block ID and data value
        // Material.get picks for it.
        std::optional<QString> materialIdentity;
        if (value->is("org.pepsoft.minecraft.Material") && value->get("identity")) {
            const auto material = readJavaMaterial(*value);
            materialIdentity = materialKey(material);
            if (const auto canonical = materials_.find(*materialIdentity); canonical != materials_.end()) {
                copies_.emplace(value, canonical->second);
                return canonical->second;
            }
        }
        auto &result = stream_.create(value->kind);
        result = *value;
        copies_.emplace(value, &result);
        for (auto &[name, field] : result.fields) { field = copy(field); }
        for (auto &[field, object] : result.shadowFields) { object = copy(object); }
        for (auto &child : result.children) { child = copy(child); }
        for (auto &annotation : result.annotations) { annotation.object = copy(annotation.object); }
        if (result.is("java.util.HashMap")) { rebuild(result); }
        if (materialIdentity && preexistingMaterial(readJavaMaterial(*value))) {
            // The instance WorldPainter created at startup: its identity holds interned strings, not the ones read
            // from the project.
            if (const auto *identity = value->get("identity")) { result.fields["identity"] = startupIdentity(*identity); }
        }
        if (materialIdentity) {
            const auto material = readJavaMaterial(*value);
            result.scalars["blockType"] = material.blockType;
            result.scalars["data"] = material.blockData;
            materials_.emplace(*materialIdentity, &result);
        }
        return &result;
    }

private:
    const Object *interned(const Object *text) {
        if (!text || text->kind != Object::Kind::String) { return text; }
        auto found = interned_.find(text->text);
        if (found == interned_.end()) {
            auto &copy = stream_.create(Object::Kind::String);
            copy = *text;
            found = interned_.emplace(text->text, &copy).first;
        }
        return found->second;
    }
    const Object *fresh(const Object *text) {
        if (!text || text->kind != Object::Kind::String) { return text; }
        auto &copy = stream_.create(Object::Kind::String);
        copy = *text;
        return &copy;
    }
    const Object *startupIdentity(const Object &identity) {
        auto &result = stream_.create(identity.kind);
        result = identity;
        result.fields["name"] = interned(identity.get("name"));
        if (const auto *properties = identity.get("properties")) {
            auto &map = stream_.create(properties->kind);
            map = *properties;
            for (std::size_t i = 0; i < map.children.size(); ++i) {
                map.children[i] = i % 2 == 0 ? interned(map.children[i]) : fresh(map.children[i]);
            }
            for (std::size_t i = 1, child = 0; i < map.annotations.size(); ++i, ++child) {
                map.annotations[i].object = map.children[child];
            }
            if (map.is("java.util.HashMap")) { rebuild(map); }
            result.fields["properties"] = &map;
        }
        return &result;
    }

    static void rebuild(Object &map) {
        std::vector<std::pair<const Object *, const Object *>> entries;
        for (std::size_t i = 1; i < map.children.size(); i += 2) { entries.emplace_back(map.children[i - 1], map.children[i]); }
        const auto count = int(entries.size());
        int capacity = 16;
        if (count > 0) {
            capacity = readCapacity(count);
            if (std::all_of(entries.begin(), entries.end(), [](const auto &entry) { return javaKeyHash(entry.first).has_value(); })) {
                const auto bucket = [capacity](const Object *key) {
                    const auto hash = *javaKeyHash(key);
                    return (hash ^ (hash >> 16)) & quint32(capacity - 1);
                };
                std::stable_sort(entries.begin(), entries.end(), [&](const auto &a, const auto &b) { return bucket(a.first) < bucket(b.first); });
            }
        }
        map.scalars["threshold"] = count > 0 ? qint64(float(capacity) * 0.75f) : 0;
        QByteArray header(8, Qt::Uninitialized);
        qToBigEndian(quint32(capacity), header.data());
        qToBigEndian(quint32(count), header.data() + 4);
        const auto *declaring = map.annotations.empty() ? nullptr : map.annotations.front().declaringClass;
        map.annotations = {{.block = std::move(header), .declaringClass = declaring}};
        map.children.clear();
        for (const auto &[key, value] : entries) {
            map.annotations.push_back({.object = key, .declaringClass = declaring});
            map.annotations.push_back({.object = value, .declaringClass = declaring});
            map.children.push_back(key);
            map.children.push_back(value);
        }
    }

    java::Stream &stream_;
    std::map<const Object *, const Object *> copies_;
    std::map<QString, const Object *> materials_;
    std::map<QString, const Object *> interned_;
};

} // namespace

QByteArray reserializeJavaLayer(const Object &layer) {
    java::Stream stream;
    Reserializer copier(stream);
    stream.roots = {copier.copy(&layer)};
    return java::write(stream);
}

bool isCustomObjectLayer(const Object &layer) { return layer.is("org.pepsoft.worldpainter.layers.Bo2Layer"); }

std::optional<CustomObjectLayer> readCustomObjectLayer(const Object &layer) {
    CustomObjectLayer result;
    if (const auto *name = layer.get("name")) { result.name = name->text; }
    if (const auto *description = layer.get("description")) { result.description = description->text; }
    if (const auto *palette = layer.get("palette")) { result.palette = palette->text; }
    else { result.palette = QString(); }
    if (const auto *index = layer.get("index")) { result.exportIndex = int(index->number("value")); }
    if (const auto *index = layer.get("paletteIndex")) { result.paletteIndex = int(index->number("value")); }
    // CustomLayer and Bo2Layer both declare "colour"; the scalars hold the (deprecated) Bo2Layer value.
    int layerVersion = 4;
    for (const auto &[field, value] : layer.shadowScalars) {
        if (field->name == "colour") { result.color = QRgb(value); }
        if (field->name == "version") { layerVersion = int(value); }
    }
    if (layer.scalars.contains("version")) { layerVersion = int(layer.number("version")); }
    if (const auto legacyColour = layer.number("colour"); legacyColour != 0) { result.color = QRgb(legacyColour) | 0xff000000; }
    result.opacity = layerVersion < 4 ? 1 : std::bit_cast<float>(quint32(layer.number("opacity", 0x3f800000)));
    if (!std::isfinite(result.opacity)) { return std::nullopt; }
    result.biome = layerVersion < 1 ? -1 : int(layer.number("biome", -1));
    result.hidden = layer.number("hide");
    result.exportLayer = layerVersion < 3 || layer.number("export");
    result.discrete = layer.number("discrete");
    result.density = int(layer.number("density"));
    if (result.density == 0) { result.density = 20; }
    result.gridX = int(layer.number("gridX"));
    result.gridY = int(layer.number("gridY"));
    if (result.gridX == 0) { result.gridX = 1; result.gridY = 1; }
    result.randomDisplacement = int(layer.number("randomDisplacement"));
    const auto *provider = layer.get("objectProvider");
    if (!provider) { return std::nullopt; }
    if (provider->is("org.pepsoft.worldpainter.layers.bo2.Bo2ObjectTube")) {
        if (const auto *name = provider->get("name")) { result.providerName = name->text; }
        const auto *items = listItems(provider->get("objects"));
        if (!items) { return std::nullopt; }
        for (const auto *item : items->children) {
            if (!item) { return std::nullopt; }
            auto object = readJavaCustomObject(*item);
            if (!object) { return std::nullopt; }
            // Kept so that Java saves can take the object over as Java wrote it.
            object->java = reserializeJavaLayer(*item);
            result.objects.push_back(std::move(*object));
        }
    } else if (auto object = readJavaCustomObject(*provider)) {
        // A single object acts as its own provider.
        object->java = reserializeJavaLayer(*provider);
        result.providerName = object->name;
        result.objects.push_back(std::move(*object));
    } else {
        return std::nullopt;
    }
    if (result.objects.isEmpty()) { return std::nullopt; }
    return result;
}

bool validCustomObjectLayer(const CustomObjectLayer &layer) {
    if (layer.name.trimmed().isEmpty() || layer.objects.isEmpty() || layer.density < 1 || layer.density > 1000000 || layer.gridX < 1 ||
        layer.gridY < 1 || layer.randomDisplacement < 0 || !std::isfinite(layer.opacity)) {
        return false;
    }
    for (const auto &object : layer.objects) {
        if (object.size.x <= 0 || object.size.y <= 0 || object.size.z <= 0 ||
            object.blocks.size() != qsizetype(object.size.x) * object.size.y * object.size.z || object.attributes.frequency < 0) {
            return false;
        }
        for (const auto block : object.blocks) {
            if (block >= CustomObject::RandomBlock) {
                if (block - CustomObject::RandomBlock >= object.randomBlocks.size()) { return false; }
            } else if (block < -1 || block >= object.palette.size()) { return false; }
        }
    }
    return true;
}

// --- Export -------------------------------------------------------------------------------------------------------

namespace {

class ObjectProvider {
public:
    explicit ObjectProvider(const CustomObjectLayer &layer) {
        // Bo2ObjectTube: a TreeMap of cumulative frequencies; later objects replace earlier ones with the same key.
        for (int i = 0; i < layer.objects.size(); ++i) {
            total_ += layer.objects[i].attributes.frequency;
            weighted_[total_] = i;
        }
    }
    void setSeed(qint64 seed) { random_.setSeed(seed); }
    int next() {
        const int value = random_.nextInt(total_);
        return weighted_.lower_bound(value)->second;
    }
    bool empty() const { return total_ <= 0; }

private:
    std::map<int, int> weighted_;
    int total_ = 0;
    JavaRandom random_{0};
};

// WPObjectUtils.wouldConnect. It compares block names by reference, so a material read from a Java project (with an
// uninterned name) only matches materials with the same identity.
bool wouldConnect(const ObjectBlock &one, const ObjectBlock &two, const QSet<QString> &deserialized) {
    const auto connecting = [](const TerrainMaterial &material) {
        return material.id.endsWith(u"_fence") || material.id.endsWith(u"glass_pane") || material.id == u"minecraft:iron_bars";
    };
    if (one.info.veryInsubstantial || two.info.veryInsubstantial) { return false; }
    if (connecting(one.material) || one.named(u"minecraft:cobblestone_wall") || connecting(two.material) ||
        two.named(u"minecraft:cobblestone_wall")) {
        const bool sameName = one.material.id == two.material.id &&
            (deserialized.isEmpty() || deserialized.contains(materialKey(one.material)) == deserialized.contains(materialKey(two.material)));
        return sameName || (one.solid() && one.opaque()) || (two.solid() && two.opaque());
    }
    return false;
}

struct ExportContext {
    const World &world;
    ObjectWorld &target;
    bool bottomless;
    QSet<QString> deserialized;
    std::function<int(int x, int y)> heights = {};
    int terrainHeight(int x, int y) const {
        if (heights) { return heights(x, y); }
        const QPoint point(x, y);
        return world.contains(point) ? blockHeight(world.at(point)) : std::numeric_limits<int>::min();
    }
    int waterLevel(int x, int y) const {
        const QPoint point(x, y);
        return world.contains(point) ? world.at(point).water : std::numeric_limits<int>::min();
    }
    bool lava(int x, int y) const {
        const QPoint point(x, y);
        return world.contains(point) && (world.at(point).layers & quint8(Layer::Lava));
    }
};

bool isRoom(ExportContext &context, const PlacedObject &object, int x, int y, int z, bool floating) {
    auto &world = context.target;
    const auto dims = object.size;
    const auto offset = object.offset();
    const int collision = object.attributes.collisionMode, minHeight = world.minHeight(), maxHeight = world.maxHeight();
    const bool collideWithFloor = !object.attributes.spawnOnWaterNoCollide;
    const int minZ = minHeight + (context.bottomless ? 0 : 1);
    if (qint64(z) + dims.z - 1 + offset.z >= maxHeight) { return false; }
    if (qint64(z) + dims.z - 1 + offset.z < minHeight) { return false; }
    if (!floating && collision == CustomObjectAttributes::CollideNone) { return true; }
    std::vector<ObjectBlock> described(object.palette.size());
    std::vector<bool> known(object.palette.size());
    const auto describe = [&](qint32 index) -> const ObjectBlock & {
        if (!known[index]) { described[index] = describeBlock(object.palette[index]); known[index] = true; }
        return described[index];
    };
    for (int dx = 0; dx < dims.x; ++dx) {
        for (int dy = 0; dy < dims.y; ++dy) {
            const int worldX = x + dx + offset.x, worldY = y + dy + offset.y;
            const int terrainHeight = context.terrainHeight(worldX, worldY);
            for (int dz = 0; dz < dims.z; ++dz) {
                const auto value = object.blockAt(dx, dy, dz);
                if (value < 0) { continue; }
                const auto &block = describe(object.material(value));
                if (block.info.veryInsubstantial) { continue; }
                const int worldZ = z + dz + offset.z;
                if (worldZ < minZ || worldZ >= maxHeight) { return false; }
                if (!floating) {
                    if (worldZ > terrainHeight) {
                        const auto existing = world.blockAt(worldX, worldY, worldZ);
                        if (collision == CustomObjectAttributes::CollideAll
                                ? (!existing.empty && !existing.named(u"minecraft:water") && !existing.named(u"minecraft:lava"))
                                : !existing.info.veryInsubstantial) {
                            return false;
                        }
                        if (wouldConnect(block, world.blockAt(worldX - 1, worldY, worldZ), context.deserialized) || wouldConnect(block, world.blockAt(worldX, worldY - 1, worldZ), context.deserialized) ||
                            wouldConnect(block, world.blockAt(worldX + 1, worldY, worldZ), context.deserialized) || wouldConnect(block, world.blockAt(worldX, worldY + 1, worldZ), context.deserialized)) {
                            return false;
                        }
                    }
                } else {
                    if (worldZ <= terrainHeight && collideWithFloor) { return false; }
                    if (worldZ > terrainHeight && collision != CustomObjectAttributes::CollideNone) {
                        const auto existing = world.blockAt(worldX, worldY, worldZ);
                        const bool airOrFluid = existing.named(u"minecraft:air") || existing.named(u"minecraft:water") ||
                                                existing.named(u"minecraft:lava");
                        if (collision == CustomObjectAttributes::CollideAll ? !airOrFluid : !existing.info.veryInsubstantial) { return false; }
                        if (wouldConnect(block, world.blockAt(worldX - 1, worldY, worldZ), context.deserialized) || wouldConnect(block, world.blockAt(worldX, worldY - 1, worldZ), context.deserialized) ||
                            wouldConnect(block, world.blockAt(worldX + 1, worldY, worldZ), context.deserialized) || wouldConnect(block, world.blockAt(worldX, worldY + 1, worldZ), context.deserialized)) {
                            return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}

void render(ExportContext &context, const PlacedObject &object, int x, int y, int z) {
    const auto &attributes = object.attributes;
    const bool nameBased = context.target.nameBased();
    ObjectShape shape;
    shape.width = object.size.x;
    shape.depth = object.size.y;
    shape.height = object.size.z;
    const auto offset = object.offset();
    shape.offset = QPoint(offset.x, offset.y);
    shape.offsetZ = offset.z;
    shape.mask = [&object](int dx, int dy, int dz) { return object.blockAt(dx, dy, dz) >= 0; };
    std::vector<TerrainMaterial> finals(object.palette.begin(), object.palette.end());
    if (attributes.replaceWithAir) {
        for (auto &material : finals) {
            if (material == *attributes.replaceWithAir) { material = resolveTerrainMaterial("minecraft:air", {}); }
        }
    }
    shape.material = [&object, &finals](int dx, int dy, int dz) { return finals[object.material(object.blockAt(dx, dy, dz))]; };
    shape.undergroundMode = attributes.undergroundMode == CustomObjectAttributes::CollideAll ? ObjectShape::Collision::All
                          : attributes.undergroundMode == CustomObjectAttributes::CollideSolid ? ObjectShape::Collision::Solid
                          : ObjectShape::Collision::None;
    shape.extendFoundation = attributes.extendFoundation;
    shape.connectBlocks = attributes.connectBlocks && nameBased;
    shape.manageWaterlogged = attributes.manageWaterlogged && nameBased;
    shape.leafDecay = attributes.leafDecay;
    renderObject(context.target, shape, x, y, z, [&](int px, int py) { return context.terrainHeight(px, py); }, context.bottomless);
    const int minHeight = context.target.minHeight(), maxHeight = context.target.maxHeight();
    // WPObjectExporter.renderObject: each entity gets a new UUID, then the world adds a clone at its position.
    for (const auto &entity : object.entities) {
        const double entityX = double(x) + entity.relPos[0] + offset.x, entityY = double(y) + entity.relPos[2] + offset.y;
        const double entityZ = double(z) + entity.relPos[1] + offset.z;
        if (entityZ < minHeight || entityZ >= maxHeight) { continue; }
        auto tag = entity.tag;
        auto state = entity.deserialized ? MapState::Deserialized : MapState::Loaded;
        const std::pair key(entity.origin, entity.index);
        bool mutated;
        {
            std::lock_guard lock(uuidLock);
            mutated = mutatedEntities.contains(key);
        }
        if (mutated) { setEntityUuid(tag, state, {}); }
        for (const auto &[op, value] : entity.ops) {
            cloneOrder(tag);
            state = MapState::Cloned;
            if (op == 0) { mirrorEntity(tag, value == 1); } else { rotateEntity(tag, value); }
        }
        setEntityUuid(tag, state, nextEntityUuid());
        if (entity.ops.empty()) {
            std::lock_guard lock(uuidLock);
            mutatedEntities.insert(key);
        }
        cloneOrder(tag);
        putEntityKey(tag, MapState::Cloned, "Pos", doubleList({entityX, entityZ, entityY}));
        if (tag.fields.contains("TileX")) {
            putEntityKey(tag, MapState::Cloned, "TileX", nbt::integer(int(std::floor(entityX))));
            putEntityKey(tag, MapState::Cloned, "TileY", nbt::integer(int(std::floor(entityZ))));
            putEntityKey(tag, MapState::Cloned, "TileZ", nbt::integer(int(std::floor(entityY))));
        }
        context.target.addEntity(entityX, entityY, entityZ, nbt::write(tag));
    }
    for (const auto &entity : object.blockEntities) {
        const int entityX = x + intField(entity, "x") + offset.x, entityY = y + intField(entity, "z") + offset.y;
        const int entityZ = z + intField(entity, "y") + offset.z;
        if (entityZ < minHeight || entityZ >= maxHeight) { continue; }
        auto placed = entity;
        cloneOrder(placed);
        setInt(placed, "x", entityX);
        setInt(placed, "y", entityZ);
        setInt(placed, "z", entityY);
        context.target.addBlockEntity(entityX, entityY, nbt::write(placed));
    }
}

} // namespace

std::vector<ObjectPlacementFixup> exportCustomObjects(const World &world, const CustomObjectLayer &layer, ObjectWorld &target,
                                                      QRect area, QRect exported, qint64 seed, bool bottomless) {
    std::vector<ObjectPlacementFixup> fixups;
    ObjectProvider provider(layer);
    if (provider.empty() || layer.painted.isEmpty()) { return fixups; }
    ExportContext context{world, target, bottomless, {}};
    for (const auto &objects : world.objectLayers) {
        for (const auto &object : objects.objects) {
            for (int i = 0; i < object.palette.size() && i < object.deserializedNames.size(); ++i) {
                if (object.deserializedNames[i]) { context.deserialized.insert(materialKey(object.palette[i])); }
            }
        }
    }
    const bool nameBased = target.nameBased();
    const int minHeight = target.minHeight(), maxHeight = target.maxHeight();
    const int density = layer.density * 64, gridX = layer.gridX, gridY = layer.gridY, displacement = layer.randomDisplacement;
    std::map<std::tuple<int, int, int>, std::shared_ptr<const PlacedObject>> variants;
    const auto variant = [&](int index, int mirror, int steps) -> const std::shared_ptr<const PlacedObject> & {
        auto key = std::tuple(index, mirror, steps);
        auto found = variants.find(key);
        if (found == variants.end()) {
            found = variants.emplace(key, std::make_shared<const PlacedObject>(
                transformObject(placeObject(layer.objects[index]), mirror, steps, nameBased))).first;
        }
        return found->second;
    };
    QHash<QPoint, bool> tilePresent;
    const auto present = [&](int tileX, int tileY) {
        const QPoint key(tileX, tileY);
        const auto cached = tilePresent.constFind(key);
        if (cached != tilePresent.cend()) { return *cached; }
        const QRect tile(tileX * 128, tileY * 128, 128, 128);
        bool any = false;
        const auto overlap = tile.intersected(world.bounds);
        for (int z = overlap.top(); z <= overlap.bottom() && !any && !overlap.isEmpty(); ++z) {
            for (int x = overlap.left(); x <= overlap.right(); ++x) {
                if (world.at({x, z}).present) { any = true; break; }
            }
        }
        tilePresent.insert(key, any);
        return any;
    };
    const auto intensity = [&](int x, int y) { return int(world.objectIntensity(layer, {x, y})); };
    for (int chunkX = area.x(); chunkX < area.x() + area.width(); chunkX += 16) {
        for (int chunkY = area.y(); chunkY < area.y() + area.height(); chunkY += 16) {
            if (!present(chunkX >> 7, chunkY >> 7)) { continue; }
            const qint64 chunkSeed = seed + qint64(chunkX >> 4) * 65537LL + qint64(chunkY >> 4) * 4099LL;
            JavaRandom random(chunkSeed);
            provider.setSeed(chunkSeed);
            for (int xx = chunkX; xx < chunkX + 16; ++xx) {
                for (int yy = chunkY; yy < chunkY + 16; ++yy) {
                    if (xx % gridX != 0 || yy % gridY != 0) { continue; }
                    const int strength = intensity(xx, yy);
                    if (strength <= 0 || random.nextInt(density) > strength * strength) { continue; }
                    int x = xx, y = yy;
                    if (displacement > 0) {
                        const double angle = random.nextDouble() * M_PI * 2;
                        const double distance = random.nextDouble() * displacement;
                        const double dX = std::sin(angle) * distance, dY = std::cos(angle) * distance;
                        x = int(std::floor(xx + dX + 0.5));
                        y = int(std::floor(yy + dY + 0.5));
                        if (intensity(x, y) <= 0) { continue; }
                    }
                    const int index = provider.next();
                    const auto &base = layer.objects[index].attributes;
                    const int variation = base.yVariation;
                    const qint64 terrain = base.heightMode == CustomObjectAttributes::HeightTerrain ? qint64(context.terrainHeight(x, y)) + 1 : 0;
                    const int height = int(qint32(terrain + base.verticalOffset +
                                                  (variation > 0 ? random.nextInt(variation + 1) - ((variation + 1) / 2) : 0)));
                    if (height < minHeight || height >= maxHeight) { continue; }
                    // getPlacement.
                    std::optional<bool> floating;
                    const int water = context.waterLevel(x, y);
                    const bool flooded = base.heightMode == CustomObjectAttributes::HeightTerrain
                        ? water >= height : height > context.terrainHeight(x, y) && water >= height;
                    if (flooded && (base.spawnInWater || base.spawnInLava || base.spawnOnWater || base.spawnOnLava)) {
                        const bool lava = context.lava(x, y);
                        if (lava ? (base.spawnInLava && base.spawnOnLava) : (base.spawnInWater && base.spawnOnWater)) {
                            floating = !random.nextBoolean();
                        } else if (lava ? base.spawnInLava : base.spawnInWater) {
                            floating = false;
                        } else if (lava ? base.spawnOnLava : base.spawnOnWater) {
                            floating = true;
                        }
                    } else if (!flooded) {
                        const auto below = height > target.minHeight() ? target.blockAt(x, y, height - 1) : describeBlock(resolveTerrainMaterial("minecraft:air", {}));
                        if (base.spawnOnLand && !below.info.veryInsubstantial) { floating = false; }
                        else if (!base.needsFoundation && below.info.veryInsubstantial) { floating = false; }
                    }
                    if (!floating) { continue; }
                    const bool rotateAndMirror = base.randomRotation;
                    int mirror = 0, steps = 0;
                    if ((rotateAndMirror || base.randomMirroringOnly) && random.nextBoolean()) {
                        mirror = (!rotateAndMirror && random.nextBoolean()) ? 2 : 1;
                    }
                    if (rotateAndMirror || base.randomRotationOnly) { steps = random.nextInt(4); }
                    const auto &shared = variant(index, mirror, steps);
                    const auto &object = *shared;
                    const int z = *floating ? water + 1 : height;
                    const auto dims = object.size;
                    const auto offset = object.offset();
                    if (qint64(z) + offset.z >= maxHeight || qint64(z) + dims.z - 1 + offset.z < minHeight) { continue; }
                    if (!isRoom(context, object, x, y, z, *floating)) { continue; }
                    if (x + offset.x < exported.left() || x + offset.x + dims.x - 1 > exported.right() || y + offset.y < exported.top() ||
                        y + offset.y + dims.y - 1 > exported.bottom()) {
                        fixups.push_back({x, y, z, *floating, shared});
                        continue;
                    }
                    render(context, object, x, y, z);
                }
            }
        }
    }
    return fixups;
}

QSet<QString> deserializedMaterials(const World &world) {
    QSet<QString> result;
    for (const auto &objects : world.objectLayers) {
        for (const auto &object : objects.objects) {
            for (int i = 0; i < object.palette.size() && i < object.deserializedNames.size(); ++i) {
                if (object.deserializedNames[i]) { result.insert(materialKey(object.palette[i])); }
            }
        }
    }
    return result;
}

std::optional<ObjectPlacementFixup> applyCustomObject(const World &world, const CustomObjectLayer &layer, qint32 layerHash,
                                                      ObjectWorld &target, int x, int y, int z, int intensity, qint64 seed,
                                                      QRect exported, bool bottomless, std::function<int(int x, int y)> heights) {
    ObjectProvider provider(layer);
    if (provider.empty() || intensity <= 0) { return std::nullopt; }
    const qint64 pointSeed = qint64(quint64(seed) + quint64(qint64(x)) + quint64(qint64(y) * 4099) + quint64(qint64(z) * 65537) +
                                    quint64(qint64(layerHash)));
    JavaRandom random(pointSeed);
    if (random.nextInt(layer.density * 20) > intensity * intensity / 225) { return std::nullopt; }
    provider.setSeed(qint64(quint64(pointSeed) + 1));
    const int index = provider.next();
    const auto &base = layer.objects[index].attributes;
    const int minHeight = target.minHeight(), maxHeight = target.maxHeight();
    const int variation = base.yVariation;
    const int height = int(qint32(qint64(base.heightMode == CustomObjectAttributes::HeightTerrain ? z : 0) + base.verticalOffset +
                                  (variation > 0 ? random.nextInt(variation + 1) - ((variation + 1) / 2) : 0)));
    if (height < minHeight || height >= maxHeight) { return std::nullopt; }
    const auto existing = target.blockAt(x, y, height);
    const auto below = height > minHeight ? target.blockAt(x, y, height - 1) : describeBlock(resolveTerrainMaterial("minecraft:air", {}));
    if (!((base.spawnInLava && existing.named(u"minecraft:lava")) || (base.spawnInWater && existing.named(u"minecraft:water")) ||
          (base.spawnOnLand && !below.info.veryInsubstantial) || (!base.needsFoundation && below.info.veryInsubstantial))) {
        return std::nullopt;
    }
    const bool rotateAndMirror = base.randomRotation;
    int mirror = 0, steps = 0;
    if ((rotateAndMirror || base.randomMirroringOnly) && random.nextBoolean()) {
        mirror = (!rotateAndMirror && random.nextBoolean()) ? 2 : 1;
    }
    if (rotateAndMirror || base.randomRotationOnly) { steps = random.nextInt(4); }
    auto shared = std::make_shared<const PlacedObject>(transformObject(placeObject(layer.objects[index]), mirror, steps, target.nameBased()));
    const auto &object = *shared;
    const auto dims = object.size;
    const auto offset = object.offset();
    if (qint64(height) + offset.z >= maxHeight || qint64(height) + dims.z - 1 + offset.z < minHeight) { return std::nullopt; }
    ExportContext context{world, target, bottomless, deserializedMaterials(world), heights};
    if (!isRoom(context, object, x, y, height, false)) { return std::nullopt; }
    if (x + offset.x < exported.left() || x + offset.x + dims.x - 1 > exported.right() || y + offset.y < exported.top() ||
        y + offset.y + dims.y - 1 > exported.bottom()) {
        return ObjectPlacementFixup{x, y, height, false, std::move(shared), std::move(heights)};
    }
    render(context, object, x, y, height);
    return std::nullopt;
}

bool applyObjectFixup(const World &world, const ObjectPlacementFixup &fixup, ObjectWorld &target, bool bottomless) {
    ExportContext context{world, target, bottomless, {}, fixup.heights};
    for (const auto &objects : world.objectLayers) {
        for (const auto &object : objects.objects) {
            for (int i = 0; i < object.palette.size() && i < object.deserializedNames.size(); ++i) {
                if (object.deserializedNames[i]) { context.deserialized.insert(materialKey(object.palette[i])); }
            }
        }
    }
    if (!isRoom(context, *fixup.object, fixup.x, fixup.y, fixup.z, fixup.floating)) { return false; }
    render(context, *fixup.object, fixup.x, fixup.y, fixup.z);
    return true;
}

void postProcessObjects(ObjectWorld &world, int x1, int x2, int y1, int y2, int minZ, int maxZ, bool persistentLeaves) {
    const bool modern = world.nameBased();
    const int worldMin = world.minHeight(), worldMax = world.maxHeight() - 1;
    const auto dirt = resolveTerrainMaterial("minecraft:dirt", {});
    const auto netherrack = resolveTerrainMaterial("minecraft:netherrack", {});
    static const auto air = describeBlock(resolveTerrainMaterial("minecraft:air", {}));
    for (int x = x1; x <= x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            const int top = std::min({world.highestNonAirBlock(x, y), worldMax, maxZ});
            if (top == std::numeric_limits<int>::min()) { continue; }
            const int bottom = std::max(minZ, worldMin);
            // Descriptions are referenced, not copied; the store keeps the one this pass creates for persistent leaves.
            ObjectBlock stores[2];
            int next = 0;
            const ObjectBlock *below = bottom <= worldMin ? &air : &world.blockAt(x, y, bottom - 1);
            for (int z = bottom; z <= top; ++z) {
                const ObjectBlock *material = &world.blockAt(x, y, z);
                if (modern) {
                    if (below->coveredToDirt && (material->containsWater || material->named(u"minecraft:ice") || material->opaque())) {
                        world.setBlock(x, y, z - 1, dirt);
                    } else if (below->nylium && material->opaque()) {
                        world.setBlock(x, y, z - 1, netherrack);
                    } else if (persistentLeaves && material->info.leaf && material->material.properties.value("persistent") != u"true") {
                        auto persistent = withProperty(material->material, "persistent", "true");
                        world.setBlock(x, y, z, persistent);
                        stores[next] = describeBlock(persistent);
                        material = &stores[next];
                        next ^= 1;
                    }
                } else {
                    const int type = material->material.blockType, under = below->material.blockType;
                    if ((under == 2 || under == 110 || under == 60) &&
                        (type == 8 || type == 9 || type == 79 || (type >= 0 && material->info.opacity == 15))) {
                        world.setBlock(x, y, z - 1, dirt);
                    }
                    if (persistentLeaves && (type == 18 || type == 161) && (material->material.blockData & 4) == 0) {
                        auto persistent = legacyTerrainMaterial(type, material->material.blockData | 4);
                        world.setBlock(x, y, z, persistent);
                        stores[next] = describeBlock(persistent);
                        material = &stores[next];
                        next ^= 1;
                    }
                }
                below = material;
            }
        }
    }
}

// --- Native project storage ---------------------------------------------------------------------------------------

namespace {

void writeMaterial(QDataStream &stream, const TerrainMaterial &material) {
    const auto names = material.orderedPropertyNames();
    stream << material.id << qint32(material.blockType) << qint32(material.blockData) << quint16(names.size());
    for (const auto &name : names) { stream << name << material.properties.value(name); }
}

TerrainMaterial readMaterial(QDataStream &stream) {
    TerrainMaterial material;
    qint32 type, data;
    quint16 count;
    stream >> material.id >> type >> data >> count;
    if (stream.status() != QDataStream::Ok || count > 64) { throw std::runtime_error("Invalid custom object material."); }
    material.blockType = type;
    material.blockData = data;
    for (int i = 0; i < count; ++i) {
        QString name, value;
        stream >> name >> value;
        material.properties.insert(name, value);
        material.propertyOrder.append(name);
    }
    return material;
}

// 2 adds bo3 RandomBlock alternatives.
constexpr quint32 ObjectStorageVersion = 3;

} // namespace

QByteArray encodeObjectLayers(const QMap<QString, CustomObjectLayer> &layers) {
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_5);
    stream << ObjectStorageVersion << quint32(layers.size());
    for (auto it = layers.cbegin(); it != layers.cend(); ++it) {
        const auto &layer = it.value();
        const quint8 flags = quint8(layer.hidden) | (quint8(layer.exportLayer) << 1) | (quint8(layer.discrete) << 2) | (quint8(layer.palette.isNull()) << 3);
        stream << it.key() << layer.name << layer.description << layer.palette << qint32(layer.exportIndex.value_or(-1))
               << qint32(layer.paletteIndex.value_or(-1)) << quint32(layer.color) << layer.opacity << qint32(layer.biome) << flags
               << layer.icon << layer.pattern << layer.providerName << qint32(layer.density) << qint32(layer.gridX) << qint32(layer.gridY)
               << qint32(layer.randomDisplacement) << layer.painted << layer.java << quint32(layer.objects.size());
        for (const auto &object : layer.objects) {
            stream << quint8(object.kind) << object.name << qint32(object.size.x) << qint32(object.size.y) << qint32(object.size.z);
            QByteArray blocks(reinterpret_cast<const char *>(object.blocks.constData()), object.blocks.size() * qsizetype(sizeof(qint32)));
            stream << blocks << quint32(object.palette.size());
            for (const auto &material : object.palette) { writeMaterial(stream, material); }
            const auto &a = object.attributes;
            stream << quint8(a.offset.has_value()) << qint32(a.offset.value_or(ObjectVector{}).x) << qint32(a.offset.value_or(ObjectVector{}).y)
                   << qint32(a.offset.value_or(ObjectVector{}).z);
            const quint32 bits = quint32(a.randomRotation) | quint32(a.needsFoundation) << 1 | quint32(a.spawnInWater) << 2 |
                quint32(a.spawnInLava) << 3 | quint32(a.spawnOnLand) << 4 | quint32(a.spawnOnWater) << 5 | quint32(a.spawnOnLava) << 6 |
                quint32(a.spawnOnWaterNoCollide) << 7 | quint32(a.extendFoundation) << 8 | quint32(a.randomRotationOnly) << 9 |
                quint32(a.randomMirroringOnly) << 10 | quint32(a.connectBlocks) << 11 | quint32(a.manageWaterlogged) << 12 |
                quint32(object.ignoreAir) << 13 | quint32(a.replaceWithAir.has_value()) << 14;
            stream << bits << qint32(a.frequency) << qint32(a.collisionMode) << qint32(a.undergroundMode) << qint32(a.leafDecay)
                   << qint32(a.heightMode) << qint32(a.verticalOffset) << qint32(a.yVariation) << a.file;
            if (a.replaceWithAir) { writeMaterial(stream, *a.replaceWithAir); }
            stream << quint32(object.blockEntities.size());
            for (const auto &entity : object.blockEntities) { stream << entity; }
            stream << quint32(object.deserializedNames.size());
            for (const bool flag : object.deserializedNames) { stream << quint8(flag); }
            stream << object.java << object.source;
            stream << quint32(object.randomBlocks.size());
            for (const auto &choices : object.randomBlocks) {
                stream << quint32(choices.size());
                for (const auto &choice : choices) { stream << qint32(choice.palette) << qint32(choice.chance); }
            }
            stream << quint32(object.entities.size());
            for (const auto &entity : object.entities) {
                stream << entity.nbt << entity.relPos[0] << entity.relPos[1] << entity.relPos[2] << quint8(entity.deserialized);
            }
        }
    }
    return bytes;
}

QMap<QString, CustomObjectLayer> decodeObjectLayers(const QByteArray &bytes, qsizetype cells) {
    QDataStream stream(bytes);
    stream.setVersion(QDataStream::Qt_6_5);
    quint32 version, count;
    stream >> version >> count;
    if (stream.status() != QDataStream::Ok || (version < 1 || version > ObjectStorageVersion) || count > 1024) { throw std::runtime_error("Invalid Custom Objects layers."); }
    QMap<QString, CustomObjectLayer> layers;
    for (quint32 i = 0; i < count; ++i) {
        CustomObjectLayer layer;
        QString id;
        qint32 exportIndex, paletteIndex, biome, density, gridX, gridY, displacement;
        quint32 color, objects;
        quint8 flags;
        stream >> id >> layer.name >> layer.description >> layer.palette >> exportIndex >> paletteIndex >> color >> layer.opacity >> biome >> flags
               >> layer.icon >> layer.pattern >> layer.providerName >> density >> gridX >> gridY >> displacement >> layer.painted >> layer.java >> objects;
        if (stream.status() != QDataStream::Ok || objects > 65536 || id.isEmpty() || (!layer.painted.isEmpty() && layer.painted.size() != (cells + 1) / 2)) {
            throw std::runtime_error("Invalid Custom Objects layer.");
        }
        if (exportIndex >= 0) { layer.exportIndex = exportIndex; }
        if (paletteIndex >= 0) { layer.paletteIndex = paletteIndex; }
        if (flags & 8) { layer.palette = QString(); }
        layer.color = color;
        layer.biome = biome;
        layer.hidden = flags & 1;
        layer.exportLayer = flags & 2;
        layer.discrete = flags & 4;
        layer.density = density;
        layer.gridX = gridX;
        layer.gridY = gridY;
        layer.randomDisplacement = displacement;
        for (quint32 j = 0; j < objects; ++j) {
            CustomObject object;
            quint8 kind;
            qint32 x, y, z;
            QByteArray blocks;
            quint32 paletteSize;
            stream >> kind >> object.name >> x >> y >> z >> blocks >> paletteSize;
            if (stream.status() != QDataStream::Ok || kind > quint8(CustomObject::Kind::Structure) || paletteSize > 1 << 20) {
                throw std::runtime_error("Invalid custom object.");
            }
            object.kind = CustomObject::Kind(kind);
            object.size = {x, y, z};
            if (x <= 0 || y <= 0 || z <= 0 || qint64(x) * y * z * 4 != blocks.size()) { throw std::runtime_error("Invalid custom object blocks."); }
            object.blocks.resize(blocks.size() / 4);
            std::memcpy(object.blocks.data(), blocks.constData(), blocks.size());
            for (quint32 k = 0; k < paletteSize; ++k) { object.palette.append(readMaterial(stream)); }
            auto &a = object.attributes;
            quint8 hasOffset;
            qint32 ox, oy, oz;
            quint32 bits;
            qint32 frequency, collision, underground, leaf, heightMode, verticalOffset, yVariation;
            stream >> hasOffset >> ox >> oy >> oz >> bits >> frequency >> collision >> underground >> leaf >> heightMode >> verticalOffset >> yVariation >> a.file;
            if (hasOffset) { a.offset = ObjectVector{ox, oy, oz}; }
            a.randomRotation = bits & 1; a.needsFoundation = bits & 2; a.spawnInWater = bits & 4; a.spawnInLava = bits & 8;
            a.spawnOnLand = bits & 16; a.spawnOnWater = bits & 32; a.spawnOnLava = bits & 64; a.spawnOnWaterNoCollide = bits & 128;
            a.extendFoundation = bits & 256; a.randomRotationOnly = bits & 512; a.randomMirroringOnly = bits & 1024;
            a.connectBlocks = bits & 2048; a.manageWaterlogged = bits & 4096; object.ignoreAir = bits & 8192;
            a.frequency = frequency; a.collisionMode = collision; a.undergroundMode = underground; a.leafDecay = leaf;
            a.heightMode = heightMode; a.verticalOffset = verticalOffset; a.yVariation = yVariation;
            if (bits & 16384) { a.replaceWithAir = readMaterial(stream); }
            quint32 entities;
            stream >> entities;
            if (stream.status() != QDataStream::Ok || entities > 1 << 20) { throw std::runtime_error("Invalid custom object block entities."); }
            for (quint32 k = 0; k < entities; ++k) { QByteArray entity; stream >> entity; object.blockEntities.append(entity); }
            quint32 names;
            stream >> names;
            if (stream.status() != QDataStream::Ok || names > paletteSize) { throw std::runtime_error("Invalid custom object palette."); }
            for (quint32 k = 0; k < names; ++k) { quint8 flag; stream >> flag; object.deserializedNames.append(flag != 0); }
            stream >> object.java >> object.source;
            if (version >= 2) {
                quint32 randoms;
                stream >> randoms;
                if (stream.status() != QDataStream::Ok || randoms > quint32(object.blocks.size())) { throw std::runtime_error("Invalid custom object random blocks."); }
                for (quint32 k = 0; k < randoms; ++k) {
                    quint32 count;
                    stream >> count;
                    if (stream.status() != QDataStream::Ok || count == 0 || count > 4096) { throw std::runtime_error("Invalid custom object random blocks."); }
                    QVector<CustomObject::RandomChoice> choices;
                    for (quint32 c = 0; c < count; ++c) {
                        qint32 index, chance;
                        stream >> index >> chance;
                        if (index < 0 || quint32(index) >= paletteSize) { throw std::runtime_error("Invalid custom object random blocks."); }
                        choices.append({index, chance});
                    }
                    object.randomBlocks.append(choices);
                }
            }
            if (version >= 3) {
                quint32 entities;
                stream >> entities;
                if (stream.status() != QDataStream::Ok || entities > 1 << 20) { throw std::runtime_error("Invalid custom object entities."); }
                for (quint32 k = 0; k < entities; ++k) {
                    ObjectEntity entity;
                    quint8 deserialized;
                    stream >> entity.nbt >> entity.relPos[0] >> entity.relPos[1] >> entity.relPos[2] >> deserialized;
                    entity.deserialized = deserialized != 0;
                    object.entities.append(entity);
                }
                if (stream.status() != QDataStream::Ok) { throw std::runtime_error("Invalid custom object entities."); }
            }
            for (const auto block : object.blocks) {
                if (block >= CustomObject::RandomBlock && block - CustomObject::RandomBlock >= object.randomBlocks.size()) {
                    throw std::runtime_error("Invalid custom object random blocks.");
                }
            }
            layer.objects.append(std::move(object));
        }
        if (stream.status() != QDataStream::Ok || !validCustomObjectLayer(layer)) { throw std::runtime_error("Invalid Custom Objects layer."); }
        layers.insert(id, std::move(layer));
    }
    return layers;
}

// --- Object files -------------------------------------------------------------------------------------------------

QStringList customObjectFileSuffixes() { return {"bo2", "bo3", "schematic", "schem", "nbt"}; }

namespace {

// Java's in-memory key order of a compound read by JNBT: a HashMap filled in file order, then copied by CompoundTag.
void loadedOrder(nbt::Tag &tag) {
    if (tag.type == nbt::Type::Compound) {
        auto map = JavaStringMap::empty();
        for (const auto &key : tag.keyOrder) { map.put(key); }
        tag.keyOrder = JavaStringMap::copyOf(map.keys()).keys();
        for (auto &[name, child] : tag.fields) { loadedOrder(child); }
    } else if (tag.type == nbt::Type::List) {
        for (auto &child : tag.children) { loadedOrder(child); }
    }
}

nbt::Tag readNbtFile(const QByteArray &bytes) {
    const bool gzip = bytes.size() > 2 && quint8(bytes[0]) == 0x1f && quint8(bytes[1]) == 0x8b;
    auto tag = nbt::read(gzip ? nbt::unzip(bytes, 512 * 1024 * 1024) : bytes);
    if (tag.type != nbt::Type::Compound) { throw std::runtime_error("The object file does not contain an NBT compound."); }
    loadedOrder(tag);
    return tag;
}

const nbt::Tag *child(const nbt::Tag &tag, const char *name) {
    const auto found = tag.fields.find(name);
    return found == tag.fields.end() ? nullptr : &found->second;
}

// TileEntity.setX/Y/Z on a loaded tag.
void setIntKey(nbt::Tag &tag, const QString &key, int value) {
    if (!tag.fields.contains(key)) {
        auto map = JavaStringMap::empty();
        for (const auto &name : tag.keyOrder) { map.put(name); }
        map.put(key);
        tag.keyOrder = map.keys();
    }
    tag.fields[key] = nbt::integer(value);
}

void removeKey(nbt::Tag &tag, const QString &key) {
    tag.fields.erase(key);
    tag.keyOrder.removeAll(key);
}

bool guessConnectBlocks(const CustomObject &object) {
    const auto connecting = [](const TerrainMaterial &m) { return m.id.endsWith(u"_fence") || m.id.endsWith(u"glass_pane") || m.id == u"minecraft:iron_bars"; };
    bool result = false;
    for (int x = 0; x < object.size.x; ++x) {
        for (int y = 0; y < object.size.y; ++y) {
            for (int z = 0; z < object.size.z; ++z) {
                const auto value = object.blockAt(x, y, z);
                if (value < 0) { continue; }
                const auto index = object.firstChoice(value);
                if (!connecting(object.palette[index])) { continue; }
                const auto &p = object.palette[index].properties;
                for (const char *side : {"west", "north", "east", "south"}) { if (p.value(side) == u"true") { return false; } }
                const auto block = describeBlock(object.palette[index]);
                const auto neighbour = [&](int nx, int ny) {
                    if (nx < 0 || ny < 0 || nx >= object.size.x || ny >= object.size.y) { return false; }
                    const auto other = object.blockAt(nx, ny, z);
                    return other >= 0 && wouldConnect(block, describeBlock(object.palette[object.firstChoice(other)]), {});
                };
                if (neighbour(x - 1, y) || neighbour(x, y - 1) || neighbour(x + 1, y) || neighbour(x, y + 1)) { result = true; }
            }
        }
    }
    return result;
}

void finishOffset(CustomObject &object, std::optional<ObjectVector> offset) {
    if (!offset) { offset = guessOffset(object, [&](int x, int y, int z) { return object.blockAt(x, y, z) >= 0; }); }
    if (offset->x || offset->y || offset->z) { object.attributes.offset = offset; }
}

CustomObject loadSchematic(const QString &name, const QByteArray &bytes) {
    const auto root = readNbtFile(bytes);
    const auto *materials = child(root, "Materials");
    if (!materials || materials->text.compare("Alpha", Qt::CaseInsensitive) != 0) { throw std::runtime_error("Only Alpha schematics are supported."); }
    CustomObject object;
    object.kind = CustomObject::Kind::Schematic;
    object.name = name;
    const int width = int(child(root, "Width") ? child(root, "Width")->number : 0);
    const int length = int(child(root, "Length") ? child(root, "Length")->number : 0);
    const int height = int(child(root, "Height") ? child(root, "Height")->number : 0);
    allocate(object, {width, length, height});
    const auto *blocks = child(root, "Blocks");
    const auto *data = child(root, "Data");
    const auto *add = child(root, "AddBlocks");
    const qsizetype count = qsizetype(width) * length * height;
    if (!blocks || !data || blocks->bytes.size() < count || data->bytes.size() < count) { throw std::runtime_error("The schematic has no block data."); }
    std::map<QString, int> palette;
    for (int z = 0; z < height; ++z) {
        for (int y = 0; y < length; ++y) {
            for (int x = 0; x < width; ++x) {
                const int offset = x + width * y + width * length * z;
                if (blocks->bytes[offset] == 0) { continue; }
                int id = quint8(blocks->bytes[offset]);
                if (add && offset / 2 < add->bytes.size()) {
                    id |= offset % 2 == 0 ? (quint8(add->bytes[offset / 2]) & 0x0f) << 8 : (quint8(add->bytes[offset / 2]) & 0xf0) << 4;
                }
                setBlock(object, palette, x, y, z, legacyTerrainMaterial(id, quint8(data->bytes[offset]) & 15));
            }
        }
    }
    std::optional<ObjectVector> offset;
    if (child(root, "WEOffsetX")) {
        const int ox = int(child(root, "WEOffsetX")->number), oy = int(child(root, "WEOffsetY")->number), oz = int(child(root, "WEOffsetZ")->number);
        if (ox > -width && ox <= 0 && oz > -length && oz <= 0 && oy > -height && oy <= 0) { offset = ObjectVector{ox, oz, oy}; }
    }
    finishOffset(object, offset);
    if (const auto *entities = child(root, "TileEntities")) {
        for (const auto &entity : entities->children) { if (entity.type == nbt::Type::Compound) { object.blockEntities.append(nbt::write(entity)); } }
    }
    // Schematic: an entity's relative position is its Pos.
    if (const auto *entities = child(root, "Entities")) {
        for (const auto &entity : entities->children) {
            const auto *pos = entity.type == nbt::Type::Compound ? child(entity, "Pos") : nullptr;
            if (!pos || pos->children.size() != 3) { continue; }
            ObjectEntity loaded;
            loaded.nbt = nbt::write(entity);
            for (int i = 0; i < 3; ++i) { loaded.relPos[i] = pos->children[i].real; }
            object.entities.append(loaded);
        }
    }
    object.attributes.connectBlocks = guessConnectBlocks(object);
    return object;
}

TerrainMaterial decodeStateString(const QString &text) {
    const auto bracket = text.indexOf('[');
    QString name = bracket < 0 ? text : text.left(bracket);
    QMap<QString, QString> properties;
    QStringList order;
    if (bracket >= 0) {
        for (const auto &pair : text.mid(bracket + 1, text.size() - bracket - 2).split(',')) {
            const auto equals = pair.indexOf('=');
            if (equals < 0) { continue; }
            properties.insert(pair.left(equals).trimmed(), pair.mid(equals + 1).trimmed());
            order.append(pair.left(equals).trimmed());
        }
    }
    if (!name.contains(':')) { name = "minecraft:" + name; }
    auto material = resolveTerrainMaterial(name, properties);
    material.propertyOrder = order;
    return material;
}

int readVarInt(const QByteArray &bytes, qsizetype &position) {
    int value = 0, count = 0;
    while (true) {
        if (position >= bytes.size()) { throw std::runtime_error("The schem block data is truncated."); }
        const auto byte = quint8(bytes[position++]);
        value |= (byte & 0x7f) << (7 * count++);
        if (count > 5) { throw std::runtime_error("The schem block data is invalid."); }
        if (!(byte & 0x80)) { return value; }
    }
}

CustomObject loadSchem(const QString &fallback, const QByteArray &bytes) {
    auto root = readNbtFile(bytes);
    if (root.fields.size() == 1 && child(root, "Schematic") && child(root, "Schematic")->type == nbt::Type::Compound) { root = *child(root, "Schematic"); }
    CustomObject object;
    object.kind = CustomObject::Kind::Schem;
    object.name = fallback;
    if (const auto *metadata = child(root, "Metadata"); metadata && child(*metadata, "Name")) { object.name = child(*metadata, "Name")->text; }
    const int version = int(child(root, "Version") ? child(root, "Version")->number : 0);
    const int width = int(child(root, "Width") ? child(root, "Width")->number : 0);
    const int height = int(child(root, "Height") ? child(root, "Height")->number : 0);
    const int length = int(child(root, "Length") ? child(root, "Length")->number : 0);
    allocate(object, {width, length, height});
    const nbt::Tag *paletteTag = nullptr, *dataTag = nullptr, *entitiesTag = nullptr;
    if (version == 1 || version == 2) {
        paletteTag = child(root, "Palette");
        dataTag = child(root, "BlockData");
        entitiesTag = child(root, version == 1 ? "TileEntities" : "BlockEntities");
    } else if (version == 3) {
        const auto *blocks = child(root, "Blocks");
        if (blocks) { paletteTag = child(*blocks, "Palette"); dataTag = child(*blocks, "Data"); entitiesTag = child(*blocks, "BlockEntities"); }
    } else {
        throw std::runtime_error(QStringLiteral("Schem version %1 is not supported.").arg(version).toStdString());
    }
    if (!paletteTag || !dataTag) { throw std::runtime_error("The schem file has no palette or block data."); }
    std::map<int, TerrainMaterial> states;
    for (const auto &[key, value] : paletteTag->fields) { states[int(value.number)] = decodeStateString(key); }
    std::vector<int> indexes;
    if (dataTag->type == nbt::Type::Ints) { indexes.assign(dataTag->ints.begin(), dataTag->ints.end()); }
    else {
        qsizetype position = 0;
        for (qsizetype i = 0; i < qsizetype(width) * height * length; ++i) { indexes.push_back(readVarInt(dataTag->bytes, position)); }
    }
    std::map<QString, int> palette;
    for (int z = 0; z < height; ++z) {
        for (int y = 0; y < length; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto i = qsizetype(x) + qsizetype(y) * width + qsizetype(z) * width * length;
                if (i >= qsizetype(indexes.size())) { continue; }
                const auto state = states.find(indexes[i]);
                if (state == states.end() || isPlainAir(state->second)) { continue; }
                setBlock(object, palette, x, y, z, state->second);
            }
        }
    }
    if (entitiesTag) {
        for (auto entity : entitiesTag->children) {
            if (entity.type != nbt::Type::Compound) { continue; }
            QString id;
            int px = 0, py = 0, pz = 0;
            if (const auto *value = child(entity, "Id")) { id = value->text; }
            if (const auto *pos = child(entity, "Pos"); pos && pos->ints.size() >= 3) { px = pos->ints[0]; py = pos->ints[1]; pz = pos->ints[2]; }
            removeKey(entity, "Id");
            removeKey(entity, "Pos");
            auto map = JavaStringMap::empty();
            for (const auto &key : entity.keyOrder) { map.put(key); }
            for (const char *key : {"id", "x", "y", "z"}) { map.put(key); }
            entity.keyOrder = map.keys();
            entity.fields["id"] = nbt::string(id);
            entity.fields["x"] = nbt::integer(px);
            entity.fields["y"] = nbt::integer(py);
            entity.fields["z"] = nbt::integer(pz);
            object.blockEntities.append(nbt::write(entity));
        }
    }
    std::optional<ObjectVector> offset;
    if (const auto *value = child(root, "Offset"); value && value->ints.size() >= 3) {
        const auto &o = value->ints;
        if (o[0] > -width && o[0] <= 0 && o[2] > -length && o[2] <= 0 && o[1] > -height && o[1] <= 0) { offset = ObjectVector{o[0], o[2], o[1]}; }
    }
    finishOffset(object, offset);
    for (const auto &material : object.palette) {
        if (material.properties.value("waterlogged") == u"true") { object.attributes.manageWaterlogged = false; break; }
    }
    return object;
}

CustomObject loadStructure(const QString &name, const QByteArray &bytes) {
    const auto root = readNbtFile(bytes);
    const auto *size = child(root, "size");
    const auto *paletteTag = child(root, "palette");
    const auto *blocks = child(root, "blocks");
    if (!size || size->children.size() != 3 || !paletteTag || !blocks) { throw std::runtime_error("The structure file has no size, palette or blocks."); }
    CustomObject object;
    object.kind = CustomObject::Kind::Structure;
    object.name = name.trimmed();
    object.ignoreAir = true;
    allocate(object, {int(size->children[0].number), int(size->children[2].number), int(size->children[1].number)});
    std::vector<TerrainMaterial> states;
    for (const auto &entry : paletteTag->children) {
        QMap<QString, QString> properties;
        QStringList order;
        if (const auto *values = child(entry, "Properties")) {
            for (const auto &key : values->keyOrder) { properties.insert(key, values->fields.at(key).text); order.append(key); }
        }
        auto material = resolveTerrainMaterial(child(entry, "Name") ? child(entry, "Name")->text : QString(), properties);
        material.propertyOrder = order;
        states.push_back(material);
    }
    std::map<QString, int> palette;
    for (const auto &block : blocks->children) {
        const auto *pos = child(block, "pos");
        const auto *state = child(block, "state");
        if (!pos || pos->children.size() != 3 || !state || state->number < 0 || state->number >= qint64(states.size())) { continue; }
        const int x = int(pos->children[0].number), y = int(pos->children[2].number), z = int(pos->children[1].number);
        if (x < 0 || y < 0 || z < 0 || x >= object.size.x || y >= object.size.y || z >= object.size.z) { continue; }
        setBlock(object, palette, x, y, z, states[state->number]);
        if (const auto *data = child(block, "nbt"); data && data->type == nbt::Type::Compound) {
            auto entity = *data;
            setIntKey(entity, "x", x);
            setIntKey(entity, "y", z);
            setIntKey(entity, "z", y);
            object.blockEntities.append(nbt::write(entity));
        }
    }
    // Structure entities: the relative position is the entry's pos, the entity its nbt compound.
    if (const auto *entities = child(root, "entities")) {
        for (const auto &entry : entities->children) {
            if (entry.type != nbt::Type::Compound) { continue; }
            ObjectEntity loaded;
            if (const auto *pos = child(entry, "pos"); pos && pos->type == nbt::Type::List && pos->children.size() == 3) {
                for (int i = 0; i < 3; ++i) { loaded.relPos[i] = pos->children[i].real; }
            }
            const auto *data = child(entry, "nbt");
            loaded.nbt = nbt::write(data && data->type == nbt::Type::Compound ? *data : entry);
            object.entities.append(loaded);
        }
    }
    finishOffset(object, guessOffset(object, [&](int x, int y, int z) {
        const auto index = object.blockAt(x, y, z);
        return index >= 0 && !isPlainAir(object.palette[index]);
    }));
    return object;
}

CustomObject loadBo3(const QString &name, const QByteArray &bytes, const QString &directory) {
    static const QHash<QString, int> names = [] {
        static constexpr std::pair<const char *, int> entries[]{
#include "data/bo3_materials.inc"
        };
        QHash<QString, int> result;
        for (const auto &[key, id] : entries) { result.insert(QString::fromLatin1(key), id); }
        return result;
    }();
    const auto material = [&](QString spec) {
        spec = spec.trimmed();
        const auto colon = spec.indexOf(':');
        const auto idPart = (colon < 0 ? spec : spec.left(colon)).trimmed();
        const int data = colon < 0 ? 0 : spec.mid(colon + 1).trimmed().toInt();
        bool numeric = false;
        int id = idPart.toInt(&numeric);
        if (!numeric) {
            if (!names.contains(idPart)) { throw std::runtime_error(QStringLiteral("Unknown bo3 material %1.").arg(idPart).toStdString()); }
            id = names.value(idPart);
        }
        return legacyTerrainMaterial(id, data);
    };
    // Bo3Object.loadTileEntity: a gzipped NBT file next to the bo3 file; a root holding only one compound holds the data.
    const auto tileEntity = [&](const QString &file) {
        if (directory.isEmpty()) { throw std::runtime_error("This bo3 object needs its NBT files; load it from its folder."); }
        QFile input(QDir(directory).filePath(file.trimmed()));
        if (!input.open(QIODevice::ReadOnly)) {
            throw std::runtime_error(QStringLiteral("Could not read the bo3 NBT file %1.").arg(file.trimmed()).toStdString());
        }
        auto tag = readNbtFile(input.readAll());
        if (tag.fields.size() == 1 && tag.fields.begin()->second.type == nbt::Type::Compound) {
            nbt::Tag inner = tag.fields.begin()->second;
            return inner;
        }
        return tag;
    };
    struct Choice { TerrainMaterial material; std::optional<nbt::Tag> entity; int chance; };
    struct Entry { int x, y, z; std::vector<Choice> choices; bool random; };
    std::vector<Entry> entries;
    QMap<QString, QString> properties;
    int lowX = INT_MAX, highX = INT_MIN, lowY = INT_MAX, highY = INT_MIN, lowZ = INT_MAX, highZ = INT_MIN;
    for (auto raw : bytes.split('\n')) {
        const auto line = QString::fromLatin1(raw).trimmed();
        if (line.isEmpty() || line.startsWith('#')) { continue; }
        // Like WorldPainter, any line starting with "Block" (BlockCheck too) places a block.
        const bool block = line.startsWith("Block");
        const bool random = line.startsWith("RandomBlock");
        if (block || random) {
            auto args = line.mid(line.indexOf('(') + 1, line.lastIndexOf(')') - line.indexOf('(') - 1).split(',');
            if (args.size() < 4) { throw std::runtime_error("The bo3 file has an invalid block line."); }
            const int x = args[0].trimmed().toInt(), z = args[1].trimmed().toInt(), y = args[2].trimmed().toInt();
            lowX = std::min(lowX, x); highX = std::max(highX, x);
            lowY = std::min(lowY, y); highY = std::max(highY, y);
            lowZ = std::min(lowZ, z); highZ = std::max(highZ, z);
            Entry entry{x, y, z, {}, random};
            if (block) {
                Choice choice{material(args[3]), std::nullopt, 100};
                if (args.size() > 4) { choice.entity = tileEntity(args[4]); }
                entry.choices.push_back(std::move(choice));
            } else {
                qsizetype i = 3;
                do {
                    if (i + 1 >= args.size()) { throw std::runtime_error("The bo3 file has an invalid RandomBlock line."); }
                    Choice choice{material(args[i++]), std::nullopt, 0};
                    bool numeric = false;
                    const int chance = args[i].trimmed().toInt(&numeric);
                    if (numeric) { choice.chance = chance; ++i; }
                    else {
                        choice.entity = tileEntity(args[i++]);
                        if (i >= args.size()) { throw std::runtime_error("The bo3 file has an invalid RandomBlock line."); }
                        choice.chance = args[i++].trimmed().toInt();
                    }
                    entry.choices.push_back(std::move(choice));
                } while (i < args.size());
            }
            // Later lines for the same block replace earlier ones, as in WorldPainter's block map.
            entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const Entry &e) { return e.x == x && e.y == y && e.z == z; }),
                          entries.end());
            entries.push_back(std::move(entry));
        } else if (line.startsWith("BlockCheck") || line.startsWith("LightCheck") || line.startsWith("Branch") || line.startsWith("WeightedBranch")) {
            continue;
        } else if (const auto colon = line.indexOf(':'); colon >= 0) {
            properties.insert(line.left(colon).trimmed(), line.mid(colon + 1).trimmed());
        }
    }
    if (entries.empty()) { throw std::runtime_error("No blocks found in the file; is this a bo3 object?"); }
    CustomObject object;
    object.kind = CustomObject::Kind::Bo3;
    object.name = name;
    allocate(object, {highX - lowX + 1, highY - lowY + 1, highZ - lowZ + 1});
    std::map<QString, int> palette;
    for (const auto &entry : entries) {
        const int x = entry.x - lowX, y = entry.y - lowY, z = entry.z - lowZ;
        for (const auto &choice : entry.choices) {
            setBlock(object, palette, x, y, z, choice.material);
            if (choice.entity) {
                auto tag = *choice.entity;
                setIntKey(tag, "x", x);
                setIntKey(tag, "y", z);
                setIntKey(tag, "z", y);
                object.blockEntities.append(nbt::write(tag));
            }
        }
        if (entry.random) {
            QVector<CustomObject::RandomChoice> choices;
            std::map<QString, int> lookup = palette;
            for (const auto &choice : entry.choices) {
                setBlock(object, lookup, x, y, z, choice.material);
                choices.append({object.blockAt(x, y, z), choice.chance});
            }
            object.blocks[(qsizetype(x) * object.size.y + y) * object.size.z + z] = CustomObject::RandomBlock + qint32(object.randomBlocks.size());
            object.randomBlocks.append(choices);
        }
    }
    if (lowX || lowY || lowZ) { object.attributes.offset = ObjectVector{lowX, lowY, lowZ}; }
    if (properties.value("RotateRandomly").compare("true", Qt::CaseInsensitive) != 0) { object.attributes.randomRotation = false; }
    object.attributes.connectBlocks = guessConnectBlocks(object);
    return object;
}

CustomObject loadBo2(const QString &name, const QByteArray &bytes) {
    CustomObject object;
    object.kind = CustomObject::Kind::Bo2;
    object.name = name;
    QMap<QString, QString> properties;
    struct Entry { int x, y, z; TerrainMaterial material; };
    std::vector<Entry> entries;
    bool meta = false, data = false;
    int lowX = INT_MAX, highX = INT_MIN, lowY = INT_MAX, highY = INT_MIN, lowZ = INT_MAX, highZ = INT_MIN;
    for (auto line : bytes.split('\n')) {
        if (line.endsWith('\r')) { line.chop(1); }
        if (line.trimmed().isEmpty()) { continue; }
        if (meta) {
            if (line == "[DATA]") { meta = false; data = true; continue; }
            const auto split = line.indexOf('=');
            if (split < 0) { throw std::runtime_error("The bo2 file has an invalid metadata line."); }
            properties.insert(QString::fromLatin1(line.left(split).trimmed()), QString::fromLatin1(line.mid(split + 1).trimmed()));
        } else if (data) {
            const auto colon = line.indexOf(':');
            const auto coordinates = line.left(colon).split(',');
            const auto spec = line.mid(colon + 1);
            if (colon < 0 || coordinates.size() != 3) { throw std::runtime_error("The bo2 file has an invalid block line."); }
            bool ok = true, all = true;
            const int x = coordinates[0].toInt(&ok); all &= ok;
            const int y = coordinates[1].toInt(&ok); all &= ok;
            const int z = coordinates[2].toInt(&ok); all &= ok;
            const auto dot = spec.indexOf('.');
            int id = 0, value = 0;
            if (dot < 0) { id = spec.toInt(&ok); all &= ok; }
            else {
                id = spec.left(dot).toInt(&ok); all &= ok;
                const auto hash = spec.indexOf('#', dot + 1);
                value = spec.mid(dot + 1, hash < 0 ? -1 : hash - dot - 1).toInt(&ok); all &= ok;
            }
            if (!all) { throw std::runtime_error("The bo2 file has an invalid block line."); }
            lowX = std::min(lowX, x); highX = std::max(highX, x);
            lowY = std::min(lowY, y); highY = std::max(highY, y);
            lowZ = std::min(lowZ, z); highZ = std::max(highZ, z);
            entries.push_back({x, y, z, legacyTerrainMaterial(id, value)});
        } else if (line == "[META]") {
            meta = true;
        }
    }
    if (entries.empty()) { throw std::runtime_error("No blocks found in the file; is this a bo2 object?"); }
    allocate(object, {highX - lowX + 1, highY - lowY + 1, highZ - lowZ + 1});
    std::map<QString, int> palette;
    for (const auto &entry : entries) { setBlock(object, palette, entry.x - lowX, entry.y - lowY, entry.z - lowZ, entry.material); }
    auto &attributes = object.attributes;
    if (lowX || lowY || lowZ) { attributes.offset = ObjectVector{lowX, lowY, lowZ}; }
    attributes.connectBlocks = guessConnectBlocks(object);
    const auto falseValue = [&](const char *key) { return properties.contains(key) && properties.value(key).compare("true", Qt::CaseInsensitive) != 0; };
    const auto trueValue = [&](const char *key) { return properties.contains(key) && properties.value(key).compare("true", Qt::CaseInsensitive) == 0; };
    if (falseValue("randomRotation")) { attributes.randomRotation = false; }
    if (falseValue("needsFoundation")) { attributes.needsFoundation = false; }
    if (trueValue("spawnLava")) { attributes.spawnInLava = true; }
    if (trueValue("spawnWater")) { attributes.spawnInWater = true; }
    object.source = bytes;
    return object;
}

} // namespace

CustomObject loadCustomObject(const QString &name, const QString &suffix, const QByteArray &bytes, const QString &directory) {
    const auto kind = suffix.toLower();
    CustomObject object;
    if (kind == u"bo2") { object = loadBo2(name, bytes); }
    else if (kind == u"bo3") { object = loadBo3(name, bytes, directory); }
    else if (kind == u"schematic") { object = loadSchematic(name, bytes); }
    else if (kind == u"schem") { object = loadSchem(name, bytes); }
    else if (kind == u"nbt") { object = loadStructure(name, bytes); }
    if (!object.blocks.isEmpty()) {
        object.source = bytes;
        return object;
    }
    throw std::runtime_error(QStringLiteral("Custom objects of type .%1 are not supported.").arg(suffix).toStdString());
}

CustomObject loadCustomObject(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error(QStringLiteral("Could not read %1.").arg(path).toStdString()); }
    const QFileInfo info(path);
    auto object = loadCustomObject(info.completeBaseName(), info.suffix(), file.readAll(), info.absolutePath());
    object.attributes.file = info.absoluteFilePath();
    return object;
}

} // namespace wp

namespace wp {
namespace {

// Writes only inside clip, so each region renders its own part of an object that spans several.
class ClippedObjectWorld final : public ObjectWorld {
public:
    ClippedObjectWorld(ObjectWorld &world, QRect clip) : world_(world), clip_(clip) {}
    const ObjectBlock &blockAt(int x, int y, int z) override { return world_.blockAt(x, y, z); }
    void setBlock(int x, int y, int z, const TerrainMaterial &material) override {
        if (clip_.contains(x, y)) { world_.setBlock(x, y, z, material); }
    }
    int highestNonAirBlock(int x, int y) override { return world_.highestNonAirBlock(x, y); }
    int minHeight() const override { return world_.minHeight(); }
    int maxHeight() const override { return world_.maxHeight(); }
    bool nameBased() const override { return world_.nameBased(); }
    bool waterloggedLeaves() const override { return world_.waterloggedLeaves(); }
    void addBlockEntity(int x, int y, const QByteArray &compound) override {
        if (clip_.contains(x, y)) { world_.addBlockEntity(x, y, compound); }
    }
    void addEntity(double x, double y, double height, const QByteArray &compound) override {
        if (clip_.contains(int(std::floor(x)), int(std::floor(y)))) { world_.addEntity(x, y, height, compound); }
    }
private:
    ObjectWorld &world_;
    QRect clip_;
};

} // namespace

PlacedObject placeStamp(const ObjectStamp &stamp, bool nameBased) {
    return transformObject(placeObject(stamp.object), stamp.mirror, stamp.rotation, nameBased);
}

QRect stampFootprint(const ObjectStamp &stamp) {
    const auto placed = placeStamp(stamp, true);
    return QRect(stamp.position.x() + placed.offset().x, stamp.position.y() + placed.offset().y, placed.size.x, placed.size.y);
}

void renderStamp(const World &world, const ObjectStamp &stamp, ObjectWorld &target, QRect clip, bool bottomless) {
    ClippedObjectWorld clipped(target, clip);
    ExportContext context{world, clipped, bottomless, {}};
    render(context, placeStamp(stamp, target.nameBased()), stamp.position.x(), stamp.position.y(), stamp.z);
}

QByteArray encodeStamps(const QVector<ObjectStamp> &stamps) {
    CustomObjectLayer holder;
    holder.name = QStringLiteral("Placed objects");
    for (const auto &stamp : stamps) { holder.objects.append(stamp.object); }
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_5);
    stream << (stamps.isEmpty() ? QByteArray() : encodeObjectLayers({{QStringLiteral("stamps"), holder}})) << quint32(stamps.size());
    for (const auto &stamp : stamps) {
        stream << qint32(stamp.position.x()) << qint32(stamp.position.y()) << qint32(stamp.z) << quint8(stamp.rotation) << quint8(stamp.mirror);
    }
    return bytes;
}

QVector<ObjectStamp> decodeStamps(const QByteArray &bytes) {
    QDataStream stream(bytes);
    stream.setVersion(QDataStream::Qt_6_5);
    QByteArray objects;
    quint32 count = 0;
    stream >> objects >> count;
    if (stream.status() != QDataStream::Ok || count > 65536) { throw std::runtime_error("Invalid placed objects."); }
    if (count == 0) { return {}; }
    const auto holder = decodeObjectLayers(objects, 0).value(QStringLiteral("stamps"));
    if (holder.objects.size() != qsizetype(count)) { throw std::runtime_error("Invalid placed objects."); }
    QVector<ObjectStamp> stamps;
    for (quint32 i = 0; i < count; ++i) {
        qint32 x, y, z;
        quint8 rotation, mirror;
        stream >> x >> y >> z >> rotation >> mirror;
        if (stream.status() != QDataStream::Ok || rotation > 3 || mirror > 2) { throw std::runtime_error("Invalid placed objects."); }
        stamps.append({holder.objects[i], QPoint(x, y), z, rotation, mirror});
    }
    return stamps;
}

} // namespace wp
