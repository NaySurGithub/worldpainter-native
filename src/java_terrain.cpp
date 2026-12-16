#include "java_project.h"
#include "java_serialization.h"
#include "perlin_noise.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>

namespace wp {
namespace {

using java::Object;
using Height = std::function<double(int, int)>;
constexpr int TileSize = 128;
constexpr float LargeBlobs = 65.537f, SmallBlobs = 16.411f, TinyBlobs = 4.099f;

Height readHeightMap(const Object *map, int depth = 0) {
    if (!map || !map->descriptor || depth >= 64 ||
        !map->descriptor->text.startsWith("org.pepsoft.worldpainter.heightMaps.")) { return {}; }
    const auto type = map->descriptor->text.section('.', -1);
    if (type == "ConstantHeightMap" || type == "NoiseHeightMap") {
        const double height = map->number("version") == 0 ? double(std::bit_cast<float>(quint32(map->number("height"))))
                                                        : std::bit_cast<double>(quint64(map->number("dHeight")));
        if (!std::isfinite(height)) { return {}; }
        if (type == "ConstantHeightMap") { return [height](int, int) { return height; }; }
        const double scale = std::bit_cast<double>(quint64(map->number("scale")));
        const int octaves = map->number("octaves");
        const auto *perlin = map->get("perlinNoise");
        if (!perlin || !std::isfinite(scale) || scale <= 0 || octaves < 1 || octaves > 10) { return {}; }
        return [noise = PerlinNoise(perlin->number("seed")), scale, height, octaves](int x, int z) {
            const double nx = x / double(LargeBlobs) / scale, nz = z / double(LargeBlobs) / scale;
            double value = 0;
            for (int octave = 0; octave < octaves; ++octave) {
                value += noise.sample(nx * (1 << octave), nz * (1 << octave));
            }
            return (value / octaves + 0.5) * height;
        };
    }
    using Combine = double (*)(double, double);
    const std::pair<QLatin1String, Combine> operations[]{
        {QLatin1String("SumHeightMap"), [](double a, double b) { return a + b; }},
        {QLatin1String("DifferenceHeightMap"), [](double a, double b) { return a - b; }},
        {QLatin1String("ProductHeightMap"), [](double a, double b) { return a * b; }},
        {QLatin1String("MinimisingHeightMap"), [](double a, double b) { return std::min(a, b); }},
        {QLatin1String("MaximisingHeightMap"), [](double a, double b) { return std::max(a, b); }}
    };
    const auto op = std::find_if(std::begin(operations), std::end(operations),
                                 [&](const auto &operation) { return operation.first == type; });
    const auto *children = map->get("children");
    if (op == std::end(operations) || !children || children->children.size() != 2) { return {}; }
    auto first = readHeightMap(children->children[0], depth + 1);
    auto second = readHeightMap(children->children[1], depth + 1);
    if (!first || !second) { return {}; }
    return [first = std::move(first), second = std::move(second), combine = op->second](int x, int z) {
        return combine(first(x, z), second(x, z));
    };
}

enum class ThemeLayer { Frost, Lava, Void, Resources, Caverns, Chasms, Caves };

struct HeightRule {
    ThemeLayer layer;
    int start, fullStart, fullEnd, end;
};

std::optional<std::vector<HeightRule>> readHeightRules(const Object &theme) {
    std::vector<HeightRule> rules;
    const auto *map = theme.get("layerMap");
    if (!map) { return rules; }
    if (const auto *values = theme.get("discreteValues"); values && !values->children.empty()) { return std::nullopt; }
    if (map->children.size() % 2 != 0) { return std::nullopt; }
    if (map->children.empty()) { return rules; }
    constexpr const char *layerNames[]{"Frost", "FloodWithLava", "Void", "Resources", "Caverns", "Chasms", "Caves"};
    for (std::size_t i = 0; i < map->children.size(); i += 2) {
        const auto *filter = map->children[i];
        const auto *layer = map->children[i + 1];
        if (!filter || !filter->is("org.pepsoft.worldpainter.themes.HeightFilter") || !layer || !layer->descriptor ||
            !layer->descriptor->text.startsWith("org.pepsoft.worldpainter.layers.")) { return std::nullopt; }
        const auto name = layer->descriptor->text.section('.', -1);
        const auto kind = std::find_if(std::begin(layerNames), std::end(layerNames),
                                       [&](const char *candidate) { return name == QLatin1String(candidate); });
        if (kind == std::end(layerNames)) { return std::nullopt; }
        const auto bound = [&](const char *field) { return int(std::clamp<qint64>(filter->number(QLatin1String(field)), -65536, 65536)); };
        rules.push_back({ThemeLayer(kind - std::begin(layerNames)), bound("start"), bound("fullStart"), bound("fullEnd"), bound("end")});
    }
    return rules;
}

void applyHeightRule(Cell &cell, const HeightRule &rule, int height, JavaRandom &random) {
    const int level = javaHeightFilterLevel(height, rule.start, rule.fullStart, rule.fullEnd, rule.end);
    const auto paint = [&](Layer layer) {
        const bool set = level > 0 && (level == 15 || random.nextInt(15) < level);
        if (set) { cell.layers |= quint8(layer); }
        else { cell.layers &= ~quint8(layer); }
    };
    switch (rule.layer) {
        case ThemeLayer::Frost: paint(Layer::Frost); break;
        case ThemeLayer::Lava: paint(Layer::Lava); break;
        case ThemeLayer::Void: paint(Layer::Void); break;
        case ThemeLayer::Resources: cell.resourceLevel = level; break;
        case ThemeLayer::Caverns: cell.cavernLevel = level; break;
        case ThemeLayer::Chasms: cell.chasmLevel = level; break;
        case ThemeLayer::Caves: cell.caveLevel = level; break;
    }
}

} // namespace

TerrainTheme javaFactoryTheme(const Object &factory, const World &world) {
    const auto *theme = factory.get("theme");
    if (theme && !theme->is("org.pepsoft.worldpainter.themes.SimpleTheme")) { return {}; }
    const auto &settings = theme ? *theme : factory;
    const auto *table = settings.get("terrainRangesTable");
    const auto rules = readHeightRules(settings);
    if (!table || !rules) { return {}; }
    const int minimum = factory.number("minHeight");
    const int maximum = factory.number("maxHeight") == 0 ? 128 : int(factory.number("maxHeight"));
    const int themeMin = settings.number("minHeight", minimum);
    const int themeMax = settings.number("maxHeight", maximum) == 0 ? maximum : int(settings.number("maxHeight", maximum));
    const int water = settings.number("waterHeight", world.seaLevel);
    if (minimum < -32768 || maximum > 32768 || minimum >= maximum || water < MinY || water > MaxY ||
        themeMin < -32768 || themeMax > 32768 || themeMin >= themeMax ||
        table->children.size() < std::size_t(themeMax - themeMin)) { return {}; }
    std::vector<Terrain> palette;
    palette.reserve(themeMax - themeMin);
    for (int i = 0; i < themeMax - themeMin; ++i) {
        const auto *entry = table->children[i];
        const auto material = std::find_if(std::begin(JavaTerrainNames), std::end(JavaTerrainNames), [&](const char *candidate) {
            return entry && entry->text == QLatin1String(candidate);
        });
        auto terrain = material != std::end(JavaTerrainNames) ? builtinTerrain(int(material - std::begin(JavaTerrainNames))) : Terrain::Count;
        if (entry && entry->text.startsWith("CUSTOM_")) {
            const int slot = entry->text.sliced(7).toInt() - 1;
            if (slot >= 0 && slot < CustomTerrainCount) {
                const auto candidate = Terrain(int(Terrain::CustomFirst) + slot);
                if (world.customTerrain.contains(candidate)) { terrain = candidate; }
            }
        }
        palette.push_back(terrain);
    }

    const PerlinNoise themeNoise(settings.number("seed"));
    const bool randomise = settings.number("randomise"), beaches = settings.number("beaches");

    // Java's SimpleTheme keeps the feathering RNG in a process-wide static field.
    return [palette = std::move(palette), rules = std::move(*rules), themeNoise, randomise, beaches,
            themeMin, themeMax, water, random = JavaRandom(0)](QPoint point, Cell &cell) mutable {
        const int rounded = std::clamp(int(std::floor(double(cell.height) + 0.5)), themeMin, themeMax - 1);
        int elevation = rounded;
        const bool beach = beaches && rounded >= water - 2 && rounded <= water + 1;
        if (!beach && randomise) {
            const int x = point.x() & (TileSize - 1), z = point.y() & (TileSize - 1);
            elevation = int(elevation + themeNoise.sample(x / SmallBlobs, z / SmallBlobs, elevation / SmallBlobs) * 5);
            elevation = int(elevation + themeNoise.sample(x / TinyBlobs, z / TinyBlobs, elevation / TinyBlobs) * 5);
            elevation = std::clamp(elevation, themeMin, themeMax - 1);
        }
        cell.terrain = beach ? Terrain::Beach : palette[elevation - themeMin];
        for (const auto &rule : rules) { applyHeightRule(cell, rule, rounded, random); }
    };
}

bool fillJavaTileFactory(const Object &factory, DimensionKey key, World &world, QRect retained) {
    const auto heightAt = readHeightMap(factory.get("heightMap"));
    const auto applyTheme = javaFactoryTheme(factory, world);
    if (!heightAt || !applyTheme) { return false; }
    const auto *theme = factory.get("theme");
    const auto &settings = theme ? *theme : factory;
    const int minimum = factory.number("minHeight");
    const int maximum = factory.number("maxHeight") == 0 ? 128 : int(factory.number("maxHeight"));
    const int water = settings.number("waterHeight", world.seaLevel);
    const bool lava = factory.number("floodWithLava");
    for (int tx = world.bounds.left() >> 7; tx <= world.bounds.right() >> 7; ++tx) {
        for (int tz = world.bounds.top() >> 7; tz <= world.bounds.bottom() >> 7; ++tz) {
            const QPoint origin(tx * TileSize, tz * TileSize);
            if (retained.contains(QRect(origin, QSize(TileSize, TileSize)))) { continue; }
            // Java generates the whole tile in X-major order, including columns later hidden by a crop.
            for (int x = 0; x < TileSize; ++x) {
                for (int z = 0; z < TileSize; ++z) {
                    const QPoint point = origin + QPoint(x, z);
                    const float height = std::clamp(float(heightAt(point.x(), point.y())), float(minimum), float(maximum - 1));
                    if (!std::isfinite(height)) { return false; }
                    const int raw = int((height - minimum) * 256);
                    const float storedHeight = raw / 256.0f + minimum;
                    Cell cell{.height = storedHeight, .water = qint16(water), .biome = key.id == Nether.id ? Biome::NetherWastes : key.id == End.id ? Biome::TheEnd :
                        storedHeight < water ? Biome::Ocean : Biome::Plains, .layers = lava ? quint8(Layer::Lava) : quint8(0)};
                    applyTheme(point, cell);
                    if (!world.bounds.contains(point) || retained.contains(point)) { continue; }
                    if (cell.terrain == Terrain::Count) { return false; }
                    cell.setRawHeight(raw + (minimum - MinY) * 256);
                    world.at(point) = cell;
                }
            }
        }
    }
    return true;
}

} // namespace wp
