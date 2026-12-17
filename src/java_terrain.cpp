#include "java_project.h"
#include "java_serialization.h"
#include "perlin_noise.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>

namespace wp {
namespace {

using java::Object;
constexpr int TileSize = 128;
constexpr float LargeBlobs = 65.537f, SmallBlobs = 16.411f, TinyBlobs = 4.099f;

// Mirrors org.pepsoft.worldpainter.HeightMap: Java dispatches getHeight(int, int) and getHeight(float, float)
// separately, and some maps (Bicubic, Bitmap) answer them differently.
class HeightNode {
public:
    virtual ~HeightNode() = default;
    virtual double atInt(int x, int y) const { return atFloat(float(x), float(y)); }
    virtual double atFloat(float x, float y) const;
    virtual bool constant() const { return false; }
};
using HeightPtr = std::shared_ptr<const HeightNode>;

float javaFloatMod(float a, float b) {
    if (a < 0) { return a + float(std::ceil(double(-a / b))) * b; }
    if (a >= b) { return a - float(std::floor(double(a / b))) * b; }
    return a;
}
int javaIntMod(int a, int b) { return a < 0 ? (a % b + b) % b : a % b; }
// Java's Math.round(float).
int javaRound(float value) { return int(std::floor(double(value) + 0.5)); }
double HeightNode::atFloat(float x, float y) const { return atInt(javaRound(x), javaRound(y)); }

class ConstantNode final : public HeightNode {
public:
    explicit ConstantNode(double height) : height_(height) {}
    double atInt(int, int) const override { return height_; }
    double atFloat(float, float) const override { return height_; }
    bool constant() const override { return true; }
private:
    double height_;
};

class NoiseNode final : public HeightNode {
public:
    NoiseNode(qint64 seed, double height, double scale, int octaves) : noise_(seed), height_(height), scale_(scale), octaves_(octaves) {}
    double atInt(int x, int y) const override { return value(x, y); }
    double atFloat(float x, float y) const override { return value(x, y); }
private:
    double value(double x, double y) const {
        if (octaves_ == 1) { return (noise_.sample(x / LargeBlobs / scale_, y / LargeBlobs / scale_) + 0.5) * height_; }
        double noise = 0;
        for (int i = 0; i < octaves_; ++i) {
            noise += noise_.sample(x / LargeBlobs / scale_ * (1 << i), y / LargeBlobs / scale_ * (1 << i));
        }
        noise /= octaves_;
        return (noise + 0.5) * height_;
    }
    PerlinNoise noise_;
    double height_, scale_;
    int octaves_;
};

class NinePatchNode final : public HeightNode {
public:
    NinePatchNode(int innerX, int innerY, int border, int coast, double height)
        : innerX_(innerX), innerY_(innerY), border_(border), coast_(coast), height_(height), half_(height / 2),
          borderTotalX_(innerX + border), borderTotalY_(innerY + border), coastTotalX_(innerX + border + coast), coastTotalY_(innerY + border + coast) {}
    double atFloat(float x, float y) const override {
        x = std::fabs(x);
        y = std::fabs(y);
        const auto edge = [&](float distance) { return std::cos(double(distance / float(coast_)) * M_PI) * half_ + half_; };
        const auto corner = [&]() -> double {
            const float dx = x - innerX_, dy = y - innerY_;
            const float distance = float(std::sqrt(double(dx * dx + dy * dy)));
            if (distance < border_) { return height_; }
            if (distance - border_ < coast_) { return edge(distance - border_); }
            return 0;
        };
        if (x < innerX_) {
            if (y < borderTotalY_) { return height_; }
            if (y < coastTotalY_) { return edge(y - borderTotalY_); }
            return 0;
        }
        if (x < borderTotalX_) {
            if (y < innerY_) { return height_; }
            if (y < coastTotalY_) { return corner(); }
            return 0;
        }
        if (x < coastTotalX_) {
            if (y < innerY_) { return edge(x - borderTotalX_); }
            if (y < coastTotalY_) { return corner(); }
            return 0;
        }
        return 0;
    }
private:
    int innerX_, innerY_, border_, coast_;
    double height_, half_;
    int borderTotalX_, borderTotalY_, coastTotalX_, coastTotalY_;
};

class BandedNode final : public HeightNode {
public:
    BandedNode(int length1, double end1, int length2, double end2, bool smooth)
        : length1_(length1), length2_(length2), total_(length1 + length2), end1_(end1), end2_(end2),
          delta1_(end1 - end2), delta2_(end2 - end1), smooth_(smooth) {}
    double atFloat(float x, float) const override {
        const float d = javaFloatMod(x, float(total_));
        if (d < length1_) {
            return smooth_ ? end2_ + (0.5 - std::cos(d * M_PI / length1_) / 2) * delta1_ : end2_ + d / length1_ * delta1_;
        }
        return smooth_ ? end1_ + (0.5 - std::cos((d - length1_) * M_PI / length2_) / 2) * delta2_
                       : end1_ + (d - length1_) / length2_ * delta2_;
    }
private:
    int length1_, length2_, total_;
    double end1_, end2_, delta1_, delta2_;
    bool smooth_;
};

class MandelbrotNode final : public HeightNode {
public:
    double atFloat(float x0, float y0) const override {
        float x = 0, y = 0;
        int iteration = 0;
        while (x * x + y * y < 4 && iteration < 255) {
            const float next = x * x - y * y + x0;
            y = 2 * x * y + y0;
            x = next;
            ++iteration;
        }
        return iteration;
    }
};

// DelegatingHeightMap: when every child is constant, Java caches doGetHeight(0, 0).
class DelegatingNode : public HeightNode {
public:
    explicit DelegatingNode(std::vector<HeightPtr> children) : children_(std::move(children)) {}
    void finish() {
        constant_ = std::all_of(children_.cbegin(), children_.cend(), [](const HeightPtr &child) { return child->constant(); });
        if (constant_) { constantValue_ = doInt(0, 0); }
    }
    double atInt(int x, int y) const final { return constant_ ? constantValue_ : doInt(x, y); }
    double atFloat(float x, float y) const final { return constant_ ? constantValue_ : doFloat(x, y); }
    bool constant() const final { return constant_; }
protected:
    virtual double doInt(int x, int y) const { return doFloat(float(x), float(y)); }
    virtual double doFloat(float x, float y) const { return doInt(javaRound(x), javaRound(y)); }
    std::vector<HeightPtr> children_;
private:
    bool constant_ = false;
    double constantValue_ = 0;
};

class CombiningNode final : public DelegatingNode {
public:
    using Combine = double (*)(const HeightNode &, const HeightNode &, int, int, float, float, bool);
    CombiningNode(HeightPtr a, HeightPtr b, Combine combine) : DelegatingNode({std::move(a), std::move(b)}), combine_(combine) {}
protected:
    double doInt(int x, int y) const override { return combine_(*children_[0], *children_[1], x, y, 0, 0, true); }
    double doFloat(float x, float y) const override { return combine_(*children_[0], *children_[1], 0, 0, x, y, false); }
private:
    Combine combine_;
};

class DisplacementNode final : public DelegatingNode {
public:
    using DelegatingNode::DelegatingNode;
protected:
    double doFloat(float x, float y) const override {
        const double angle = children_[1]->atFloat(x, y), distance = children_[2]->atFloat(x, y);
        return children_[0]->atFloat(float(x + std::sin(angle) * distance), float(y + std::cos(angle) * distance));
    }
};

class ShelvingNode final : public DelegatingNode {
public:
    ShelvingNode(HeightPtr base, int height, int strength) : DelegatingNode({std::move(base)}), height_(height), strength_(strength) {}
protected:
    double doFloat(float x, float y) const override {
        const double value = children_[0]->atFloat(x, y);
        return value - std::sin(value * (M_PI * 2) / height_) * strength_;
    }
private:
    int height_, strength_;
};

class SlopeNode final : public DelegatingNode {
public:
    SlopeNode(HeightPtr base, float scaling) : DelegatingNode({std::move(base)}), scaling_(scaling) {}
protected:
    double doFloat(float x, float y) const override {
        const auto &b = *children_[0];
        const auto h = [&](float px, float py) { return b.atFloat(px, py); };
        const double root8 = std::sqrt(8.0), degrees = 180 / M_PI;
        if (scaling_ != 1.0f) {
            const double s = scaling_;
            return std::tan(std::max(std::max(std::fabs(h(x + 1, y) / s - h(x - 1, y) / s) / 2,
                                              std::fabs(h(x + 1, y + 1) / s - h(x - 1, y - 1) / s) / root8),
                                     std::max(std::fabs(h(x, y + 1) / s - h(x, y - 1) / s) / 2,
                                              std::fabs(h(x - 1, y + 1) / s - h(x + 1, y - 1) / s) / root8))) * degrees;
        }
        return std::tan(std::max(std::max(std::fabs(h(x + 1, y) / double(scaling_) - h(x - 1, y)) / 2,
                                          std::fabs(h(x + 1, y + 1) - h(x - 1, y - 1)) / root8),
                                 std::max(std::fabs(h(x, y + 1) - h(x, y - 1)) / 2,
                                          std::fabs(h(x - 1, y + 1) - h(x + 1, y - 1)) / root8))) * degrees;
    }
private:
    float scaling_;
};

class BicubicNode final : public DelegatingNode {
public:
    BicubicNode(HeightPtr base, int width, int height, std::optional<QRect> extent, bool repeat)
        : DelegatingNode({std::move(base)}), width_(width), height_(height), extent_(extent), repeat_(repeat) {}
protected:
    double doInt(int x, int y) const override {
        return repeat_ ? children_[0]->atInt(javaIntMod(x, width_), javaIntMod(y, height_)) : children_[0]->atInt(x, y);
    }
    double doFloat(float x, float y) const override {
        x -= float(x > 0 ? 1 : x < 0 ? -1 : 0) / 2;
        y -= float(y > 0 ? 1 : y < 0 ? -1 : 0) / 2;
        const int xf = int(std::floor(x)), yf = int(std::floor(y));
        const float dx = x - xf, dy = y - yf;
        const auto e = [&](int px, int py) { return ext(float(px), float(py)); };
        const double ul = e(xf, yf), ur = e(xf, yf + 1), ll = e(xf + 1, yf), lr = e(xf + 1, yf + 1);
        const double lo = std::min(std::min(ul, ur), std::min(ll, lr)), hi = std::max(std::max(ul, ur), std::max(ll, lr));
        const double v1 = cubic(e(xf - 1, yf - 1), e(xf - 1, yf), e(xf - 1, yf + 1), e(xf - 1, yf + 2), dy);
        const double v2 = cubic(e(xf, yf - 1), ul, ur, e(xf, yf + 2), dy);
        const double v3 = cubic(e(xf + 1, yf - 1), ll, lr, e(xf + 1, yf + 2), dy);
        const double v4 = cubic(e(xf + 2, yf - 1), e(xf + 2, yf), e(xf + 2, yf + 1), e(xf + 2, yf + 2), dy);
        return std::clamp(cubic(v1, v2, v3, v4, dx), lo, hi);
    }
private:
    static double cubic(double y0, double y1, double y2, double y3, float m) {
        return y1 + 0.5 * m * (y2 - y0 + m * (2.0 * y0 - 5.0 * y1 + 4.0 * y2 - y3 + m * (3.0 * (y1 - y2) + y3 - y0)));
    }
    double ext(float x, float y) const {
        const auto &c = *children_[0];
        if (repeat_) { return c.atFloat(javaFloatMod(x, float(width_)), javaFloatMod(y, float(height_))); }
        if (!extent_ || (x >= extent_->x() && y >= extent_->y() && x < extent_->x() + extent_->width() && y < extent_->y() + extent_->height())) {
            return c.atFloat(x, y);
        }
        const float w = width_ - 1.f, h = height_ - 1.f;
        if (x < 0) { return c.atFloat(0.f, y < 0 ? 0.f : y < height_ ? y : h); }
        if (x < width_) { return c.atFloat(x, y < 0 ? 0.f : h); }
        return c.atFloat(w, y < 0 ? 0.f : y < height_ ? y : h);
    }
    int width_, height_;
    std::optional<QRect> extent_;
    bool repeat_;
};

class TransformingNode final : public DelegatingNode {
public:
    TransformingNode(HeightPtr base, int offsetX, int offsetY, bool translateOnly, std::array<double, 6> m)
        : DelegatingNode({std::move(base)}), offsetX_(offsetX), offsetY_(offsetY), translateOnly_(translateOnly), m_(m) {}
protected:
    double doInt(int x, int y) const override {
        if (translateOnly_) { return children_[0]->atInt(x - offsetX_, y - offsetY_); }
        return transformed(float(x), float(y));
    }
    double doFloat(float x, float y) const override {
        if (translateOnly_) { return children_[0]->atFloat(x - offsetX_, y - offsetY_); }
        return transformed(x, y);
    }
private:
    double transformed(float x, float y) const {
        // AffineTransform.transform into a Point2D.Float: double arithmetic, stored as float.
        const double px = x, py = y;
        return children_[0]->atFloat(float(px * m_[0] + py * m_[2] + m_[4]), float(px * m_[1] + py * m_[3] + m_[5]));
    }
    int offsetX_, offsetY_;
    bool translateOnly_;
    std::array<double, 6> m_;  // m00, m10, m01, m11, m02, m12
};

double floatField(const Object &object, const char *name, double fallback = 0) {
    const auto *found = object.scalars.find(QString::fromLatin1(name)) != object.scalars.end() ? &object : nullptr;
    return found ? double(std::bit_cast<float>(quint32(object.number(QString::fromLatin1(name))))) : fallback;
}
double doubleField(const Object &object, const char *name) {
    return std::bit_cast<double>(quint64(object.number(QString::fromLatin1(name))));
}

HeightPtr readHeightNode(const Object *map, int depth = 0) {
    if (!map || !map->descriptor || depth >= 64 ||
        !map->descriptor->text.startsWith("org.pepsoft.worldpainter.heightMaps.")) { return {}; }
    const auto type = map->descriptor->text.section('.', -1);
    const auto finite = [](double value) { return std::isfinite(value); };
    if (type == "ConstantHeightMap") {
        const double height = map->number("version") == 0 ? floatField(*map, "height") : doubleField(*map, "dHeight");
        return finite(height) ? std::make_shared<ConstantNode>(height) : HeightPtr{};
    }
    if (type == "NoiseHeightMap") {
        const double height = map->number("version") == 0 ? floatField(*map, "height") : doubleField(*map, "dHeight");
        const double scale = doubleField(*map, "scale");
        const int octaves = map->number("octaves");
        const auto *perlin = map->get("perlinNoise");
        if (!perlin || !finite(height) || !finite(scale) || scale <= 0 || octaves < 1 || octaves > 10) { return {}; }
        return std::make_shared<NoiseNode>(perlin->number("seed"), height, scale, octaves);
    }
    if (type == "NinePatchHeightMap") {
        const double height = doubleField(*map, "height");
        if (!finite(height)) { return {}; }
        return std::make_shared<NinePatchNode>(map->number("innerSizeX"), map->number("innerSizeY"), map->number("borderSize"),
                                               map->number("coastSize"), height);
    }
    if (type == "BandedHeightMap") {
        const int a = map->number("segment1Length"), b = map->number("segment2Length");
        if (a <= 0 || b <= 0) { return {}; }
        return std::make_shared<BandedNode>(a, doubleField(*map, "segment1EndHeight"), b, doubleField(*map, "segment2EndHeight"), map->number("smooth"));
    }
    if (type == "MandelbrotHeightMap") { return std::make_shared<MandelbrotNode>(); }
    std::vector<HeightPtr> children;
    if (const auto *list = map->get("children")) {
        for (const auto *child : list->children) {
            auto node = readHeightNode(child, depth + 1);
            if (!node) { return {}; }
            children.push_back(std::move(node));
        }
    } else if (map->get("heightMap1") && map->get("heightMap2")) {
        // Projects from before DelegatingHeightMap: readResolve rebuilds the map from these fields.
        for (const char *field : {"heightMap1", "heightMap2"}) {
            auto node = readHeightNode(map->get(QString::fromLatin1(field)), depth + 1);
            if (!node) { return {}; }
            children.push_back(std::move(node));
        }
    } else {
        return {};
    }
    std::shared_ptr<DelegatingNode> node;
    using Combine = CombiningNode::Combine;
    const std::pair<QLatin1String, Combine> combining[]{
        {QLatin1String("SumHeightMap"), [](const HeightNode &a, const HeightNode &b, int x, int y, float fx, float fy, bool i) {
            return i ? a.atInt(x, y) + b.atInt(x, y) : a.atFloat(fx, fy) + b.atFloat(fx, fy); }},
        {QLatin1String("DifferenceHeightMap"), [](const HeightNode &a, const HeightNode &b, int x, int y, float fx, float fy, bool i) {
            return i ? a.atInt(x, y) - b.atInt(x, y) : a.atFloat(fx, fy) - b.atFloat(fx, fy); }},
        {QLatin1String("ProductHeightMap"), [](const HeightNode &a, const HeightNode &b, int x, int y, float fx, float fy, bool i) {
            const double first = i ? a.atInt(x, y) : a.atFloat(fx, fy);
            return first == 0.0 ? 0.0 : first * (i ? b.atInt(x, y) : b.atFloat(fx, fy)); }},
        {QLatin1String("MinimisingHeightMap"), [](const HeightNode &a, const HeightNode &b, int x, int y, float fx, float fy, bool i) {
            return i ? std::min(a.atInt(x, y), b.atInt(x, y)) : std::min(a.atFloat(fx, fy), b.atFloat(fx, fy)); }},
        {QLatin1String("MaximisingHeightMap"), [](const HeightNode &a, const HeightNode &b, int x, int y, float fx, float fy, bool i) {
            return i ? std::max(a.atInt(x, y), b.atInt(x, y)) : std::max(a.atFloat(fx, fy), b.atFloat(fx, fy)); }}
    };
    const auto op = std::find_if(std::begin(combining), std::end(combining), [&](const auto &entry) { return entry.first == type; });
    if (op != std::end(combining)) {
        if (children.size() != 2) { return {}; }
        node = std::make_shared<CombiningNode>(children[0], children[1], op->second);
    } else if (type == "DisplacementHeightMap" && children.size() == 3) {
        node = std::make_shared<DisplacementNode>(children);
    } else if (type == "ShelvingHeightMap" && children.size() == 1) {
        const int height = map->number("shelveHeight", 32);
        if (height == 0) { return {}; }
        node = std::make_shared<ShelvingNode>(children[0], height, map->number("shelveStrength", 8));
    } else if (type == "SlopeHeightMap" && children.size() == 1) {
        node = std::make_shared<SlopeNode>(children[0], float(floatField(*map, "verticalScaling", 1)));
    } else if (type == "BicubicHeightMap" && children.size() == 1) {
        std::optional<QRect> extent;
        if (const auto *rect = map->get("extent")) {
            extent = QRect(rect->number("x"), rect->number("y"), rect->number("width"), rect->number("height"));
        }
        const bool repeat = map->number("repeat");
        const int width = map->number("width"), height = map->number("height");
        if (repeat && (width <= 0 || height <= 0)) { return {}; }
        node = std::make_shared<BicubicNode>(children[0], width, height, extent, repeat);
    } else if (type == "TransformingHeightMap" && children.size() == 1) {
        const bool translateOnly = map->number("translateOnly");
        std::array<double, 6> m{1, 0, 0, 1, 0, 0};
        if (!translateOnly) {
            const auto *transform = map->get("transform");
            if (!transform) { return {}; }
            m = {doubleField(*transform, "m00"), doubleField(*transform, "m10"), doubleField(*transform, "m01"),
                 doubleField(*transform, "m11"), doubleField(*transform, "m02"), doubleField(*transform, "m12")};
        }
        node = std::make_shared<TransformingNode>(children[0], map->number("offsetX"), map->number("offsetY"), translateOnly, m);
    } else {
        return {};
    }
    node->finish();
    return node;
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

Terrain javaTerrainNamed(const Object *entry, const World &world) {
    if (!entry) { return Terrain::Count; }
    const auto material = std::find_if(std::begin(JavaTerrainNames), std::end(JavaTerrainNames), [&](const char *candidate) {
        return entry->text == QLatin1String(candidate);
    });
    auto terrain = material != std::end(JavaTerrainNames) ? builtinTerrain(int(material - std::begin(JavaTerrainNames))) : Terrain::Count;
    if (entry->text.startsWith("CUSTOM_")) {
        const int slot = entry->text.sliced(7).toInt() - 1;
        if (slot >= 0 && slot < CustomTerrainCount) {
            const auto candidate = Terrain(int(Terrain::CustomFirst) + slot);
            // WorldPainter's fancy factory paints its two slope terrains whether or not the slots are configured.
            terrain = candidate;
        }
    }
    return terrain;
}

// org.pepsoft.worldpainter.themes.impl.fancy.FancyTheme.apply.
TerrainTheme fancyTheme(const Object &theme, const World &world, std::shared_ptr<std::vector<QPoint>> snow) {
    const auto heightMap = readHeightNode(theme.get("heightMap"));
    const auto temperatureMap = readHeightNode(theme.get("temperatureMap"));
    const auto humidityMap = readHeightNode(theme.get("humidityMap"));
    const auto forestMap = readHeightNode(theme.get("forestMap"));
    const auto randomNoiseMap = readHeightNode(theme.get("randomNoiseMap"));
    const auto baseTerrain = javaTerrainNamed(theme.get("baseTerrain"), world);
    const auto dirtAndGravel = javaTerrainNamed(theme.get("terrainDirtAndGravel"), world);
    const auto stoneAndGravel = javaTerrainNamed(theme.get("terrainStoneAndGravel"), world);
    if (!heightMap || !temperatureMap || !humidityMap || !forestMap || !randomNoiseMap || baseTerrain == Terrain::Count ||
        dirtAndGravel == Terrain::Count || stoneAndGravel == Terrain::Count) { return {}; }
    const int waterHeight = theme.number("waterHeight"), desertMaxHeight = theme.number("desertMaxHeight");
    const bool hasSnow = theme.get("snowLayer") != nullptr;
    return [=](QPoint point, Cell &cell) {
        const int worldX = point.x(), worldY = point.y();
        const auto getHeight = [&](int x, int y) { return float(heightMap->atInt(x, y)); };
        double temperature = temperatureMap->atInt(worldX, worldY);
        const float height = cell.height;
        temperature = temperature - std::max(height - float(waterHeight), 0.0f) / 2 + randomNoiseMap->atInt(worldX, worldY);
        const double humidity = humidityMap->atInt(worldX, worldY) + randomNoiseMap->atInt(worldX, worldY);
        const float slopeNOSO = std::fabs(getHeight(worldX, worldY - 1) - getHeight(worldX, worldY + 1));
        const float slopeNWSE = std::fabs(getHeight(worldX + 1, worldY - 1) - getHeight(worldX - 1, worldY + 1));
        const float slopeEAWE = std::fabs(getHeight(worldX + 1, worldY) - getHeight(worldX - 1, worldY));
        const float slopeSENW = std::fabs(getHeight(worldX + 1, worldY + 1) - getHeight(worldX - 1, worldY - 1));
        const float slope = std::max(std::max(slopeNOSO, slopeNWSE), std::max(slopeEAWE, slopeSENW));
        const auto forest = [&] { return forestMap->atInt(worldX, worldY) > double(0.35f); };
        const auto setTrees = [&](Layer layer) { cell.forest[treeLayerIndex(layer)] = 8; };
        const auto isWaterNear = [&] {
            if (getHeight(worldX, worldY) < waterHeight) { return true; }
            for (int dx = -5; dx <= 5; ++dx) {
                for (int dy = -5; dy <= 5; ++dy) {
                    if (getHeight(worldX + dx, worldY + dy) < waterHeight) { return true; }
                }
            }
            return false;
        };
        if (slope > 2.0f) {
            cell.terrain = stoneAndGravel;
        } else {
            if (slope > 1.5f) {
                cell.terrain = dirtAndGravel;
            } else if (height < float(waterHeight - 4)) {
                cell.terrain = Terrain::Beach;
            } else if (height < float(waterHeight + 2) && isWaterNear()) {
                cell.terrain = Terrain::Beach;
                if (temperature > 20 && humidity > 55 && slope < 0.75f && height < float(desertMaxHeight) && forest()) { setTrees(Layer::Jungle); }
            } else if (temperature < -5) {
                cell.terrain = Terrain::BareGrass;
            } else if (humidity < 40) {
                cell.terrain = slope < 0.75f && height < float(desertMaxHeight) ? Terrain::Desert : Terrain::Sandstone;
            } else {
                cell.terrain = baseTerrain;
            }
            if (height > float(waterHeight - 4) && forest()) {
                if (temperature > 20) {
                    if (humidity > 55) { setTrees(height < float(waterHeight + 2) ? Layer::Swamp : Layer::Jungle); }
                    else if (humidity > 40) { setTrees(Layer::Deciduous); }
                } else if (temperature > 10) {
                    if (humidity > 50) { setTrees(Layer::Deciduous); }
                } else if (temperature > -20) {
                    if (humidity > 50) { setTrees(Layer::Pine); }
                }
            }
        }
        if (temperature < 0) {
            cell.layers |= quint8(Layer::Frost);
            if (temperature < -10 && humidity > 50 && height > float(waterHeight) && slope < 1.5f && hasSnow && snow) { snow->push_back(point); }
        }
    };
}

HeightPtr wrapTransforms(HeightPtr node, const World &world) {
    if (!node) { return node; }
    for (const auto &transform : world.factoryTransforms) {
        auto wrapped = std::make_shared<TransformingNode>(std::move(node), transform.offsetX, transform.offsetY, transform.translateOnly(),
                                                          transform.matrix());
        wrapped->finish();
        node = std::move(wrapped);
    }
    return node;
}

} // namespace

std::array<double, 6> HeightMapTransform::matrix() const {
    double m00 = 1, m10 = 0, m01 = 0, m11 = 1, m02 = 0, m12 = 0;
    if (translateOnly()) { return {m00, m10, m01, m11, double(-offsetX), double(-offsetY)}; }
    if (scaleX != 1.0f || scaleY != 1.0f) {
        const double sx = double(1 / scaleX), sy = double(1 / scaleY);
        m00 *= sx; m10 *= sx; m01 *= sy; m11 *= sy;
    }
    if (offsetX != 0 || offsetY != 0) {
        const double tx = -offsetX, ty = -offsetY;
        m02 = tx * m00 + ty * m01 + m02;
        m12 = tx * m10 + ty * m11 + m12;
    }
    if (rotation != 0) {
        // AffineTransform.rotate, including its exact quadrant cases.
        const double theta = -double(rotation);
        // HotSpot's Math.sin and Math.cos intrinsics, for the three rotations CoordinateTransform uses. They are not
        // always correctly rounded (sin(-3π/2) is exactly 1.0), and that decides AffineTransform's quadrant path.
        struct Known { quint32 rotation; quint64 sin, cos; };
        static constexpr Known known[]{
            {1070141403u, 0xBFEFFFFFFFFFFFF8ull, 0xBE6777A5CF72CECCull},  // HALF_PI
            {1078530011u, 0x3E7777A5CF72CEC6ull, 0xBFEFFFFFFFFFFFDEull},  // PI
            {1083624420u, 0x3FF0000000000000ull, 0x3E499BC5B961B1ADull}   // PI * 3 / 2
        };
        double sin = std::sin(theta), cos = std::cos(theta);
        for (const auto &entry : known) {
            if (std::bit_cast<quint32>(rotation) == entry.rotation) {
                sin = std::bit_cast<double>(entry.sin);
                cos = std::bit_cast<double>(entry.cos);
            }
        }
        if (sin == 1.0) {
            const double a = m00; m00 = m01; m01 = -a;
            const double b = m10; m10 = m11; m11 = -b;
        } else if (sin == -1.0) {
            const double a = m00; m00 = -m01; m01 = a;
            const double b = m10; m10 = -m11; m11 = b;
        } else {
            if (cos == -1.0) {
                m00 = -m00; m11 = -m11; m01 = -m01; m10 = -m10;
            } else if (cos != 1.0) {
                const double a = m00; m00 = cos * a + sin * m01; m01 = -sin * a + cos * m01;
                const double b = m10; m10 = cos * b + sin * m11; m11 = -sin * b + cos * m11;
            }
        }
    }
    return {m00, m10, m01, m11, m02, m12};
}

TerrainTheme javaFactoryTheme(const Object &factory, const World &world) {
    const auto *theme = factory.get("theme");
    if (theme && theme->is("org.pepsoft.worldpainter.themes.impl.fancy.FancyTheme")) { return fancyTheme(*theme, world, {}); }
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
    const auto heightMap = wrapTransforms(readHeightNode(factory.get("heightMap")), world);
    const auto heightAt = [&](int x, int y) { return heightMap->atInt(x, y); };
    const auto *themeObject = factory.get("theme");
    const bool fancy = themeObject && themeObject->is("org.pepsoft.worldpainter.themes.impl.fancy.FancyTheme");
    auto snow = std::make_shared<std::vector<QPoint>>();
    const auto applyTheme = fancy ? fancyTheme(*themeObject, world, snow) : javaFactoryTheme(factory, world);
    if (!heightMap || !applyTheme) { return false; }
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
                        Biome::Plains, .layers = lava ? quint8(Layer::Lava) : quint8(0)};
                    applyTheme(point, cell);
                    if (!world.bounds.contains(point) || retained.contains(point)) { continue; }
                    if (cell.terrain == Terrain::Count) { return false; }
                    cell.setRawHeight(raw + (minimum - MinY) * 256);
                    world.at(point) = cell;
                }
            }
        }
    }
    if (!snow->empty()) {
        // The fancy theme's Mountain Snow Ground Cover, which Java paints even though the dimension doesn't list it.
        const auto &definition = *themeObject->get("snowLayer");
        const auto id = javaCustomLayerId(definition);
        auto cover = world.groundCover.find(id);
        if (cover == world.groundCover.end()) {
            const auto settings = javaGroundCover(definition);
            if (!settings || id.isEmpty()) { return false; }
            cover = world.groundCover.insert(id, GroundCoverLayer{*settings});
        }
        if (cover->painted.isEmpty()) { cover->painted.resize(world.cells.size()); }
        for (const auto point : *snow) {
            if (world.bounds.contains(point) && !retained.contains(point)) { cover->painted.setBit(world.index(point)); }
        }
    }
    return true;
}

} // namespace wp
