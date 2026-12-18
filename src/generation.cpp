#include "generation.h"

#include "biome_studio.h"

#include <QRegularExpression>
#include <cmath>

namespace wp {
namespace {

bool mentions(const QString &text, std::initializer_list<const char *> words) {
    return std::any_of(words.begin(), words.end(), [&](const char *word) {
        return QRegularExpression(QStringLiteral("\\b%1").arg(QLatin1String(word)), QRegularExpression::CaseInsensitiveOption).match(text).hasMatch();
    });
}

// The id of a studio biome for a rule: an existing studio biome by id or name, else a built-in preset added now.
QString studioBiomeFor(Document &document, const QString &name, QMap<QString, QString> &added) {
    if (added.contains(name.toLower())) { return added.value(name.toLower()); }
    const auto &world = document.world();
    for (const auto &id : studioBiomeIds(world)) {
        const auto biome = readStudioBiome(world, id);
        if (id == name || (biome && biome->name.compare(name, Qt::CaseInsensitive) == 0)) { return id; }
    }
    for (const auto &preset : builtInStudioBiomes()) {
        if (preset.name.compare(name, Qt::CaseInsensitive) == 0) {
            const auto id = applyStudioBiome(document, preset);
            added.insert(name.toLower(), id);
            return id;
        }
    }
    QStringList names;
    for (const auto &preset : builtInStudioBiomes()) { names.append(preset.name); }
    throw std::invalid_argument(QStringLiteral("Unknown biome \"%1\". Use a studio biome id or one of: %2.").arg(name, names.join(", ")).toStdString());
}

double slopeAt(const World &world, QPoint point) {
    const double height = world.at(point).height;
    double slope = 0;
    for (const QPoint step : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) {
        const auto next = point + step;
        if (world.contains(next)) { slope = std::max(slope, std::abs(world.at(next).height - height)); }
    }
    return slope;
}

} // namespace

GenerationRequest generationFromDescription(const QString &description) {
    GenerationRequest request;
    const auto &text = description;
    if (mentions(text, {"island", "archipelago", "ocean", "sea", "atoll", "coast"})) { request.landscape = Landscape::Archipelago; }
    else if (mentions(text, {"mountain", "alp", "peak", "range", "canyon", "cliff"})) { request.landscape = Landscape::Mountains; }
    else if (mentions(text, {"flat", "plain", "prairie", "steppe"})) { request.landscape = Landscape::Flat; }
    if (mentions(text, {"huge", "large", "big", "vast"})) { request.width = request.depth = 1024; }
    else if (mentions(text, {"small", "tiny"})) { request.width = request.depth = 256; }
    static const QRegularExpression size(R"((\d{2,4})\s*[x×]\s*(\d{2,4}))");
    if (const auto match = size.match(text); match.hasMatch()) {
        request.width = std::clamp(match.captured(1).toInt(), 64, 4096);
        request.depth = std::clamp(match.captured(2).toInt(), 64, 4096);
    }
    static const QRegularExpression seed(R"(\bseed\s*(-?\d+))", QRegularExpression::CaseInsensitiveOption);
    if (const auto match = seed.match(text); match.hasMatch()) { request.seed = match.captured(1).toLongLong(); }
    else { request.seed = qint64(qHash(text.simplified().toLower())) | 1; }
    const int sea = request.seaLevel;
    auto &rules = request.rules;
    const bool snow = mentions(text, {"snow", "ice", "frozen", "winter", "glacier"});
    if (snow) { rules.append({"Snowy mountain", sea + 40, {}, {}, {}, false}); }
    if (mentions(text, {"beach", "coast", "shore", "sand"}) || request.landscape == Landscape::Archipelago) {
        rules.append({"Beach", sea - 3, sea + 2, {}, 1.5, {}});
    }
    if (mentions(text, {"mesa", "badlands", "canyon"})) { rules.append({"Mesa", sea + 3, {}, {}, {}, false}); }
    if (mentions(text, {"desert", "dune", "arid"})) { rules.append({"Desert", sea + 1, {}, {}, {}, false}); }
    if (mentions(text, {"jungle", "tropical", "rainforest"})) { rules.append({"Jungle", sea + 1, sea + 45, {}, 2.5, false}); }
    if (mentions(text, {"swamp", "marsh", "bog", "wetland"})) { rules.append({"Swamp", sea - 2, sea + 6, {}, 1.5, {}}); }
    if (mentions(text, {"mushroom"})) { rules.append({"Mushroom island", sea + 1, {}, {}, {}, false}); }
    const bool pines = mentions(text, {"pine", "taiga", "conifer", "spruce"});
    if (pines) { rules.append({"Pine taiga", sea + 3, sea + 55, {}, 2.5, false}); }
    // "pine forests" means taiga; plain forests are deciduous.
    if (!pines && mentions(text, {"forest", "wood", "trees"})) { rules.append({"Forest", sea + 3, sea + 40, {}, 2, false}); }
    if (mentions(text, {"meadow", "flower", "field", "grassland"})) { rules.append({"Flower meadow", sea + 2, sea + 35, {}, 1.5, false}); }
    if (rules.isEmpty()) {
        rules = {{"Beach", sea - 3, sea + 2, {}, 1.5, {}}, {"Snowy mountain", sea + 55, {}, {}, {}, false},
                 {"Forest", sea + 3, sea + 40, {}, 2, false}, {"Flower meadow", sea + 2, {}, {}, {}, false}};
    } else if (snow && request.landscape == Landscape::Hills) {
        request.landscape = Landscape::Mountains;
    }
    // "named Frostpeak with ..." or "named \"Frost Peak\"": a quoted name, or the words up to with/and/in/on or punctuation.
    static const QRegularExpression named(R"re(\bnamed\s+(?:"([^"]{1,60})"|([^\s",.]+(?:\s+(?!with\b|and\b|in\b|on\b|of\b)[^\s",.]+)*)))re",
                                          QRegularExpression::CaseInsensitiveOption);
    if (const auto match = named.match(text); match.hasMatch()) {
        request.name = (match.captured(1).isEmpty() ? match.captured(2) : match.captured(1)).trimmed().left(60);
    }
    return request;
}

