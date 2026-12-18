#include "biome_studio.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QPainter>
#include <QUuid>
#include <cmath>

#include "custom_objects.h"
#include "custom_terrain.h"
#include "java_project.h"
#include "plants.h"

namespace wp {
namespace {

QString coverId(const QString &id) { return id + ".cover"; }
QString plantsId(const QString &id) { return id + ".plants"; }
QString objectsId(const QString &id) { return id + ".objects"; }

int plantIndex(const QString &name) {
    const auto &catalog = plantCatalog();
    for (int i = 0; i < int(catalog.size()); ++i) {
        if (name.compare(QString::fromUtf8(catalog[i].name), Qt::CaseInsensitive) == 0) { return i; }
    }
    return -1;
}

std::optional<Terrain> slotFor(const World &world, const CustomTerrain &ground) {
    std::optional<Terrain> free;
    for (int i = int(Terrain::CustomFirst); i < int(Terrain::CustomEnd); ++i) {
        const auto slot = Terrain(i);
        const auto existing = world.customTerrain.constFind(slot);
        if (existing == world.customTerrain.cend()) {
            if (!free) { free = slot; }
        } else if (!ground.identity.isNull() && existing->identity == ground.identity) {
            return slot;
        }
    }
    return free;
}

CustomTerrain normalised(CustomTerrain terrain, const QString &name) {
    if (terrain.rows.isEmpty()) { return terrain; }
    if (terrain.name.trimmed().isEmpty()) { terrain.name = name; }
    if (terrain.identity.isNull()) { terrain.identity = QUuid::createUuid(); }
    if (terrain.rows.size() > 1 && terrain.mode == CustomTerrain::Mode::Simple) { terrain.mode = CustomTerrain::Mode::Noise; }
    for (auto &row : terrain.rows) { row.occurrence = std::max(1, row.occurrence); }
    if (terrain.mode == CustomTerrain::Mode::Noise) {
        int total = 0;
        for (const auto &row : terrain.rows) { total += row.occurrence; }
        // WorldPainter's noise mixes count occurrences in per mille.
        if (total != 1000) {
            int assigned = 0;
            for (int i = 0; i < terrain.rows.size(); ++i) {
                auto &row = terrain.rows[i];
                row.occurrence = i + 1 == terrain.rows.size() ? 1000 - assigned : std::max(1, row.occurrence * 1000 / total);
                assigned += row.occurrence;
            }
        }
    }
    return terrain;
}

QJsonArray rowsToJson(const CustomTerrain &terrain) {
    QJsonArray rows;
    for (const auto &row : terrain.rows) {
        QJsonObject value{{"block", row.material.id}, {"weight", row.occurrence}};
        if (!row.material.properties.isEmpty()) {
            QJsonObject properties;
            for (auto it = row.material.properties.cbegin(); it != row.material.properties.cend(); ++it) { properties[it.key()] = it.value(); }
            value["properties"] = properties;
        }
        rows.append(value);
    }
    return rows;
}

CustomTerrain rowsFromJson(const QJsonValue &value, const QString &name) {
    CustomTerrain terrain;
    terrain.name = name;
    for (const auto &entry : value.toArray()) {
        const auto row = entry.isString() ? QJsonObject{{"block", entry.toString()}} : entry.toObject();
        auto id = row.value("block").toString().trimmed();
        if (id.isEmpty()) { continue; }
        if (!id.contains(':')) { id.prepend("minecraft:"); }
        QMap<QString, QString> properties;
        const auto json = row.value("properties").toObject();
        for (auto it = json.begin(); it != json.end(); ++it) { properties.insert(it.key(), it.value().toVariant().toString()); }
        terrain.rows.append({resolveTerrainMaterial(id, properties), std::max(1, row.value("weight").toInt(1))});
    }
    return terrain;
}

quint32 mix(quint64 value) {
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdULL;
    value ^= value >> 33;
    return quint32(value);
}

} // namespace

TerrainMaterial studioMaterial(const QString &id) {
    return resolveTerrainMaterial(id.contains(':') ? id : "minecraft:" + id, {});
}

QStringList studioBiomeIds(const World &world) {
    QStringList ids;
    for (auto it = world.combinedLayers.cbegin(); it != world.combinedLayers.cend(); ++it) {
        if (it->palette == QLatin1String(StudioPalette)) { ids.append(it.key()); }
    }
    return ids;
}

std::optional<StudioBiome> readStudioBiome(const World &world, const QString &id) {
    const auto layer = world.combinedLayers.constFind(id);
    if (layer == world.combinedLayers.cend() || layer->palette != QLatin1String(StudioPalette)) { return std::nullopt; }
    StudioBiome biome;
    biome.name = layer->name;
    biome.description = layer->description;
    biome.color = layer->color;
    biome.biome = layer->biome;
    if (layer->terrain.startsWith("CUSTOM_")) {
        for (auto it = world.customTerrain.cbegin(); it != world.customTerrain.cend(); ++it) {
            if (javaTerrainName(it.key()) == layer->terrain) { biome.ground = it.value(); break; }
        }
    }
    for (const auto &component : layer->components) {
        const int percent = int(std::lround(component.factor * 100));
        if (component.id == coverId(id)) {
            const auto cover = world.groundCover.constFind(component.id);
            if (cover != world.groundCover.cend()) {
                biome.cover = cover->settings.material;
                biome.coverThickness = cover->settings.thickness;
                biome.coverDensity = percent;
            }
        } else if (component.id == plantsId(id)) {
            const auto plants = world.plantLayers.constFind(component.id);
            if (plants == world.plantLayers.cend()) { continue; }
            biome.plantDensity = percent;
            const auto &catalog = plantCatalog();
            for (int i = 0; i < plants->plants.size() && i < int(catalog.size()); ++i) {
                if (const auto &setting = plants->plants[i]; setting && setting->occurrence > 0) {
                    biome.plants.append({QString::fromUtf8(catalog[i].name), setting->occurrence, setting->growthFrom, setting->growthTo});
                }
            }
        } else if (component.id == objectsId(id)) {
            const auto objects = world.objectLayers.constFind(component.id);
            if (objects == world.objectLayers.cend()) { continue; }
            biome.objectDensity = objects->density;
            biome.objectSpacing = objects->gridX;
            biome.objects = objects->objects;
        } else {
            for (std::size_t tree = 0; tree < TreeComponentIds.size(); ++tree) {
                if (component.id == QLatin1String(TreeComponentIds[tree])) { biome.trees[tree] = percent; }
            }
        }
    }
    return biome;
}

QString applyStudioBiome(Document &document, StudioBiome biome, QString id) {
    biome.name = biome.name.trimmed();
    if (biome.name.isEmpty()) { throw std::runtime_error("Give the biome a name."); }
    if (id.isEmpty()) { id = "studio-" + QUuid::createUuid().toString(QUuid::WithoutBraces); }
    const auto &world = document.world();
    biome.ground = normalised(std::move(biome.ground), biome.name + " ground");
    biome.cover = normalised(std::move(biome.cover), biome.name + " cover");

    CombinedLayer layer;
    if (const auto previous = world.combinedLayers.constFind(id); previous != world.combinedLayers.cend()) { layer = previous.value(); }
    layer.name = biome.name;
    layer.description = biome.description.isEmpty() ? QStringLiteral("Made in the Biome Studio") : biome.description;
    layer.palette = StudioPalette;
    layer.color = biome.color;
    layer.biome = biome.biome;
    layer.terrain.clear();
    layer.components.clear();

    auto &history = document.history();
    history.beginMacro(QStringLiteral("Save biome %1").arg(biome.name));
    try {
        std::optional<Terrain> groundSlot;
        if (!biome.ground.rows.isEmpty()) {
            groundSlot = slotFor(world, biome.ground);
            if (!groundSlot) { throw std::runtime_error("All custom terrain slots are in use."); }
            if (world.customTerrain.value(*groundSlot) != biome.ground) { document.setCustomTerrain(*groundSlot, biome.ground); }
            layer.terrain = javaTerrainName(*groundSlot);
        }
        using Size = CombinedLayer::Component::Size;
        const auto factor = [](int percent) { return std::clamp(percent, 1, 100) / 100.f; };
        if (!biome.cover.rows.isEmpty() && biome.coverDensity > 0) {
            GroundCoverSettings cover;
            if (const auto existing = world.groundCover.constFind(coverId(id)); existing != world.groundCover.cend()) { cover = existing->settings; }
            cover.name = biome.name + " cover";
            cover.palette = StudioPalette;
            cover.material = biome.cover;
            cover.thickness = std::clamp(biome.coverThickness, 1, 255);
            cover.color = biome.color;
            if (!world.groundCover.contains(coverId(id)) || world.groundCover.value(coverId(id)).settings != cover) {
                document.setGroundCover(coverId(id), cover);
            }
            layer.components.append({coverId(id), factor(biome.coverDensity), Size::Bit});
        }
        if (!biome.plants.isEmpty() && biome.plantDensity > 0) {
            PlantLayer plants;
            if (const auto existing = world.plantLayers.constFind(plantsId(id)); existing != world.plantLayers.cend()) {
                plants = existing.value();
                plants.painted.clear();
            }
            plants.name = biome.name + " plants";
            plants.palette = StudioPalette;
            plants.color = biome.color;
            plants.plants.fill(std::nullopt, qsizetype(plantCatalog().size()));
            bool any = false;
            for (const auto &plant : biome.plants) {
                const int index = plantIndex(plant.plant);
                if (index < 0) { throw std::runtime_error(QStringLiteral("Unknown plant %1.").arg(plant.plant).toStdString()); }
                const auto &spec = plantCatalog()[index];
                const int from = std::clamp(plant.growthFrom, 1, spec.maxGrowth), to = std::clamp(plant.growthTo, from, spec.maxGrowth);
                plants.plants[index] = PlantSetting{std::clamp(plant.weight, 1, 32767), from, to};
                any = true;
            }
            if (any) {
                auto current = world.plantLayers.value(plantsId(id));
                current.painted.clear();
                if (!world.plantLayers.contains(plantsId(id)) || current != plants) { document.setPlantLayer(plantsId(id), plants); }
                layer.components.append({plantsId(id), factor(biome.plantDensity), Size::Bit});
            }
        }
        for (std::size_t tree = 0; tree < TreeComponentIds.size(); ++tree) {
            if (biome.trees[tree] > 0) { layer.components.append({TreeComponentIds[tree], factor(biome.trees[tree]), Size::Nibble}); }
        }
        if (!biome.objects.isEmpty() && biome.objectDensity > 0) {
            CustomObjectLayer objects;
            if (const auto existing = world.objectLayers.constFind(objectsId(id)); existing != world.objectLayers.cend()) {
                objects = existing.value();
                objects.painted.clear();
            }
            objects.name = biome.name + " objects";
            objects.palette = StudioPalette;
            objects.color = biome.color;
            objects.density = std::clamp(biome.objectDensity, 1, 100);
            objects.gridX = objects.gridY = std::clamp(biome.objectSpacing, 1, 512);
            if (objects.objects != biome.objects) {
                objects.objects = biome.objects;
                objects.java.clear();
            }
            auto current = world.objectLayers.value(objectsId(id));
            current.painted.clear();
            if (!world.objectLayers.contains(objectsId(id)) || current != objects) { document.setObjectLayer(objectsId(id), objects); }
            layer.components.append({objectsId(id), 1, Size::Nibble});
        }
        const int ingredients = layer.components.size() + int(!layer.terrain.isEmpty()) + int(layer.biome != -1);
        if (ingredients < 2) {
            throw std::runtime_error("Add at least two things to the biome: ground blocks, a Minecraft biome, plants, trees or objects.");
        }
        document.setCombinedLayer(id, layer);
        // Drop the parts the biome no longer uses.
        const auto used = [&](const QString &part) {
            return std::any_of(layer.components.cbegin(), layer.components.cend(), [&](const auto &c) { return c.id == part; });
        };
        if (!used(coverId(id)) && document.world().groundCover.contains(coverId(id))) { document.setGroundCover(coverId(id), std::nullopt); }
        if (!used(plantsId(id)) && document.world().plantLayers.contains(plantsId(id))) { document.setPlantLayer(plantsId(id), std::nullopt); }
        if (!used(objectsId(id)) && document.world().objectLayers.contains(objectsId(id))) { document.setObjectLayer(objectsId(id), std::nullopt); }
    } catch (...) {
        history.endMacro();
        if (history.canUndo()) { history.undo(); }
        throw;
    }
    history.endMacro();
    return id;
}

void removeStudioBiome(Document &document, const QString &id) {
    auto &history = document.history();
    history.beginMacro("Remove biome");
    try {
        document.setCombinedLayer(id, std::nullopt);
        if (document.world().groundCover.contains(coverId(id))) { document.setGroundCover(coverId(id), std::nullopt); }
        if (document.world().plantLayers.contains(plantsId(id))) { document.setPlantLayer(plantsId(id), std::nullopt); }
        if (document.world().objectLayers.contains(objectsId(id))) { document.setObjectLayer(objectsId(id), std::nullopt); }
    } catch (...) {
        history.endMacro();
        throw;
    }
    history.endMacro();
}

QJsonObject studioBiomeToJson(const StudioBiome &biome) {
    QJsonObject json{{"name", biome.name}, {"color", QColor::fromRgba(biome.color).name()}};
    if (!biome.description.isEmpty()) { json["description"] = biome.description; }
    if (!biome.ground.rows.isEmpty()) { json["ground"] = rowsToJson(biome.ground); }
    if (!biome.cover.rows.isEmpty()) {
        json["cover"] = QJsonObject{{"blocks", rowsToJson(biome.cover)}, {"thickness", biome.coverThickness}, {"density", biome.coverDensity}};
    }
    if (!biome.plants.isEmpty()) {
        QJsonArray plants;
        for (const auto &plant : biome.plants) {
            plants.append(QJsonObject{{"plant", plant.plant}, {"weight", plant.weight}, {"growthFrom", plant.growthFrom}, {"growthTo", plant.growthTo}});
        }
        json["plants"] = QJsonObject{{"density", biome.plantDensity}, {"list", plants}};
    }
    QJsonObject trees;
    static constexpr const char *names[]{"deciduous", "pine", "swamp", "jungle"};
    for (std::size_t i = 0; i < biome.trees.size(); ++i) {
        if (biome.trees[i] > 0) { trees[names[i]] = biome.trees[i]; }
    }
    if (!trees.isEmpty()) { json["trees"] = trees; }
    if (!biome.objects.isEmpty()) {
        QJsonArray objects;
        for (const auto &object : biome.objects) {
            QJsonObject value{{"name", object.name}, {"frequency", object.attributes.frequency},
                              {"randomRotation", object.attributes.randomRotation}};
            if (!object.attributes.file.isEmpty()) { value["file"] = object.attributes.file; }
            objects.append(value);
        }
        json["objects"] = QJsonObject{{"density", biome.objectDensity}, {"spacing", biome.objectSpacing}, {"list", objects}};
    }
    if (biome.biome >= 0) {
        const auto info = std::find_if(std::begin(BiomeTable), std::end(BiomeTable), [&](const BiomeInfo &b) { return b.javaId == biome.biome; });
        if (info != std::end(BiomeTable)) { json["minecraftBiome"] = QString::fromLatin1(info->modernId); }
        else { json["minecraftBiome"] = biome.biome; }
    }
    return json;
}

namespace {
int biomeFromJson(const QJsonValue &value) {
    if (value.isDouble()) { return value.toInt(-1); }
    auto name = value.toString().trimmed().toLower();
    if (name.isEmpty()) { return -1; }
    name.remove("minecraft:");
    for (const auto &info : BiomeTable) {
        if (name == QLatin1String(info.modernId) || name == QString::fromLatin1(info.label).toLower()) { return info.javaId; }
    }
    throw std::runtime_error(QStringLiteral("Unknown Minecraft biome %1.").arg(value.toString()).toStdString());
}
} // namespace

StudioBiome studioBiomeFromJson(const QJsonObject &json, const QString &directory) {
    StudioBiome biome;
    biome.name = json.value("name").toString().trimmed();
    biome.description = json.value("description").toString();
    if (const QColor color(json.value("color").toString()); color.isValid()) { biome.color = color.rgba(); }
    biome.ground = rowsFromJson(json.value("ground"), biome.name + " ground");
    const auto cover = json.value("cover").toObject();
    biome.cover = rowsFromJson(cover.value("blocks"), biome.name + " cover");
    biome.coverThickness = cover.value("thickness").toInt(1);
    biome.coverDensity = cover.value("density").toInt(100);
    const auto plants = json.value("plants").toObject();
    biome.plantDensity = plants.value("density").toInt(plants.isEmpty() ? 0 : 30);
    for (const auto &entry : plants.value("list").toArray()) {
        const auto plant = entry.isString() ? QJsonObject{{"plant", entry.toString()}} : entry.toObject();
        const auto name = plant.value("plant").toString();
        if (plantIndex(name) < 0) { throw std::runtime_error(QStringLiteral("Unknown plant %1.").arg(name).toStdString()); }
        const int from = plant.value("growthFrom").toInt(plant.value("growth").toInt(1));
        biome.plants.append({name, plant.value("weight").toInt(1), from, plant.value("growthTo").toInt(from)});
    }
    std::stable_sort(biome.plants.begin(), biome.plants.end(), [](const StudioPlant &a, const StudioPlant &b) {
        return plantIndex(a.plant) < plantIndex(b.plant);
    });
    for (auto &plant : biome.plants) { plant.plant = QString::fromUtf8(plantCatalog()[plantIndex(plant.plant)].name); }
    const auto trees = json.value("trees").toObject();
    static constexpr const char *names[]{"deciduous", "pine", "swamp", "jungle"};
    for (std::size_t i = 0; i < biome.trees.size(); ++i) { biome.trees[i] = std::clamp(trees.value(names[i]).toInt(0), 0, 100); }
    const auto objects = json.value("objects").toObject();
    biome.objectDensity = objects.value("density").toInt(objects.isEmpty() ? 0 : 20);
    biome.objectSpacing = objects.value("spacing").toInt(20);
    for (const auto &entry : objects.value("list").toArray()) {
        const auto object = entry.toObject();
        auto path = object.value("file").toString();
        if (path.isEmpty()) { throw std::runtime_error("Each object needs a file."); }
        if (QFileInfo(path).isRelative() && !directory.isEmpty()) { path = QDir(directory).filePath(path); }
        auto loaded = loadCustomObject(path);
        loaded.attributes.frequency = std::clamp(object.value("frequency").toInt(loaded.attributes.frequency), 1, 100);
        loaded.attributes.randomRotation = object.value("randomRotation").toBool(loaded.attributes.randomRotation);
        biome.objects.append(std::move(loaded));
    }
    biome.biome = biomeFromJson(json.value("minecraftBiome"));
    return biome;
}

QList<StudioBiome> builtInStudioBiomes() {
    const auto make = [](const char *json) {
        return studioBiomeFromJson(QJsonDocument::fromJson(json).object());
    };
    return {
        make(R"({"name":"Forest","color":"#3f8f3a","ground":[{"block":"grass_block","weight":9},{"block":"coarse_dirt","weight":1}],
                 "plants":{"density":35,"list":[{"plant":"Short Grass","weight":20},{"plant":"Fern","weight":4},{"plant":"Poppy","weight":1},{"plant":"Dandelion","weight":1}]},
                 "trees":{"deciduous":80},"minecraftBiome":"forest"})"),
        make(R"({"name":"Pine taiga","color":"#2f6b4a","ground":[{"block":"podzol","weight":3},{"block":"grass_block","weight":5},{"block":"coarse_dirt","weight":2}],
                 "plants":{"density":25,"list":[{"plant":"Fern","weight":6},{"plant":"Large Fern","weight":2},{"plant":"Sweet Berry Bush","weight":1}]},
                 "trees":{"pine":85},"minecraftBiome":"taiga"})"),
        make(R"({"name":"Desert","color":"#d9c47a","ground":[{"block":"sand","weight":9},{"block":"sandstone","weight":1}],
                 "plants":{"density":2,"list":[{"plant":"Dead Shrub","weight":4},{"plant":"Cactus","weight":1,"growthFrom":1,"growthTo":3}]},
                 "minecraftBiome":"desert"})"),
        make(R"({"name":"Beach","color":"#e8dca0","ground":[{"block":"sand","weight":8},{"block":"gravel","weight":1}],
                 "plants":{"density":3,"list":[{"plant":"Short Grass","weight":2},{"plant":"Sugar Cane","weight":1,"growthFrom":1,"growthTo":3}]},
                 "minecraftBiome":"beach"})"),
        make(R"({"name":"Snowy mountain","color":"#e8eef2","ground":[{"block":"stone","weight":6},{"block":"snow_block","weight":3},{"block":"gravel","weight":1}],
                 "cover":{"blocks":["snow_block"],"thickness":1,"density":70},"trees":{"pine":15},"minecraftBiome":"snowy_slopes"})"),
        make(R"({"name":"Swamp","color":"#4c6b3a","ground":[{"block":"grass_block","weight":6},{"block":"mud","weight":3},{"block":"clay","weight":1}],
                 "plants":{"density":30,"list":[{"plant":"Short Grass","weight":10},{"plant":"Blue Orchid","weight":1},{"plant":"Brown Mushroom","weight":1}]},
                 "trees":{"swamp":70},"minecraftBiome":"swamp"})"),
        make(R"({"name":"Jungle","color":"#2e8b2e","ground":[{"block":"grass_block","weight":8},{"block":"moss_block","weight":2}],
                 "plants":{"density":45,"list":[{"plant":"Short Grass","weight":10},{"plant":"Fern","weight":6},{"plant":"Large Fern","weight":3},{"plant":"Melon","weight":1}]},
                 "trees":{"jungle":90},"minecraftBiome":"jungle"})"),
        make(R"({"name":"Mesa","color":"#c4693a","ground":[{"block":"red_sand","weight":4},{"block":"terracotta","weight":3},{"block":"orange_terracotta","weight":2},{"block":"red_terracotta","weight":1}],
                 "plants":{"density":2,"list":[{"plant":"Dead Shrub","weight":3},{"plant":"Cactus","weight":1,"growthFrom":1,"growthTo":3}]},
                 "minecraftBiome":"badlands"})"),
        make(R"({"name":"Mushroom island","color":"#9a7aa0","ground":[{"block":"mycelium","weight":1}],
                 "plants":{"density":8,"list":[{"plant":"Red Mushroom","weight":1},{"plant":"Brown Mushroom","weight":1}]},
                 "minecraftBiome":"mushroom_fields"})"),
        make(R"({"name":"Flower meadow","color":"#7fbf4f","ground":[{"block":"grass_block","weight":1}],
                 "plants":{"density":60,"list":[{"plant":"Short Grass","weight":12},{"plant":"Tall Grass","weight":3},{"plant":"Oxeye Daisy","weight":2},{"plant":"Cornflower","weight":2},{"plant":"Poppy","weight":2},{"plant":"Allium","weight":1},{"plant":"Azure Bluet","weight":1}]},
                 "trees":{"deciduous":5},"minecraftBiome":"meadow"})"),
    };
}

