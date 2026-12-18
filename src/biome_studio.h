#pragma once
#include <QJsonObject>

#include "terrain.h"

namespace wp {

// The Biome Studio composes a "biome" from WorldPainter's own building blocks and saves it as a standard Combined
// Layer (palette "Biome Studio"), so Java WorldPainter reads and exports it unchanged:
//   - the ground: a custom terrain mix, used as the Combined Layer's terrain;
//   - an optional ground cover (a Ground Cover layer <id>.cover);
//   - plants with weights (a Plants layer <id>.plants), at a density;
//   - the built-in forest layers, each at a density;
//   - custom objects (a Custom Objects layer <id>.objects), at a density;
//   - the Minecraft biome.
struct StudioPlant {
    QString plant;
    int weight = 1;
    int growthFrom = 1;
    int growthTo = 1;
    bool operator==(const StudioPlant &) const = default;
};

struct StudioBiome {
    QString name;
    QString description;
    QRgb color = 0xff5fa55a;
    // The ground blocks with their weights; empty keeps the terrain that is already painted.
    CustomTerrain ground;
    // Ground cover: a material laid on top, thickness blocks thick. No rows: no cover.
    CustomTerrain cover;
    int coverThickness = 1;
    int coverDensity = 100;
    QVector<StudioPlant> plants;
    int plantDensity = 0;
    // Density of each built-in forest layer, 0 to 100 percent, in TreeLayers order.
    std::array<int, 4> trees{};
    QVector<CustomObject> objects;
    int objectDensity = 0;
    int objectSpacing = 20;
    // A WorldPainter (Java) biome id, -1 for none.
    int biome = -1;
    bool operator==(const StudioBiome &) const = default;
};

inline constexpr auto StudioPalette = "Biome Studio";

// Create or update the biome as one undoable edit. Returns the Combined Layer id.
QString applyStudioBiome(Document &document, StudioBiome biome, QString id = {});
void removeStudioBiome(Document &document, const QString &id);
// The studio biome stored under id, if id is a studio Combined Layer.
std::optional<StudioBiome> readStudioBiome(const World &world, const QString &id);
QStringList studioBiomeIds(const World &world);

QJsonObject studioBiomeToJson(const StudioBiome &biome);
// Objects are referenced by "file" (loaded from disk) in JSON; directory resolves relative paths.
StudioBiome studioBiomeFromJson(const QJsonObject &json, const QString &directory = {});

// Ready-made biomes to start from.
QList<StudioBiome> builtInStudioBiomes();

// A small rendered sample of the biome: a top-down patch with relief shading, size x size pixels.
QImage renderStudioPreview(const StudioBiome &biome, int size = 160, quint64 seed = 1);

// The ground material helper: a material from a block id such as "minecraft:grass_block".
TerrainMaterial studioMaterial(const QString &id);

} // namespace wp