GenerationResult paintBiomeRules(Document &document, const QVector<GenerationRule> &rules) {
    GenerationResult result;
    QMap<QString, QString> added;
    QVector<QString> ids;
    for (const auto &rule : rules) {
        ids.append(studioBiomeFor(document, rule.biome, added));
        if (!result.biomeIds.contains(ids.last())) { result.biomeIds.append(ids.last()); }
    }
    auto next = document.world();
    const auto &bounds = next.bounds;
    for (int z = bounds.top(); z <= bounds.bottom(); ++z) {
        for (int x = bounds.left(); x <= bounds.right(); ++x) {
            const QPoint point(x, z);
            const auto &cell = next.at(point);
            if (!cell.present) { continue; }
            const int height = int(std::floor(double(cell.height) + 0.5));
            const bool wet = cell.water > height;
            const double slope = slopeAt(next, point);
            for (qsizetype i = 0; i < rules.size(); ++i) {
                const auto &rule = rules[i];
                if ((rule.minHeight && height < *rule.minHeight) || (rule.maxHeight && height > *rule.maxHeight) ||
                    (rule.minSlope && slope < *rule.minSlope) || (rule.maxSlope && slope > *rule.maxSlope) ||
                    (rule.underwater && *rule.underwater != wet)) { continue; }
                next.combinedLayers[ids[i]].setIntensityAt(point, 15);
                ++result.paintedColumns[ids[i]];
                break;
            }
        }
    }
    document.replaceWorld(std::move(next), "Paint biomes by rule");
    return result;
}

GenerationResult generateTerrain(Document &document, const GenerationRequest &request) {
    if (request.width < 64 || request.depth < 64 || request.width > 4096 || request.depth > 4096) {
        throw std::invalid_argument("The map must be 64 to 4096 blocks on each side.");
    }
    const QRect bounds(-(request.width / 2 / 128) * 128, -(request.depth / 2 / 128) * 128, request.width, request.depth);
    document.replace(generate(request.name, bounds, request.seed, request.seaLevel, request.landscape));
    return request.rules.isEmpty() ? GenerationResult{} : paintBiomeRules(document, request.rules);
}

} // namespace wp