QImage renderStudioPreview(const StudioBiome &biome, int size, quint64 seed) {
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    const auto colourOf = [](const TerrainMaterial &material) { return QColor::fromRgba(terrainMaterialInfo(material).color); };
    const auto pick = [&](const CustomTerrain &terrain, quint32 hash) -> std::optional<QColor> {
        if (terrain.rows.isEmpty()) { return std::nullopt; }
        int total = 0;
        for (const auto &row : terrain.rows) { total += std::max(1, row.occurrence); }
        int value = int(hash % quint32(total));
        for (const auto &row : terrain.rows) {
            value -= std::max(1, row.occurrence);
            if (value < 0) { return colourOf(row.material); }
        }
        return colourOf(terrain.rows.last().material);
    };
    const auto height = [&](int x, int z) {
        const double fx = x / double(size), fz = z / double(size);
        return 6 * std::sin(fx * 5.1 + seed % 7) * std::cos(fz * 4.3) + 3 * std::sin((fx + fz) * 11.0);
    };
    QVector<QColor> plantColours;
    QVector<int> plantWeights;
    int plantTotal = 0;
    for (const auto &plant : biome.plants) {
        const int index = plantIndex(plant.plant);
        if (index < 0 || plantCatalog()[index].materials.empty()) { continue; }
        plantColours.append(colourOf(plantMaterial(plantCatalog()[index].materials.front())));
        plantWeights.append(std::max(1, plant.weight));
        plantTotal += plantWeights.last();
    }
    for (int z = 0; z < size; ++z) {
        for (int x = 0; x < size; ++x) {
            const auto hash = mix(seed * 0x9e3779b97f4a7c15ULL + quint64(x) * 73856093ULL + quint64(z) * 19349663ULL);
            QColor colour = pick(biome.ground, hash).value_or(QColor(0x6f, 0x9e, 0x4f));
            if (const auto cover = pick(biome.cover, hash >> 8); cover && int(hash % 100) < biome.coverDensity) { colour = *cover; }
            if (plantTotal > 0 && int((hash >> 4) % 100) < biome.plantDensity) {
                int value = int((hash >> 12) % quint32(plantTotal));
                for (int i = 0; i < plantColours.size(); ++i) {
                    value -= plantWeights[i];
                    if (value < 0) { colour = plantColours[i]; break; }
                }
            }
            const double slope = height(x + 1, z) - height(x - 1, z) + height(x, z + 1) - height(x, z - 1);
            const int light = std::clamp(int(100 + slope * 18), 70, 135);
            image.setPixelColor(x, z, colour.lighter(light));
        }
    }
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    static const QColor treeColours[]{QColor(0x2f, 0x7a, 0x2a), QColor(0x1f, 0x4f, 0x33), QColor(0x4a, 0x6a, 0x2a), QColor(0x2a, 0x8f, 0x2a)};
    for (std::size_t tree = 0; tree < biome.trees.size(); ++tree) {
        const int count = biome.trees[tree] * size * size / 9000;
        for (int i = 0; i < count; ++i) {
            const auto hash = mix(seed + tree * 1000003 + quint64(i) * 2654435761ULL);
            const QPointF centre(hash % quint32(size), (hash >> 16) % quint32(size));
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 60));
            painter.drawEllipse(centre + QPointF(1.5, 1.5), 4, 4);
            painter.setBrush(treeColours[tree]);
            painter.drawEllipse(centre, 4, 4);
        }
    }
    if (!biome.objects.isEmpty() && biome.objectDensity > 0) {
        const int spacing = std::max(4, biome.objectSpacing);
        for (int z = spacing / 2; z < size; z += spacing) {
            for (int x = spacing / 2; x < size; x += spacing) {
                const auto hash = mix(seed ^ (quint64(x) << 20) ^ quint64(z));
                if (int(hash % 100) >= biome.objectDensity) { continue; }
                painter.setPen(QPen(QColor(0x5a, 0x3a, 0x1a), 1));
                painter.setBrush(QColor(0xa0, 0x80, 0x60));
                painter.drawRect(QRectF(x - 3, z - 3, 6, 6));
            }
        }
    }
    return image;
}

} // namespace wp
