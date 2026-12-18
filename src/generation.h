#pragma once

#include "terrain.h"

namespace wp {

// Paints a Biome Studio biome where a column matches: an elevation range in blocks, a slope range in blocks of rise
// per block of run, and whether it is under water. The first matching rule wins.
struct GenerationRule {
    QString biome;  // a built-in studio preset name, or the id of a studio biome already in the project
    std::optional<int> minHeight, maxHeight;
    std::optional<double> minSlope, maxSlope;
    std::optional<bool> underwater;
    bool operator==(const GenerationRule &) const = default;
};

struct GenerationRequest {
    QString name = "Generated World";
    Landscape landscape = Landscape::Hills;
    int width = 512, depth = 512;
    qint64 seed = 1;
    int seaLevel = 62;
    QVector<GenerationRule> rules;
};

// Turns a plain description ("a snowy mountain range with pine forests and a lake") into a landscape and rules.
// Unknown words are ignored; anything left unset keeps its default.
GenerationRequest generationFromDescription(const QString &description);

struct GenerationResult {
    QStringList biomeIds;
    QMap<QString, int> paintedColumns;  // per biome id
};

// Replaces the project with new terrain, then paints the rules' biomes as one undoable edit.
GenerationResult generateTerrain(Document &document, const GenerationRequest &request);

// Paints rules on the open dimension's existing terrain as one undoable edit.
GenerationResult paintBiomeRules(Document &document, const QVector<GenerationRule> &rules);

} // namespace wp
