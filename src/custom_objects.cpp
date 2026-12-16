#include "custom_objects.h"

#include "custom_terrain.h"
#include "java_project.h"
#include "nbt.h"

#include <QFileInfo>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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

PlacedObject placeObject(const CustomObject &object) {
    return {object.size, object.attributes, object.blocks, object.palette};
}

PlacedObject transformObject(const PlacedObject &object, int mirror, int rotateSteps, bool nameBased) {
    PlacedObject current = object;
    const auto setOffset = [](CustomObjectAttributes &attributes, ObjectVector offset) {
        if (offset.x || offset.y || offset.z) { attributes.offset = offset; } else { attributes.offset.reset(); }
    };
    if (mirror) {
        const bool yAxis = mirror == 2;
        PlacedObject next{current.size, current.attributes, QVector<qint32>(current.blocks.size()), current.palette};
        const auto dims = current.size;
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
        PlacedObject next{dims, current.attributes, QVector<qint32>(current.blocks.size()), current.palette};
        setOffset(next.attributes, offset);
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

std::optional<CustomObject> readJavaCustomObject(const Object &value) {
    try {
        if (value.is("org.pepsoft.worldpainter.layers.bo2.Bo2Object")) { return readBo2Object(value); }
    } catch (const std::exception &) {}
    return std::nullopt;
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
            result.objects.push_back(std::move(*object));
        }
    } else if (auto object = readJavaCustomObject(*provider)) {
        // A single object acts as its own provider.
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
            if (block < -1 || block >= object.palette.size()) { return false; }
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

bool wouldConnect(const ObjectBlock &one, const ObjectBlock &two) {
    const auto connecting = [](const TerrainMaterial &material) {
        return material.id.endsWith(u"_fence") || material.id.endsWith(u"glass_pane") || material.id == u"minecraft:iron_bars";
    };
    if (one.info.veryInsubstantial || two.info.veryInsubstantial) { return false; }
    if (connecting(one.material) || one.named(u"minecraft:cobblestone_wall") || connecting(two.material) ||
        two.named(u"minecraft:cobblestone_wall")) {
        return one.material.id == two.material.id || (one.solid() && one.opaque()) || (two.solid() && two.opaque());
    }
    return false;
}

struct ExportContext {
    const World &world;
    ObjectWorld &target;
    bool bottomless;
    int terrainHeight(int x, int y) const {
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
                const auto index = object.blockAt(dx, dy, dz);
                if (index < 0) { continue; }
                const auto &block = describe(index);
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
                        if (wouldConnect(block, world.blockAt(worldX - 1, worldY, worldZ)) || wouldConnect(block, world.blockAt(worldX, worldY - 1, worldZ)) ||
                            wouldConnect(block, world.blockAt(worldX + 1, worldY, worldZ)) || wouldConnect(block, world.blockAt(worldX, worldY + 1, worldZ))) {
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
                        if (wouldConnect(block, world.blockAt(worldX - 1, worldY, worldZ)) || wouldConnect(block, world.blockAt(worldX, worldY - 1, worldZ)) ||
                            wouldConnect(block, world.blockAt(worldX + 1, worldY, worldZ)) || wouldConnect(block, world.blockAt(worldX, worldY + 1, worldZ))) {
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
    shape.material = [&object, &finals](int dx, int dy, int dz) { return finals[object.blockAt(dx, dy, dz)]; };
    shape.undergroundMode = attributes.undergroundMode == CustomObjectAttributes::CollideAll ? ObjectShape::Collision::All
                          : attributes.undergroundMode == CustomObjectAttributes::CollideSolid ? ObjectShape::Collision::Solid
                          : ObjectShape::Collision::None;
    shape.extendFoundation = attributes.extendFoundation;
    shape.connectBlocks = attributes.connectBlocks && nameBased;
    shape.manageWaterlogged = attributes.manageWaterlogged && nameBased;
    shape.leafDecay = attributes.leafDecay;
    renderObject(context.target, shape, x, y, z, [&](int px, int py) { return context.terrainHeight(px, py); }, context.bottomless);
}

} // namespace

std::vector<ObjectPlacementFixup> exportCustomObjects(const World &world, const CustomObjectLayer &layer, ObjectWorld &target,
                                                      QRect area, QRect exported, qint64 seed, bool bottomless) {
    std::vector<ObjectPlacementFixup> fixups;
    ObjectProvider provider(layer);
    if (provider.empty() || layer.painted.isEmpty()) { return fixups; }
    ExportContext context{world, target, bottomless};
    const bool nameBased = target.nameBased();
    const int minHeight = target.minHeight(), maxHeight = target.maxHeight();
    const int density = layer.density * 64, gridX = layer.gridX, gridY = layer.gridY, displacement = layer.randomDisplacement;
    std::map<std::tuple<int, int, int>, PlacedObject> variants;
    const auto variant = [&](int index, int mirror, int steps) -> const PlacedObject & {
        auto key = std::tuple(index, mirror, steps);
        auto found = variants.find(key);
        if (found == variants.end()) {
            found = variants.emplace(key, transformObject(placeObject(layer.objects[index]), mirror, steps, nameBased)).first;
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
                    const auto &object = variant(index, mirror, steps);
                    const int z = *floating ? water + 1 : height;
                    const auto dims = object.size;
                    const auto offset = object.offset();
                    if (qint64(z) + offset.z >= maxHeight || qint64(z) + dims.z - 1 + offset.z < minHeight) { continue; }
                    if (!isRoom(context, object, x, y, z, *floating)) { continue; }
                    if (x + offset.x < exported.left() || x + offset.x + dims.x - 1 > exported.right() || y + offset.y < exported.top() ||
                        y + offset.y + dims.y - 1 > exported.bottom()) {
                        fixups.push_back({x, y, z, *floating});
                        continue;
                    }
                    render(context, object, x, y, z);
                }
            }
        }
    }
    return fixups;
}

void postProcessObjects(ObjectWorld &world, int x1, int x2, int y1, int y2) {
    const bool modern = world.nameBased();
    const int worldMin = world.minHeight(), worldMax = world.maxHeight() - 1;
    const auto dirt = resolveTerrainMaterial("minecraft:dirt", {});
    const auto netherrack = resolveTerrainMaterial("minecraft:netherrack", {});
    for (int x = x1; x <= x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            const int top = std::min(world.highestNonAirBlock(x, y), worldMax);
            if (top == std::numeric_limits<int>::min()) { continue; }
            ObjectBlock below = describeBlock(resolveTerrainMaterial("minecraft:air", {}));
            for (int z = worldMin; z <= top; ++z) {
                auto material = world.blockAt(x, y, z);
                if (modern) {
                    const bool covered = material.containsWater || material.named(u"minecraft:ice") || material.opaque();
                    if ((below.named(u"minecraft:grass_block") || below.named(u"minecraft:mycelium") || below.named(u"minecraft:farmland") ||
                         below.named(u"minecraft:dirt_path") || below.named(u"minecraft:grass_path")) && covered) {
                        world.setBlock(x, y, z - 1, dirt);
                    } else if ((below.named(u"minecraft:warped_nylium") || below.named(u"minecraft:crimson_nylium")) && material.opaque()) {
                        world.setBlock(x, y, z - 1, netherrack);
                    } else if (material.info.leaf && material.material.properties.value("persistent") != u"true") {
                        auto persistent = withProperty(material.material, "persistent", "true");
                        world.setBlock(x, y, z, persistent);
                        material = describeBlock(persistent);
                    }
                } else {
                    const int type = material.material.blockType, under = below.material.blockType;
                    if ((under == 2 || under == 110 || under == 60) &&
                        (type == 8 || type == 9 || type == 79 || (type >= 0 && material.info.opacity == 15))) {
                        world.setBlock(x, y, z - 1, dirt);
                    }
                    if ((type == 18 || type == 161) && (material.material.blockData & 4) == 0) {
                        auto persistent = legacyTerrainMaterial(type, material.material.blockData | 4);
                        world.setBlock(x, y, z, persistent);
                        material = describeBlock(persistent);
                    }
                }
                below = std::move(material);
            }
        }
    }
}

// --- Object files -------------------------------------------------------------------------------------------------

QStringList customObjectFileSuffixes() { return {"bo2", "bo3", "schematic", "schem", "nbt"}; }

namespace {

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

CustomObject loadCustomObject(const QString &name, const QString &suffix, const QByteArray &bytes) {
    const auto kind = suffix.toLower();
    if (kind == u"bo2") { return loadBo2(name, bytes); }
    throw std::runtime_error(QStringLiteral("Custom objects of type .%1 are not supported.").arg(suffix).toStdString());
}

CustomObject loadCustomObject(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { throw std::runtime_error(QStringLiteral("Could not read %1.").arg(path).toStdString()); }
    const QFileInfo info(path);
    auto object = loadCustomObject(info.completeBaseName(), info.suffix(), file.readAll());
    object.attributes.file = info.absoluteFilePath();
    return object;
}

} // namespace wp
