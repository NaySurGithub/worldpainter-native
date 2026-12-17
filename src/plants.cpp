#include "plants.h"

#include <QSet>

namespace wp {

namespace {

constexpr const char *Directions[]{"north", "east", "south", "west"};

bool flooded(ObjectWorld &world, int x, int y, int z) {
    const auto above = world.blockAt(x, y, z + 1);
    return above.containsWater || above.named(u"minecraft:lava");
}

bool watery(ObjectWorld &world, int x, int y, int z) { return world.blockAt(x, y, z).containsWater; }

bool solidOrCactus(ObjectWorld &world, int x, int y, int z) {
    const auto block = world.blockAt(x, y, z);
    return block.named(u"minecraft:cactus") || !block.info.veryInsubstantial;
}

bool namedOneOf(const ObjectBlock &block, std::initializer_list<std::u16string_view> names) {
    return std::any_of(names.begin(), names.end(), [&](std::u16string_view name) { return block.named(name); });
}

bool validFoundation(PlantCategory category, ObjectWorld &world, int x, int y, int z, bool check) {
    const auto material = world.blockAt(x, y, z);
    const bool natural = material.solid() && material.opaque() && material.info.natural;
    switch (category) {
    case PlantCategory::PlantsAndFlowers:
    case PlantCategory::Saplings:
        return (!check || material.modded() || namedOneOf(material, {u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:coarse_dirt",
                    u"minecraft:podzol", u"minecraft:farmland", u"minecraft:rooted_dirt", u"minecraft:moss_block", u"minecraft:mud"}))
            && !flooded(world, x, y, z);
    case PlantCategory::Mushrooms:
    case PlantCategory::HangingDry:
        return (!check || material.modded() || natural) && !flooded(world, x, y, z);
    case PlantCategory::Crops:
        return (!check || material.modded() || namedOneOf(material, {u"minecraft:farmland", u"minecraft:grass_block", u"minecraft:dirt",
                    u"minecraft:coarse_dirt", u"minecraft:rooted_dirt", u"minecraft:grass_path", u"minecraft:dirt_path"}))
            && !flooded(world, x, y, z);
    case PlantCategory::SugarCane:
        return (!check || material.modded() || namedOneOf(material, {u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:coarse_dirt",
                    u"minecraft:podzol", u"minecraft:sand", u"minecraft:red_sand", u"minecraft:rooted_dirt", u"minecraft:moss_block", u"minecraft:mud"}))
            && (watery(world, x - 1, y, z) || watery(world, x, y - 1, z) || watery(world, x + 1, y, z) || watery(world, x, y + 1, z))
            && !flooded(world, x, y, z);
    case PlantCategory::Cactus:
        return (!check || material.modded() || namedOneOf(material, {u"minecraft:sand", u"minecraft:red_sand"}))
            && !solidOrCactus(world, x - 1, y, z + 1) && !solidOrCactus(world, x, y - 1, z + 1)
            && !solidOrCactus(world, x + 1, y, z + 1) && !solidOrCactus(world, x, y + 1, z + 1) && !flooded(world, x, y, z);
    case PlantCategory::Floating:
        return watery(world, x, y, z + 1);
    case PlantCategory::Nether:
        return validFoundation(PlantCategory::PlantsAndFlowers, world, x, y, z, check)
            || ((!check || material.modded() || material.named(u"minecraft:soul_soil")) && !flooded(world, x, y, z));
    case PlantCategory::End:
        return (!check || material.modded() || namedOneOf(material, {u"minecraft:end_stone", u"minecraft:chorus_plant"})) && !flooded(world, x, y, z);
    case PlantCategory::Water:
        return (!check || material.modded() || natural) && world.blockAt(x, y, z + 1).containsWater;
    case PlantCategory::HangingWater:
        return (!check || material.modded() || natural) && flooded(world, x, y, z);
    case PlantCategory::Dripleaf:
        if (!check) { return true; }
        return material.modded() || (world.blockAt(x, y, z + 1).containsWater
            ? namedOneOf(material, {u"minecraft:clay", u"minecraft:moss_block", u"minecraft:dirt", u"minecraft:coarse_dirt", u"minecraft:farmland",
                  u"minecraft:grass_block", u"minecraft:podzol", u"minecraft:rooted_dirt", u"minecraft:mycelium", u"minecraft:mud"})
            : namedOneOf(material, {u"minecraft:clay", u"minecraft:moss_block"}));
    case PlantCategory::Desert:
        return !check || material.modded() || namedOneOf(material, {u"minecraft:grass_block", u"minecraft:sand", u"minecraft:red_sand",
                   u"minecraft:dirt", u"minecraft:terracotta", u"minecraft:podzol", u"minecraft:coarse_dirt", u"minecraft:rooted_dirt",
                   u"minecraft:moss_block", u"minecraft:mud"}) || material.material.id.endsWith(u"_terracotta");
    case PlantCategory::Litter: {
        const auto above = world.blockAt(x, y, z + 1);
        return (!check || material.modded() || material.solid()) && !(above.containsWater || above.named(u"minecraft:lava"));
    }
    }
    return false;
}

int blockHeight(const Cell &cell) { return int(std::floor(double(cell.height) + 0.5)); }

RealisedPlant variablePlant(int index, std::vector<PlantCategory> categories, TerrainMaterial bottom, TerrainMaterial middle,
                            TerrainMaterial top, int growth) {
    RealisedPlant plant{index, growth, categories};
    plant.material = [bottom, middle, top, growth](int z) { return z == growth - 1 ? top : z == 0 ? bottom : middle; };
    plant.regrow = [=](int next) { return variablePlant(index, categories, bottom, middle, top, next); };
    return plant;
}

TerrainMaterial with(const TerrainMaterial &material, const QString &name, const QString &value) {
    return withProperty(material, name, value);
}

} // namespace

const std::vector<PlantSpec> &plantCatalog() {
    static const std::vector<PlantSpec> catalog{
#include "data/plants.inc"
    };
    return catalog;
}

TerrainMaterial plantMaterial(const PlantMaterial &material) {
    QMap<QString, QString> properties;
    QStringList order;
    for (const auto &[name, value] : material.properties) {
        properties.insert(QString::fromLatin1(name), QString::fromLatin1(value));
        order.append(QString::fromLatin1(name));
    }
    auto result = resolveTerrainMaterial(QString::fromLatin1(material.id), std::move(properties));
    result.propertyOrder = std::move(order);
    if (material.blockType >= 0) {
        result.blockType = material.blockType;
        result.blockData = material.blockData;
    }
    return result;
}

RealisedPlant realisePlant(int index, int growth, bool nameBased, JavaRandom &plantsRandom) {
    const auto &spec = plantCatalog().at(index);
    RealisedPlant plant{index, 1, spec.categories};
    const auto base = plantMaterial(spec.materials.front());
    const auto direction = [&] { return QString::fromLatin1(Directions[plantsRandom.nextInt(4)]); };
    const auto single = [&](TerrainMaterial material) { plant.material = [material](int) { return material; }; };
    const auto doubleHigh = [&](TerrainMaterial lower) {
        plant.height = 2;
        const auto upper = nameBased ? with(lower, "half", "upper") : legacyTerrainMaterial(175, 8);
        plant.material = [lower, upper](int z) { return z > 0 ? upper : lower; };
    };
    const auto variable = [&](TerrainMaterial bottom, TerrainMaterial middle, TerrainMaterial top) {
        plant = variablePlant(index, spec.categories, std::move(bottom), std::move(middle), std::move(top), growth);
    };
    const auto age = [&](const TerrainMaterial &material, int value) { return with(material, "age", QString::number(value)); };
    switch (index) {
    case 30: case 31: { // Pumpkin and melon stems
        auto material = age(base, growth - 1);
        single(with(material, "facing", direction()));
        return plant;
    }
    case 36: // Nether wart
        single(age(base, growth - 1));
        plant.foundation = RealisedPlant::Foundation::SoulSand;
        return plant;
    case 48: { // Kelp
        const auto middle = plantMaterial(spec.materials[1]);
        const auto top = with(plantMaterial(spec.materials[2]), "age", QString::number(plantsRandom.nextInt(26)));
        variable(middle, middle, top);
        return plant;
    }
    case 51: // Sea pickle
        single(with(base, "pickles", QString::number(growth)));
        return plant;
    case 56: { // Bamboo
        plant.height = growth;
        const auto none = plantMaterial(spec.materials[0]), small = with(none, "leaves", "small"), large = with(none, "leaves", "large");
        const QString ageValue = growth > 4 ? "1" : "0";
        plant.material = [=](int z) {
            if (z == 0) { return with(none, "age", ageValue); }
            if (z <= 2) { return with(growth <= 4 ? small : none, "age", ageValue); }
            if (z >= growth - 2) { return with(large, "age", ageValue); }
            return with(z == growth - 3 ? small : none, "age", ageValue);
        };
        return plant;
    }
    case 67: { // Big dripleaf
        const auto facing = direction();
        const auto stem = with(plantMaterial(spec.materials[0]), "facing", facing);
        const auto leaf = with(plantMaterial(spec.materials[2]), "facing", facing);
        variable(stem, stem, leaf);
        return plant;
    }
    case 68: case 69: // Pumpkin and melon
        single(base);
        plant.foundation = RealisedPlant::Foundation::Solid;
        return plant;
    case 70: case 71: // Carved pumpkin and jack-o'-lantern
        single(with(base, "facing", direction()));
        plant.foundation = RealisedPlant::Foundation::Solid;
        return plant;
    case 72: { // Vine
        const auto side = direction();
        auto plain = plantMaterial(spec.materials[1]);
        for (const auto *name : Directions) { plain = with(plain, QString::fromLatin1(name), "false"); }
        plain = with(with(plain, "down", "false"), side, "true");
        variable(with(plain, "down", "true"), plain, plain);
        return plant;
    }
    case 76: { // Glow berries
        const auto middle = plantMaterial(spec.materials[1]), top = plantMaterial(spec.materials[2]);
        plant.height = growth;
        plant.material = [middle, top, growth, &plantsRandom](int z) {
            const auto &material = z == growth - 1 ? top : middle;
            return with(material, "berries", plantsRandom.nextInt(4) == 0 ? "true" : "false");
        };
        return plant;
    }
    case 77: // Small dripleaf
        doubleHigh(with(base, "facing", direction()));
        return plant;
    case 80: case 88: // Pink petals and wildflowers
        single(with(with(base, "flower_amount", QString::number(growth)), "facing", direction()));
        return plant;
    case 81: // Pitcher pod
        if (growth < 4) { single(age(base, growth - 1)); }
        else { doubleHigh(age(base, growth - 1)); }
        return plant;
    case 89: // Leaf litter
        single(with(with(base, "segment_amount", QString::number(growth)), "facing", direction()));
        return plant;
    default:
        break;
    }
    switch (spec.kind) {
    case PlantKind::Simple:
        single(base);
        break;
    case PlantKind::DoubleHigh:
        doubleHigh(base);
        break;
    case PlantKind::Aging:
        single(age(base, growth - 1));
        break;
    case PlantKind::Variable:
    case PlantKind::Special:
        variable(plantMaterial(spec.materials[0]), plantMaterial(spec.materials[1]), plantMaterial(spec.materials[2]));
        break;
    }
    return plant;
}

std::optional<PlantCategory> plantFoundation(const RealisedPlant &plant, ObjectWorld &world, int x, int y, int height, bool check) {
    if (plant.foundation != RealisedPlant::Foundation::Categories) {
        const auto material = world.blockAt(x, y, height);
        const bool valid = !check || material.modded() ||
            (plant.foundation == RealisedPlant::Foundation::SoulSand ? material.named(u"minecraft:soul_sand") : material.solid());
        return valid ? std::optional(plant.categories.front()) : std::nullopt;
    }
    for (const auto category : plant.categories) {
        if (validFoundation(category, world, x, y, height, check)) { return category; }
    }
    return std::nullopt;
}

PlantProvider::PlantProvider(const PlantLayer &layer) {
    for (int i = 0; i < int(layer.plants.size()); ++i) {
        const auto &setting = layer.plants[i];
        if (!setting) { continue; }
        for (int j = 0; j < setting->occurrence; ++j) {
            growthOffset_.push_back(setting->growthFrom);
            growthRange_.push_back(qint8(setting->growthTo - setting->growthFrom));
            pool_.push_back(i);
        }
    }
}

RealisedPlant PlantProvider::next(bool nameBased, JavaRandom &plantsRandom) {
    const int index = random_.nextInt(int(pool_.size()));
    const int growth = growthRange_[index] == 0 ? growthOffset_[index] : growthOffset_[index] + random_.nextInt(growthRange_[index] + 1);
    return realisePlant(pool_[index], growth, nameBased, plantsRandom);
}

namespace {

void clearBlock(ObjectWorld &world, int x, int y, int z) {
    world.setBlock(x, y, z, world.blockAt(x, y, z).containsWater ? TerrainMaterial{"minecraft:water", {{"level", "0"}}, 9, 0}
                                                                 : TerrainMaterial{"minecraft:air", {}, 0, 0});
}

ObjectShape plantShape(const RealisedPlant &plant) {
    ObjectShape shape;
    shape.height = plant.height;
    auto material = plant.material;
    shape.material = [material](int, int, int z) { return material(z); };
    return shape;
}

} // namespace

void exportPlants(const World &world, const PlantLayer &layer, ObjectWorld &target, const PlantExportArea &area, qint64 seed,
                  JavaRandom &plantsRandom, bool bottomless) {
    PlantProvider provider(layer);
    if (provider.empty() || layer.painted.isEmpty()) { return; }
    const bool nameBased = target.nameBased();
    const int minHeight = target.minHeight(), maxY = target.maxHeight() - 1;
    const auto terrainHeight = [&](int x, int y) {
        const QPoint point(x, y);
        return world.contains(point) ? blockHeight(world.at(point)) : std::numeric_limits<int>::min();
    };
    const auto render = [&](const RealisedPlant &plant, int x, int y, int z) {
        renderObject(target, plantShape(plant), x, y, z, terrainHeight, bottomless);
    };
    const auto floating = [&](const RealisedPlant &plant, int x, int y, int z) {
        const int maxHeight = target.maxHeight();
        ObjectBlock existing;
        do {
            ++z;
            existing = target.blockAt(x, y, z);
        } while (z < maxHeight && existing.containsWater);
        if (z < maxHeight && existing.info.veryInsubstantial && !existing.named(u"minecraft:lava")) { render(plant, x, y, z); }
    };
    const TerrainMaterial farmland = resolveTerrainMaterial("minecraft:farmland", {{"moisture", "4"}});
    for (int tileX = area.tileX1; tileX <= area.tileX2; ++tileX) {
        for (int tileY = area.tileY1; tileY <= area.tileY2; ++tileY) {
            const QRect tile(tileX * 128, tileY * 128, 128, 128);
            if (!world.bounds.intersects(tile)) { continue; }
            bool painted = false;
            for (int z = std::max(tile.top(), world.bounds.top()); z <= std::min(tile.bottom(), world.bounds.bottom()) && !painted; ++z) {
                for (int x = std::max(tile.left(), world.bounds.left()); x <= std::min(tile.right(), world.bounds.right()); ++x) {
                    if (layer.painted.testBit(world.index({x, z}))) { painted = true; break; }
                }
            }
            if (!painted) { continue; }
            provider.setSeed(qint64(quint64(qint64(tileX)) << 32) ^ qint64(tileY) ^ seed);
            for (int x = tile.left(); x <= tile.right(); ++x) {
                for (int y = tile.top(); y <= tile.bottom(); ++y) {
                    const QPoint point(x, y);
                    if (!world.bounds.contains(point) || !layer.painted.testBit(world.index(point))) { continue; }
                    const auto &cell = world.at(point);
                    const int height = blockHeight(cell);
                    if (height < minHeight || height >= maxY) { continue; }
                    auto plant = provider.next(nameBased, plantsRandom);
                    const auto category = plantFoundation(plant, target, x, y, height, layer.onlyOnValidBlocks);
                    if (!category) { continue; }
                    if (*category != PlantCategory::Floating) {
                        for (int z = height + 1; z <= target.highestNonAirBlock(x, y); ++z) {
                            if (target.blockAt(x, y, z).info.vegetation) { clearBlock(target, x, y, z); }
                            else { break; }
                        }
                    }
                    if (*category == PlantCategory::Floating) {
                        floating(plant, x, y, height + 1);
                    } else if (*category == PlantCategory::Water || *category == PlantCategory::HangingWater ||
                               *category == PlantCategory::Dripleaf) {
                        if (plant.material(0).properties.contains("waterlogged")) {
                            render(plant, x, y, height + 1);
                        } else {
                            const int waterLevel = cell.water;
                            if (waterLevel > height) {
                                if (height + plant.height > waterLevel) {
                                    const int newHeight = waterLevel - height;
                                    if (newHeight < 1) { continue; }
                                    if (plant.regrow) { plant = plant.regrow(newHeight); }
                                    if (plant.height > newHeight) { continue; }
                                }
                                render(plant, x, y, height + 1);
                            }
                        }
                    } else if (*category == PlantCategory::Crops) {
                        if (target.blockAt(x, y, height).named(u"minecraft:farmland")) {
                            render(plant, x, y, height + 1);
                        } else if (layer.generateFarmland) {
                            target.setBlock(x, y, height, farmland);
                            render(plant, x, y, height + 1);
                        }
                    } else {
                        render(plant, x, y, height + 1);
                    }
                }
            }
        }
    }
}

void applyIncidentalPlant(const PlantLayer &layer, qint32 layerHash, ObjectWorld &target, int x, int y, int z, int intensity, qint64 seed,
                          JavaRandom &plantsRandom, const std::function<int(int x, int y)> &terrainHeight, bool bottomless) {
    PlantProvider provider(layer);
    if (provider.empty()) { return; }
    const qint64 columnSeed = qint64(quint64(seed) + quint64(qint64(x)) + quint64(qint64(y) * 4099) + quint64(qint64(z) * 65537) +
                                     quint64(qint64(layerHash)));
    JavaRandom random(columnSeed);
    if (!(intensity >= 100 || (intensity > 0 && random.nextInt(100) < intensity))) { return; }
    provider.setSeed(qint64(quint64(columnSeed) + 1));
    const bool nameBased = target.nameBased();
    auto plant = provider.next(nameBased, plantsRandom);
    const auto category = plantFoundation(plant, target, x, y, z - 1, layer.onlyOnValidBlocks);
    if (!category || z >= target.maxHeight() - 1) { return; }
    const auto render = [&](int atZ) { renderObject(target, plantShape(plant), x, y, atZ, terrainHeight, bottomless); };
    if (*category == PlantCategory::Floating) {
        // Java passes z + 1 here and the search starts one block higher still.
        int at = z + 1;
        const int maxHeight = target.maxHeight();
        ObjectBlock existing;
        do {
            ++at;
            existing = target.blockAt(x, y, at);
        } while (at < maxHeight && existing.containsWater);
        if (at < maxHeight && existing.info.veryInsubstantial && !existing.named(u"minecraft:lava")) { render(at); }
    } else if (*category == PlantCategory::Crops) {
        if (target.blockAt(x, y, z - 1).named(u"minecraft:farmland")) {
            render(z);
        } else if (layer.generateFarmland) {
            target.setBlock(x, y, z - 1, resolveTerrainMaterial("minecraft:farmland", {{"moisture", "4"}}));
            render(z);
        }
    } else {
        render(z);
    }
}

namespace {

const ObjectBlock &air() {
    static const auto block = describeBlock(TerrainMaterial{"minecraft:air", {}, 0, 0});
    return block;
}

const ObjectBlock &clearPlant(ObjectWorld &world, int x, int y, int z, bool keepWater) {
    if (keepWater && world.blockAt(x, y, z).containsWater) {
        static const TerrainMaterial water{"minecraft:water", {{"level", "0"}}, 9, 0};
        static const auto described = describeBlock(water);
        world.setBlock(x, y, z, water);
        return described;
    }
    world.setBlock(x, y, z, air().material);
    return air();
}

bool hasModernSupportRule(const QString &id);

bool modernSupported(const ObjectBlock &material, const ObjectBlock &below) {
    if (material.plantRule < 0) { material.plantRule = hasModernSupportRule(material.material.id) ? 1 : 0; }
    if (!material.plantRule) { return true; }
    const auto &id = material.material.id;
    const auto belowIs = [&](std::initializer_list<std::u16string_view> names) { return namedOneOf(below, names); };
    static const QSet<QString> flowers{"minecraft:grass", "minecraft:short_grass", "minecraft:fern", "minecraft:dandelion",
        "minecraft:poppy", "minecraft:blue_orchid", "minecraft:allium", "minecraft:azure_bluet", "minecraft:red_tulip",
        "minecraft:orange_tulip", "minecraft:white_tulip", "minecraft:pink_tulip", "minecraft:oxeye_daisy", "minecraft:cornflower",
        "minecraft:lily_of_the_valley", "minecraft:wither_rose", "minecraft:sweet_berry_bush"};
    static const QSet<QString> doubles{"minecraft:sunflower", "minecraft:lilac", "minecraft:tall_grass", "minecraft:large_fern",
        "minecraft:rose_bush", "minecraft:peony"};
    static const QSet<QString> reef{"minecraft:seagrass", "minecraft:sea_pickle", "minecraft:tube_coral", "minecraft:brain_coral",
        "minecraft:bubble_coral", "minecraft:fire_coral", "minecraft:horn_coral", "minecraft:dead_tube_coral", "minecraft:dead_brain_coral",
        "minecraft:dead_bubble_coral", "minecraft:dead_fire_coral", "minecraft:dead_horn_coral", "minecraft:tube_coral_fan",
        "minecraft:brain_coral_fan", "minecraft:bubble_coral_fan", "minecraft:fire_coral_fan", "minecraft:horn_coral_fan",
        "minecraft:dead_tube_coral_fan", "minecraft:dead_brain_coral_fan", "minecraft:dead_bubble_coral_fan",
        "minecraft:dead_fire_coral_fan", "minecraft:dead_horn_coral_fan"};
    const bool naturalBelow = below.solid() && below.opaque() && below.info.natural;
    const std::initializer_list<std::u16string_view> soil = {u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:coarse_dirt", u"minecraft:podzol", u"minecraft:farmland",
                       u"minecraft:rooted_dirt", u"minecraft:moss_block", u"minecraft:mud"};
    if (id == u"minecraft:dead_bush") {
        return belowIs({u"minecraft:grass_block", u"minecraft:sand", u"minecraft:red_sand", u"minecraft:dirt", u"minecraft:terracotta",
                        u"minecraft:podzol", u"minecraft:coarse_dirt", u"minecraft:rooted_dirt", u"minecraft:moss_block", u"minecraft:mud"}) ||
               below.material.id.endsWith(u"_terracotta");
    }
    if (flowers.contains(id)) { return belowIs(soil); }
    if (id == u"minecraft:red_mushroom" || id == u"minecraft:brown_mushroom") {
        return belowIs({u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:podzol", u"minecraft:coarse_dirt", u"minecraft:mycelium",
                        u"minecraft:stone", u"minecraft:granite", u"minecraft:diorite", u"minecraft:andesite"});
    }
    if (id == u"minecraft:wheat") { return below.named(u"minecraft:farmland"); }
    if (doubles.contains(id)) { return material.material.properties.value("half") != "lower" || belowIs(soil); }
    if (id == u"minecraft:cactus") {
        return (below.named(u"minecraft:sand") || below.named(u"minecraft:red_sand")) && below.material.properties.isEmpty() ||
               below.named(u"minecraft:cactus");
    }
    if (id == u"minecraft:sugar_cane") {
        return belowIs({u"minecraft:grass_block", u"minecraft:dirt", u"minecraft:podzol", u"minecraft:coarse_dirt", u"minecraft:rooted_dirt",
                        u"minecraft:moss_block", u"minecraft:mud", u"minecraft:sand", u"minecraft:red_sand", u"minecraft:sugar_cane"});
    }
    if (id == u"minecraft:nether_wart") { return below.named(u"minecraft:soul_sand"); }
    if (id == u"minecraft:chorus_flower" || id == u"minecraft:chorus_plant") {
        return below.named(u"minecraft:end_stone") || below.named(u"minecraft:chorus_plant");
    }
    if (id == u"minecraft:kelp" || id == u"minecraft:kelp_plant" || id == u"minecraft:tall_seagrass") {
        return naturalBelow || belowIs({u"minecraft:kelp", u"minecraft:kelp_plant", u"minecraft:tall_seagrass"});
    }
    if (reef.contains(id)) { return naturalBelow; }
    if (id == u"minecraft:lily_pad") { return below.containsWater; }
    return true;
}

bool hasModernSupportRule(const QString &id) {
    static const QSet<QString> rules{"minecraft:dead_bush", "minecraft:grass", "minecraft:short_grass", "minecraft:fern",
        "minecraft:dandelion", "minecraft:poppy", "minecraft:blue_orchid", "minecraft:allium", "minecraft:azure_bluet",
        "minecraft:red_tulip", "minecraft:orange_tulip", "minecraft:white_tulip", "minecraft:pink_tulip", "minecraft:oxeye_daisy",
        "minecraft:cornflower", "minecraft:lily_of_the_valley", "minecraft:wither_rose", "minecraft:sweet_berry_bush",
        "minecraft:red_mushroom", "minecraft:brown_mushroom", "minecraft:wheat", "minecraft:sunflower", "minecraft:lilac",
        "minecraft:tall_grass", "minecraft:large_fern", "minecraft:rose_bush", "minecraft:peony", "minecraft:cactus",
        "minecraft:sugar_cane", "minecraft:nether_wart", "minecraft:chorus_flower", "minecraft:chorus_plant", "minecraft:kelp",
        "minecraft:kelp_plant", "minecraft:tall_seagrass", "minecraft:seagrass", "minecraft:sea_pickle", "minecraft:tube_coral",
        "minecraft:brain_coral", "minecraft:bubble_coral", "minecraft:fire_coral", "minecraft:horn_coral", "minecraft:dead_tube_coral",
        "minecraft:dead_brain_coral", "minecraft:dead_bubble_coral", "minecraft:dead_fire_coral", "minecraft:dead_horn_coral",
        "minecraft:tube_coral_fan", "minecraft:brain_coral_fan", "minecraft:bubble_coral_fan", "minecraft:fire_coral_fan",
        "minecraft:horn_coral_fan", "minecraft:dead_tube_coral_fan", "minecraft:dead_brain_coral_fan",
        "minecraft:dead_bubble_coral_fan", "minecraft:dead_fire_coral_fan", "minecraft:dead_horn_coral_fan", "minecraft:lily_pad"};
    return rules.contains(id);
}

bool legacySupported(const ObjectBlock &material, const ObjectBlock &below) {
    const int type = material.material.blockType, under = below.material.blockType;
    switch (type) {
    case 32: return under == 12 || under == 3 || under == 159 || under == 172; // dead bush
    case 31: case 38: case 37: return under == 2 || under == 3; // tall grass and flowers
    case 40: case 39: return under == 2 || under == 3 || under == 110 || under == 1; // mushrooms
    case 59: return under == 60; // wheat
    case 175: return (material.material.blockData & 8) || under == 2 || under == 3; // large flowers
    case 81: return under == 12 || under == 81; // cactus
    case 83: return under == 2 || under == 3 || under == 12 || under == 83; // sugar cane
    case 115: return under == 88; // nether wart
    case 200: case 199: return under == 121 || under == 199; // chorus
    case 111: return below.containsWater; // lily pad
    default: return true;
    }
}

} // namespace

namespace {

// PostProcessor.dropFluid: the fluid falls through empty and insubstantial blocks below it.
void dropFluid(ObjectWorld &world, int x, int y, int z, bool lava) {
    const int minZ = world.minHeight();
    const TerrainMaterial falling = lava ? TerrainMaterial{"minecraft:lava", {{"level", "8"}}, 11, 10}
                                         : TerrainMaterial{"minecraft:water", {{"level", "8"}}, 9, 9};
    int floor = z - 1;
    for (; floor > minZ; --floor) {
        const auto material = world.blockAt(x, y, floor);
        if (material.empty || (material.info.insubstantial && !material.named(lava ? u"minecraft:lava" : u"minecraft:water"))) {
            world.setBlock(x, y, floor, falling);
        } else {
            break;
        }
    }
    if (floor >= minZ && floor < z - 1 &&
        namedOneOf(world.blockAt(x, y, floor), {u"minecraft:grass_block", u"minecraft:mycelium", u"minecraft:farmland"})) {
        world.setBlock(x, y, floor, TerrainMaterial{"minecraft:dirt", {}, 3, 0});
    }
}

// PostProcessor.dropBlock: the block falls onto the first solid floor below it, crushing insubstantial blocks on the
// way, or disappears into the void.
void dropBlock(ObjectWorld &world, int x, int y, int z) {
    const int minZ = world.minHeight();
    int floor = z - 1;
    for (; floor > minZ; --floor) {
        const auto &material = world.blockAt(x, y, floor);
        if (material.info.insubstantial) {
            world.setBlock(x, y, floor, TerrainMaterial{"minecraft:air", {}, 0, 0});
        } else if (!material.named(u"minecraft:air") && !material.named(u"minecraft:water") && !material.named(u"minecraft:lava")) {
            break;
        }
    }
    if (floor < minZ) {
        world.setBlock(x, y, z, TerrainMaterial{"minecraft:air", {}, 0, 0});
    } else if (floor < z - 1) {
        const auto block = world.blockAt(x, y, z).material;
        world.setBlock(x, y, z, TerrainMaterial{"minecraft:air", {}, 0, 0});
        world.setBlock(x, y, floor + 1, block);
    }
}

[[noreturn]] void unsupportedFluidMode(bool lava) {
    // Java1_15PostProcessor and Java1_2PostProcessor throw for these modes.
    throw std::runtime_error(lava ? "WorldPainter cannot support floating lava; choose Drop or Leave floating."
                                  : "WorldPainter cannot support floating water; choose Drop or Leave floating.");
}

bool floatingFire(ObjectWorld &world, int x, int y, int z, const ObjectBlock &below, const ObjectBlock &above) {
    return below.empty && above.empty && world.blockAt(x - 1, y, z).empty && world.blockAt(x + 1, y, z).empty &&
           world.blockAt(x, y - 1, z).empty && world.blockAt(x, y + 1, z).empty;
}

} // namespace

void removeUnsupportedPlants(ObjectWorld &world, int x1, int x2, int y1, int y2, int minZ, int maxZ,
                             const DimensionExportSettings &settings) {
    using FloatMode = DimensionExportSettings::FloatMode;
    const bool modern = world.nameBased();
    // Floating sand, gravel or concrete powder (Java's switch on the block); returns the block left in its place.
    const auto floating = [&](int x, int y, int z, FloatMode mode, const TerrainMaterial &support) -> std::optional<TerrainMaterial> {
        switch (mode) {
        case FloatMode::Drop: dropBlock(world, x, y, z); return TerrainMaterial{"minecraft:air", {}, 0, 0};
        case FloatMode::Support: world.setBlock(x, y, z, support); return support;
        case FloatMode::LeaveFloating: return std::nullopt;
        }
        return std::nullopt;
    };
    static const TerrainMaterial stone{"minecraft:stone", {}, 1, 0}, sandstone{"minecraft:sandstone", {}, 24, 0},
        redSandstone{"minecraft:red_sandstone", {}, 179, 0};
    const int worldMin = world.minHeight(), worldMax = world.maxHeight() - 1;
    const int bottom = std::max(minZ, worldMin);
    for (int x = x1; x <= x2; ++x) {
        for (int y = y1; y <= y2; ++y) {
            const int top = std::min({world.highestNonAirBlock(x, y), worldMax, maxZ});
            if (top == std::numeric_limits<int>::min()) { continue; }
            // Descriptions are referenced rather than copied; the stores hold the few that this pass creates.
            ObjectBlock belowStore, materialStore;
            const ObjectBlock *belowPointer = bottom <= worldMin ? &air() : &world.blockAt(x, y, bottom - 1);
            const ObjectBlock *abovePointer = &world.blockAt(x, y, bottom);
            const auto replaceBelow = [&](ObjectBlock block) { belowStore = std::move(block); belowPointer = &belowStore; };
            const auto replaceMaterial = [&](const ObjectBlock &block) { materialStore = block; return &materialStore; };
            for (int z = bottom; z <= top; ++z) {
                const ObjectBlock *materialPointer = abovePointer;
                abovePointer = z < worldMax ? &world.blockAt(x, y, z + 1) : &air();
                const auto &below = *belowPointer;
                const auto &above = *abovePointer;
                // Covered grass, mycelium and farmland become dirt.
                if (modern) {
                    if (below.coveredToDirt &&
                        ((*materialPointer).containsWater || ((*materialPointer).named(u"minecraft:ice") && (*materialPointer).material.properties.isEmpty()) ||
                         (*materialPointer).opaque())) {
                        const TerrainMaterial dirt{"minecraft:dirt", {}, 3, 0};
                        world.setBlock(x, y, z - 1, dirt);
                        replaceBelow(describeBlock(dirt));
                    }
                    if (below.snowy) {
                        const bool snowy = namedOneOf((*materialPointer), {u"minecraft:snow", u"minecraft:snow_block", u"minecraft:powder_snow"});
                        if ((below.snowy == 2) != snowy) {
                            const auto changed = withProperty(below.material, "snowy", snowy ? "true" : "false");
                            world.setBlock(x, y, z - 1, changed);
                            replaceBelow(describeBlock(changed));
                        }
                    }
                } else {
                    const int under = below.material.blockType, type = (*materialPointer).material.blockType;
                    if ((under == 2 || under == 110 || under == 60) &&
                        (type == 8 || type == 9 || type == 79 || (type >= 0 && type <= 255 && (*materialPointer).opaque()))) {
                        const TerrainMaterial dirt{"minecraft:dirt", {}, 3, 0};
                        world.setBlock(x, y, z - 1, dirt);
                        replaceBelow(describeBlock(dirt));
                    }
                }
                if (modern) {
                    if (below.nylium && (*materialPointer).opaque() && !below.coveredToDirt) {
                        const TerrainMaterial netherrack{"minecraft:netherrack", {}, 87, 0};
                        world.setBlock(x, y, z - 1, netherrack);
                        replaceBelow(describeBlock(netherrack));
                    }
                    const auto &current = *materialPointer;
                    const bool sand = current.named(u"minecraft:sand") || current.named(u"minecraft:red_sand");
                    const bool powder = current.material.id.endsWith(QLatin1String("_concrete_powder")) && current.material.id.startsWith(QLatin1String("minecraft:"));
                    if (sand || current.named(u"minecraft:gravel") || powder) {
                        if (below.info.veryInsubstantial) {
                            const auto mode = sand ? settings.sand : powder ? settings.cement : settings.gravel;
                            // Java compares with the plain RED_SAND material.
                            const bool red = current.named(u"minecraft:red_sand") && current.material.properties.isEmpty();
                            if (auto replaced = floating(x, y, z, mode, sand ? (red ? redSandstone : sandstone) : stone)) {
                                materialPointer = replaceMaterial(describeBlock(*replaced));
                            }
                        }
                    } else if (current.named(u"minecraft:lava") && below.info.veryInsubstantial && !below.named(u"minecraft:lava")) {
                        if (settings.lava == FloatMode::Drop) { dropFluid(world, x, y, z, true); }
                        else if (settings.lava == FloatMode::Support) { unsupportedFluidMode(true); }
                    } else if ((*materialPointer).named(u"minecraft:snow") &&
                               ((below.named(u"minecraft:ice") && below.material.properties.isEmpty()) || below.named(u"minecraft:snow") ||
                                below.empty || below.named(u"minecraft:packed_ice"))) {
                        materialPointer = replaceMaterial(clearPlant(world, x, y, z, true));
                    } else if ((*materialPointer).named(u"minecraft:fire") && floatingFire(world, x, y, z, below, above)) {
                        materialPointer = replaceMaterial(clearPlant(world, x, y, z, true));
                    }
                } else {
                    const int type = (*materialPointer).material.blockType, under = below.material.blockType;
                    if (type == 12 || type == 13 || type == 252) {
                        if (below.info.veryInsubstantial) {
                            const auto mode = type == 12 ? settings.sand : type == 13 ? settings.gravel : settings.cement;
                            const auto support = type == 12 ? ((*materialPointer).material.blockData == 1 ? redSandstone : sandstone) : stone;
                            if (auto replaced = floating(x, y, z, mode, support)) { materialPointer = replaceMaterial(describeBlock(*replaced)); }
                        }
                    } else if ((type == 8 || type == 9) && under != 8 && under != 9 && below.info.veryInsubstantial) {
                        if (settings.water == FloatMode::Drop) { dropFluid(world, x, y, z, false); }
                        else if (settings.water == FloatMode::Support) { unsupportedFluidMode(false); }
                    } else if ((type == 10 || type == 11) && under != 10 && under != 11 && below.info.veryInsubstantial) {
                        if (settings.lava == FloatMode::Drop) { dropFluid(world, x, y, z, true); }
                        else if (settings.lava == FloatMode::Support) { unsupportedFluidMode(true); }
                    } else if (type == 78 && (under == 79 || under == 78 || under == 0 || under == 174)) {
                        materialPointer = replaceMaterial(clearPlant(world, x, y, z, false));
                    } else if (type == 51 && floatingFire(world, x, y, z, below, above)) {
                        materialPointer = replaceMaterial(clearPlant(world, x, y, z, false));
                    }
                }
                if (settings.removePlants && !below.modded()) {
                    if (modern ? !modernSupported((*materialPointer), below) : !legacySupported((*materialPointer), below)) {
                        materialPointer = replaceMaterial(clearPlant(world, x, y, z, modern));
                    }
                }
                // Java1_2PostProcessor: a double plant's upper half needs one below it, and its lower half an upper half above.
                if (settings.removePlants && !modern && (*materialPointer).material.blockType == 175) {
                    const bool upper = (*materialPointer).material.blockData & 8;
                    const bool paired = upper ? below.material.blockType == 175
                                              : above.material.blockType == 175 && (above.material.blockData & 8);
                    if (!paired) { materialPointer = replaceMaterial(clearPlant(world, x, y, z, false)); }
                }
                if (settings.removePlants && modern && (*materialPointer).info.vegetation && (*materialPointer).material.properties.contains("half")) {
                    const auto half = (*materialPointer).material.properties.value("half");
                    const auto &other = half == "upper" ? below : above;
                    const bool paired = other.material.id == (*materialPointer).material.id && other.material.properties.contains("half") &&
                        other.material.properties.value("half") == (half == "upper" ? "lower" : "upper");
                    const bool youngPitcher = (*materialPointer).named(u"minecraft:pitcher_crop") &&
                        (*materialPointer).material.properties.value("age", "0").toInt() < 3;
                    if (!paired && (half == "upper" || !youngPitcher)) { materialPointer = replaceMaterial(clearPlant(world, x, y, z, true)); }
                }
                if (modern && (*materialPointer).containsWater && below.info.veryInsubstantial && !below.containsWater) {
                    if (settings.water == FloatMode::Drop) { dropFluid(world, x, y, z, false); }
                    else if (settings.water == FloatMode::Support) { unsupportedFluidMode(false); }
                }
                if (materialPointer == &materialStore) {
                    belowStore = std::move(materialStore);
                    belowPointer = &belowStore;
                } else {
                    belowPointer = materialPointer;
                }
            }
        }
    }
}

} // namespace wp
