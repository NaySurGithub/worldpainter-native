#include "canvas.h"
#include "custom_objects.h"

#include <QFocusEvent>
#include <QImageReader>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QTabletEvent>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace wp {
namespace {

QColor blend(QColor a, QColor b, float t) {
    return QColor::fromRgbF(std::lerp(a.redF(), b.redF(), t), std::lerp(a.greenF(), b.greenF(), t),
                            std::lerp(a.blueF(), b.blueF(), t));
}
QColor shade(QColor color, float light) {
    return QColor::fromRgbF(std::clamp(color.redF() * light, 0.0f, 1.0f),
                            std::clamp(color.greenF() * light, 0.0f, 1.0f),
                            std::clamp(color.blueF() * light, 0.0f, 1.0f));
}
QColor paintColumn(QColor base, QRgb color, float opacity, const QImage *pattern, int x, int z) {
    if (!pattern) { return blend(base, QColor::fromRgb(color), opacity); }
    const int u = (x % pattern->width() + pattern->width()) % pattern->width();
    const int v = (z % pattern->height() + pattern->height()) % pattern->height();
    const auto sample = pattern->pixelColor(u, v);
    return blend(base, sample, float(sample.alphaF()) * opacity);
}
QFont mapFont(int pixels, QFont::Weight weight = QFont::Normal) {
    QFont font(QStringLiteral("Menlo"));
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(pixels);
    font.setWeight(weight);
    return font;
}

} // namespace

Canvas::Canvas(Document &document, QWidget *parent) : QWidget(parent), document_(document) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(420, 400);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    brushTimer_.setInterval(100);
    connect(&brushTimer_, &QTimer::timeout, &document_, &Document::tickStroke);
    connect(&document_, &Document::reset, this, [this] {
        endSelectionCopy();
        endTextPlacement();
        raster_ = QImage(document_.world().bounds.size(), QImage::Format_RGB32);
        loadOverlays();
        loadLayerPatterns();
        rebuild(document_.world().bounds);
        fitWorld();
    });
    connect(&document_, &Document::changed, this, [this](QRect area) { rebuild(area.adjusted(-2, -2, 2, 2)); });
    connect(&document_, &Document::spawnChanged, this, [this] { update(); });
    connect(&document_, &Document::overlaysChanged, this, &Canvas::loadOverlays);
    connect(&document_, &Document::customLayersChanged, this, &Canvas::loadLayerPatterns);
    connect(&document_.history(), &QUndoStack::indexChanged, this, &Canvas::endSelectionCopy);
    connect(&document_.history(), &QUndoStack::indexChanged, this, &Canvas::endTextPlacement);
}

QPointF Canvas::toWorld(QPointF point) const { return (point - origin_) / zoom_ + document_.world().bounds.topLeft(); }
QPointF Canvas::toScreen(QPointF point) const { return origin_ + (point - document_.world().bounds.topLeft()) * zoom_; }
QRectF Canvas::mapRect() const { return QRectF(origin_, QSizeF(raster_.size()) * zoom_); }

void Canvas::fitWorld() {
    if (raster_.isNull()) { return; }
    fit_ = true;
    const double x = std::max(width() - 115, 1) / double(raster_.width());
    const double y = std::max(height() - 100, 1) / double(raster_.height());
    zoom_ = std::min({x, y, 20.0});
    origin_ = (QPointF(width(), height()) - QPointF(raster_.width(), raster_.height()) * zoom_) * 0.5;
    emit zoomChanged(zoom_);
    update();
}

void Canvas::zoomBy(double factor) { adjustZoom(factor, rect().center()); }
void Canvas::setGrid(bool visible) { grid_ = visible; update(); }
void Canvas::setViewDistance(bool visible) { viewDistance_ = visible; update(); }
void Canvas::setViewDistanceChunks(int chunks) { viewDistanceChunks_ = std::clamp(chunks, 2, 64); update(); }
void Canvas::setWalkingDistance(bool visible) { walkingDistance_ = visible; update(); }
void Canvas::setContours(bool visible) { contours_ = visible; rebuild(document_.world().bounds); }
void Canvas::setView(View view) { view_ = view; rebuild(document_.world().bounds); }
void Canvas::setLayersVisible(bool visible) { layersVisible_ = visible; rebuild(document_.world().bounds); }
void Canvas::setTool(Tool tool) { brush_.tool = tool; updateCursorShape(); update(); }

void Canvas::beginSelectionCopy(QSize extent, SelectionCopy options) {
    endTextPlacement();
    copyExtent_ = extent;
    copyOptions_ = options;
    setFocus(Qt::OtherFocusReason);
    updateCursorShape();
    update();
}

void Canvas::beginTextPlacement(QImage image, QPoint anchor, Brush paint, AnnotationSettings settings) {
    endSelectionCopy();
    textPlacement_ = TextPlacement{std::move(image), anchor, std::move(paint), std::move(settings)};
    setFocus(Qt::OtherFocusReason);
    updateCursorShape();
    update();
}

void Canvas::beginObjectPlacement(CustomObject object) {
    endSelectionCopy();
    endTextPlacement();
    objectPlacement_ = ObjectPlacement{std::move(object)};
    refreshPlacement();
    setFocus(Qt::OtherFocusReason);
    updateCursorShape();
}

void Canvas::endObjectPlacement() {
    if (!objectPlacement_) { return; }
    objectPlacement_.reset();
    emit objectPlacementFinished();
    updateCursorShape();
    update();
}

void Canvas::rotatePlacement() {
    if (!objectPlacement_) { return; }
    objectPlacement_->rotation = (objectPlacement_->rotation + 1) % 4;
    refreshPlacement();
}

void Canvas::mirrorPlacement() {
    if (!objectPlacement_) { return; }
    objectPlacement_->mirror = objectPlacement_->mirror ? 0 : 1;
    refreshPlacement();
}

void Canvas::raisePlacement(int blocks) {
    if (!objectPlacement_) { return; }
    objectPlacement_->heightOffset = std::clamp(objectPlacement_->heightOffset + blocks, -256, 256);
    refreshPlacement();
}

// The ghost: the colour of the highest block in each column of the object as it would be placed.
void Canvas::refreshPlacement() {
    auto &placement = *objectPlacement_;
    const auto placed = placeStamp(ObjectStamp{placement.object, {}, 0, placement.rotation, placement.mirror}, true);
    QImage image(placed.size.x, placed.size.y, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    for (int x = 0; x < placed.size.x; ++x) {
        for (int y = 0; y < placed.size.y; ++y) {
            for (int z = placed.size.z - 1; z >= 0; --z) {
                const auto value = placed.blockAt(x, y, z);
                if (value < 0) { continue; }
                const auto &material = placed.palette.value(value >= CustomObject::RandomBlock ? 0 : value);
                if (material.id == "minecraft:air") { continue; }
                image.setPixel(x, y, terrainMaterialInfo(material).color | 0xff000000);
                break;
            }
        }
    }
    placement.footprint = std::move(image);
    placement.offset = QPoint(placed.offset().x, placed.offset().y);
    static const char *turns[]{"0", "90", "180", "270"};
    emit objectPlacementChanged(QStringLiteral("%1  ·  turned %2°%3  ·  height %4%5\nR turn · M mirror · wheel height · Esc stop")
        .arg(placement.object.name, QString::fromLatin1(turns[placement.rotation]), placement.mirror ? ", mirrored" : "",
             placement.heightOffset >= 0 ? "+" : "", QString::number(placement.heightOffset)));
    update();
}

void Canvas::endTextPlacement() {
    if (!textPlacement_) { return; }
    textPlacement_.reset();
    emit textPlacementFinished();
    updateCursorShape();
    update();
}

void Canvas::endSelectionCopy() {
    if (copyExtent_.isEmpty()) { return; }
    copyExtent_ = {};
    emit selectionCopyFinished();
    update();
}

void Canvas::loadLayerPatterns() {
    groundCoverPatterns_.clear();
    pocketPatterns_.clear();
    const auto &world = document_.world();
    for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
        if (it->settings.pattern.isEmpty()) { continue; }
        auto pattern = QImage::fromData(it->settings.pattern);
        if (!pattern.isNull()) { groundCoverPatterns_.insert(it.key(), std::move(pattern)); }
    }
    for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
        if (it->pattern.isEmpty()) { continue; }
        auto pattern = QImage::fromData(it->pattern);
        if (!pattern.isNull()) { pocketPatterns_.insert(it.key(), std::move(pattern)); }
    }
}

void Canvas::rebuild(QRect area) {
    if (raster_.isNull()) { return; }
    const auto &world = document_.world();
    area = area.intersected(world.bounds);
    struct CoverPaint { const GroundCoverLayer *layer; const QImage *pattern; };
    std::vector<CoverPaint> covers;
    struct PocketPaint { const UndergroundPockets *layer; const QImage *pattern; };
    std::vector<PocketPaint> pockets;
    std::vector<const CombinedLayer *> combined;
    std::vector<const PlantLayer *> plants;
    std::vector<const TunnelLayer *> tunnels;
    std::vector<const CustomObjectLayer *> objects;
    if (layersVisible_ && view_ != View::Elevation && view_ != View::Biomes) {
        for (auto it = world.groundCover.cbegin(); it != world.groundCover.cend(); ++it) {
            if (it->settings.hidden || it->painted.isEmpty()) { continue; }
            const auto pattern = groundCoverPatterns_.constFind(it.key());
            covers.push_back({&it.value(), pattern == groundCoverPatterns_.cend() ? nullptr : &pattern.value()});
        }
        std::stable_sort(covers.begin(), covers.end(), [](const auto &a, const auto &b) {
            return groundCoverOrder(a.layer->settings, b.layer->settings);
        });
        for (auto it = world.undergroundPockets.cbegin(); it != world.undergroundPockets.cend(); ++it) {
            if (it->hidden || it->painted.isEmpty()) { continue; }
            const auto pattern = pocketPatterns_.constFind(it.key());
            pockets.push_back({&it.value(), pattern == pocketPatterns_.cend() ? nullptr : &pattern.value()});
        }
        for (const auto &layer : world.plantLayers) {
            if (!layer.hidden && !layer.painted.isEmpty()) { plants.push_back(&layer); }
        }
        for (const auto &layer : world.tunnelLayers) {
            if (!layer.hidden && !layer.painted.isEmpty()) { tunnels.push_back(&layer); }
        }
        for (const auto &layer : world.objectLayers) {
            if (!layer.hidden && !layer.painted.isEmpty()) { objects.push_back(&layer); }
        }
        for (const auto &layer : world.combinedLayers) {
            if (!layer.hidden && !layer.tiles.isEmpty()) { combined.push_back(&layer); }
        }
    }
    const auto surface = [&](int x, int z, float fallback) {
        return world.contains({x, z}) ? world.at({x, z}).height : fallback;
    };
    for (int z = area.top(); z <= area.bottom(); ++z) {
        auto *pixels = reinterpret_cast<QRgb *>(raster_.scanLine(z - world.bounds.top()));
        for (int x = area.left(); x <= area.right(); ++x) {
            const auto &cell = world.at({x, z});
            QColor pixel;
            if (!cell.present || (layersVisible_ && hasLayer(cell, Layer::Void))) {
                pixel = ((x >> 3) ^ (z >> 3)) & 1 ? QColor("#20282c") : QColor("#1a2125");
            } else if (view_ == View::Elevation) {
                const float level = (cell.height - MinY) / float(MaxY - MinY);
                pixel = blend(QColor("#183444"), QColor("#f4d0a0"), level);
            } else if (view_ == View::Biomes) {
                pixel = color(cell.biome);
            } else if (cell.water > std::lround(cell.height)) {
                const auto depth = std::clamp((cell.water - cell.height) / 58.0f, 0.0f, 1.0f);
                if (layersVisible_ && hasLayer(cell, Layer::Lava)) {
                    pixel = blend(QColor("#fda55e"), QColor("#9b3b22"), depth);
                } else if (layersVisible_ && hasLayer(cell, Layer::Frost)) {
                    pixel = blend(QColor("#afd8d8"), QColor("#4d869b"), depth);
                } else {
                    pixel = blend(QColor("#569d9d"), QColor("#1f4558"), depth);
                }
                const float wave = std::sin(x * 0.20f + std::cos(z * 0.065f) * 2.0f + z * 0.31f);
                pixel = shade(pixel, 1 + wave * 0.025f);
            } else {
                pixel = world.terrainColor(cell.terrain);
                if (layersVisible_) {
                    for (int i = 0; i < int(TreeLayers.size()); ++i) {
                        if (cell.forest[i]) { pixel = blend(pixel, color(TreeLayers[i]), 0.2f + cell.forest[i] / 40.0f); }
                    }
                    if (hasLayer(cell, Layer::Snow)) { pixel = blend(pixel, color(Layer::Snow), 0.92f); }
                    if (hasLayer(cell, Layer::Frost)) { pixel = blend(pixel, color(Layer::Frost), 0.55f); }
                    if (hasLayer(cell, Layer::Sand)) { pixel = blend(pixel, color(Layer::Sand), 0.9f); }
                    if (hasLayer(cell, Layer::Resources)) { pixel = blend(pixel, color(Layer::Resources), cell.resourceLevel / 24.0f); }
                    if (hasLayer(cell, Layer::Caverns)) { pixel = blend(pixel, color(Layer::Caverns), cell.cavernLevel / 24.0f); }
                    if (hasLayer(cell, Layer::Chasms)) { pixel = blend(pixel, color(Layer::Chasms), cell.chasmLevel / 24.0f); }
                    if (hasLayer(cell, Layer::Caves)) { pixel = blend(pixel, color(Layer::Caves), cell.caveLevel / 24.0f); }
                }
                const float east = surface(x + 1, z, cell.height), west = surface(x - 1, z, cell.height);
                const float south = surface(x, z + 1, cell.height), north = surface(x, z - 1, cell.height);
                const float dx = (east - west) * 0.33f, dz = (south - north) * 0.33f;
                const float sun = (0.66f + 0.47f * dx + 0.56f * dz) / std::sqrt(1 + dx * dx + dz * dz);
                const float grain = (locationHash(x, z, world.seed) & 255) / 255.0f - 0.5f;
                pixel = shade(pixel, std::clamp(0.65f + sun * 0.35f + grain * 0.10f, 0.38f, 1.4f));
                if (contours_) {
                    const float band = std::floor(cell.height / 12);
                    if (std::floor(east / 12) != band || std::floor(south / 12) != band) {
                        pixel = shade(pixel, 0.80f);
                    }
                }
            }
            if (cell.present && !hasLayer(cell, Layer::Void)) {
                for (const auto &[layer, pattern] : pockets) {
                    const auto amount = world.pocketIntensity(*layer, {x, z});
                    if (amount > 0) { pixel = paintColumn(pixel, layer->color, amount / 15.0f * layer->opacity, pattern, x, z); }
                }
                for (const auto *layer : objects) {
                    const auto amount = world.objectIntensity(*layer, {x, z});
                    if (amount > 0) { pixel = paintColumn(pixel, layer->color, amount / 15.0f * layer->opacity, nullptr, x, z); }
                }
                for (const auto &[layer, pattern] : covers) {
                    if (world.hasGroundCover(*layer, {x, z})) {
                        pixel = paintColumn(pixel, layer->settings.color, layer->settings.opacity, pattern, x, z);
                    }
                }
                for (const auto *layer : plants) {
                    if (layer->painted.testBit(world.index({x, z}))) {
                        pixel = paintColumn(pixel, layer->color, layer->opacity, nullptr, x, z);
                    }
                }
                for (const auto *layer : tunnels) {
                    if (layer->painted.testBit(world.index({x, z}))) {
                        pixel = paintColumn(pixel, layer->color, layer->opacity * 0.6f, nullptr, x, z);
                    }
                }
                for (const auto *layer : combined) {
                    if (const auto amount = layer->intensityAt({x, z})) {
                        pixel = paintColumn(pixel, layer->color, amount / 15.f * layer->opacity, nullptr, x, z);
                    }
                }
            }
            if (layersVisible_ && cell.present && cell.readOnly && ((x + z) & 7) < 3) {
                pixel = blend(pixel, color(Layer::ReadOnly), 0.6f);
            }
            if (layersVisible_ && cell.present && cell.populate && ((x - z) & 7) < 2) {
                pixel = blend(pixel, color(Layer::Populate), 0.5f);
            }
            if (layersVisible_ && cell.present && cell.annotation) { pixel = annotationColor(cell.annotation); }
            if (cell.present && cell.selected) {
                const auto selected = [&](QPoint neighbor) { return world.contains(neighbor) && world.at(neighbor).selected; };
                const bool edge = !selected({x - 1, z}) || !selected({x + 1, z}) || !selected({x, z - 1}) || !selected({x, z + 1});
                pixel = blend(pixel, QColor("#68e2dd"), edge ? 0.8f : 0.36f);
            }
            pixels[x - world.bounds.left()] = pixel.rgb();
        }
    }
    update();
}

void Canvas::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#14191c"));
    painter.setPen(QColor("#262e32"));
    for (int z = 12; z < height(); z += 22) {
        for (int x = 12; x < width(); x += 22) { painter.drawPoint(x, z); }
    }
    if (raster_.isNull()) { return; }
    painter.setPen(QPen(QColor("#334347"), 1));
    const auto map = mapRect();
    painter.drawRect(map.adjusted(-1, -1, 1, 1));
    painter.setRenderHint(QPainter::SmoothPixmapTransform, zoom_ < 1.5);
    painter.drawImage(map, raster_);
    drawOverlays(painter);
    if (grid_) { drawGrid(painter); }

    painter.setRenderHint(QPainter::Antialiasing);
    const QPointF spawn = toScreen(QPointF(document_.world().spawn) + QPointF(0.5, 0.5));
    if (document_.activeDimension() == Overworld && rect().contains(spawn.toPoint())) {
        QPolygonF pin{spawn + QPointF(0, -7), spawn + QPointF(7, 0), spawn + QPointF(0, 7), spawn + QPointF(-7, 0)};
        painter.setBrush(QColor("#f3cc89"));
        painter.setPen(QPen(QColor("#242b2a"), 2));
        painter.drawPolygon(pin);
        painter.setPen(QColor("#f8e3b9"));
        painter.setFont(mapFont(10, QFont::DemiBold));
        painter.drawText(spawn + QPointF(12, 4), "SPAWN");
    }
    drawCursor(painter);
    drawNavigator(painter);
}

void Canvas::loadOverlays() {
    QHash<QString, OverlayImage> images;
    const auto &world = document_.world();
    if (world.showOverlays) {
        for (const auto &overlay : world.overlays) {
            if (!overlay.visible || images.contains(overlay.path)) { continue; }
            if (const auto current = overlays_.constFind(overlay.path); current != overlays_.cend()) {
                images.insert(overlay.path, current.value());
                continue;
            }
            QImageReader reader(overlay.path);
            const auto pixels = reader.size();
            if (pixels.isEmpty()) { continue; }
            if (pixels.width() > 4096 || pixels.height() > 4096) { reader.setScaledSize(pixels.scaled(4096, 4096, Qt::KeepAspectRatio)); }
            auto image = reader.read();
            if (!image.isNull()) { images.insert(overlay.path, {pixels, std::move(image)}); }
        }
    }
    overlays_ = std::move(images);
    update();
}

void Canvas::drawOverlays(QPainter &painter) {
    // Objects placed by hand show as outlined footprints.
    const auto &stamps = document_.world().stamps;
    if (!stamps.isEmpty() && stamps.size() <= 2000) {
        painter.save();
        painter.setBrush(QColor(236, 211, 159, 40));
        painter.setPen(QPen(QColor(236, 211, 159, 200), 1));
        for (const auto &stamp : stamps) {
            const auto footprint = stampFootprint(stamp);
            painter.drawRect(QRectF(toScreen(footprint.topLeft()), QSizeF(footprint.size()) * zoom_));
        }
        painter.restore();
    }
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (const auto &overlay : document_.world().overlays) {
        if (!overlay.visible) { continue; }
        const auto image = overlays_.constFind(overlay.path);
        if (image == overlays_.cend()) { continue; }
        const auto origin = toScreen(overlay.origin);
        const auto dimensions = QSizeF(std::round(image->pixels.width() * double(overlay.scale)),
                                       std::round(image->pixels.height() * double(overlay.scale)));
        const QRectF target(origin, dimensions * zoom_);
        if (!target.intersects(rect())) { continue; }
        painter.setOpacity(overlay.opacity);
        painter.drawImage(target, image->image);
    }
    painter.restore();
}

void Canvas::drawGrid(QPainter &painter) {
    painter.save();
    painter.setClipRect(mapRect());
    const int spacing = zoom_ >= 2.2 ? 16 : 128;
    const auto visible = QRectF(toWorld(QPointF(0, 0)), toWorld(QPointF(width(), height())))
        .intersected(QRectF(document_.world().bounds));
    painter.setFont(mapFont(10));
    for (double x = std::ceil(visible.left() / spacing) * spacing; x <= visible.right(); x += spacing) {
        const auto sx = toScreen({x, 0}).x();
        painter.setPen(QColor(241, 238, 203, int(x) % 128 == 0 ? 120 : 50));
        painter.drawLine(QPointF(sx, 0), QPointF(sx, height()));
        if (int(x) % 128 == 0) { painter.drawText(QPointF(sx + 3, std::max(14.0, mapRect().top() + 14)), QString::number(x)); }
    }
    for (double z = std::ceil(visible.top() / spacing) * spacing; z <= visible.bottom(); z += spacing) {
        const auto sy = toScreen({0, z}).y();
        painter.setPen(QColor(241, 238, 203, int(z) % 128 == 0 ? 120 : 50));
        painter.drawLine(QPointF(0, sy), QPointF(width(), sy));
        if (int(z) % 128 == 0) { painter.drawText(QPointF(std::max(4.0, mapRect().left() + 4), sy + 11), QString::number(z)); }
    }
    painter.restore();
}

QRectF Canvas::navigatorRect() const {
    const auto size = raster_.size().scaled(QSize(134, 108), Qt::KeepAspectRatio);
    return QRectF(width() - size.width() - 21, height() - size.height() - 21, size.width(), size.height());
}

void Canvas::drawNavigator(QPainter &painter) {
    const auto mini = navigatorRect();
    painter.setPen(QColor("#475357"));
    painter.setBrush(QColor("#191f22"));
    painter.drawRoundedRect(mini.adjusted(-6, -23, 6, 6), 7, 7);
    painter.setPen(QColor("#c7cecb"));
    painter.setFont(mapFont(10, QFont::DemiBold));
    painter.drawText(mini.adjusted(0, -19, 0, 0), Qt::AlignTop | Qt::AlignLeft, "OVERVIEW");
    painter.drawText(mini.adjusted(0, -19, 0, 0), Qt::AlignTop | Qt::AlignRight, "N ↑");
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(mini, raster_);
    const auto map = mapRect();
    const auto visible = QRectF(rect()).intersected(map);
    const QRectF frame(mini.left() + (visible.left() - map.left()) / map.width() * mini.width(),
                       mini.top() + (visible.top() - map.top()) / map.height() * mini.height(),
                       visible.width() / map.width() * mini.width(), visible.height() / map.height() * mini.height());
    if (visible.isValid()) {
        painter.setPen(QPen(QColor("#f3cc89"), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(frame.adjusted(0.5, 0.5, -0.5, -0.5));
    }
}

void Canvas::drawCursor(QPainter &painter) {
    const bool mayExpand = !copyExtent_.isEmpty() && copyOptions_.createNewTiles;
    if (!cursorInside_ || (!mapRect().contains(pointer_) && !mayExpand) || panning_ || navigating_ || spaceHeld_ ||
        navigatorRect().contains(pointer_)) { return; }
    const auto world = toWorld(pointer_);
    if (objectPlacement_) {
        const QPointF column(std::floor(world.x()), std::floor(world.y()));
        const QRectF target(toScreen(column + objectPlacement_->offset), QSizeF(objectPlacement_->footprint.size()) * zoom_);
        painter.save();
        painter.setClipRect(mapRect(), Qt::IntersectClip);
        painter.setOpacity(0.8);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.drawImage(target, objectPlacement_->footprint);
        painter.setOpacity(1);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor("#ecd39f"), 1.5, Qt::DashLine));
        painter.drawRect(target);
        painter.setPen(QPen(QColor("#ecd39f"), 2));
        painter.drawEllipse(toScreen(column + QPointF(0.5, 0.5)), 3, 3);
        painter.restore();
        return;
    }
    if (textPlacement_) {
        const auto corner = toScreen(QPointF(std::floor(world.x()), std::floor(world.y())) - textPlacement_->anchor);
        painter.save();
        painter.setClipRect(mapRect(), Qt::IntersectClip);
        painter.setOpacity(0.75);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.drawImage(QRectF(corner, QSizeF(textPlacement_->image.size()) * zoom_), textPlacement_->image);
        painter.restore();
        return;
    }
    if (!copyExtent_.isEmpty()) {
        const auto corner = toScreen({std::floor(world.x()), std::floor(world.y())});
        const QRectF target(corner, QSizeF(copyExtent_) * zoom_);
        painter.setBrush(QColor(104, 226, 221, 36));
        painter.setPen(QPen(QColor("#68e2dd"), 1.5, Qt::DashLine));
        painter.drawRect(target);
        return;
    }
    if (viewDistance_ || walkingDistance_) {
        painter.save();
        painter.setBrush(Qt::NoBrush);
        const auto circle = [&](int blocks, Qt::PenStyle style, const QString &label) {
            const double radius = blocks * zoom_;
            painter.setPen(QPen(QColor(19, 25, 30, 200), 3, style));
            painter.drawEllipse(pointer_, radius, radius);
            painter.setPen(QPen(QColor("#9fd3ff"), 1, style));
            painter.drawEllipse(pointer_, radius, radius);
            if (!label.isEmpty()) { painter.drawText(pointer_ + QPointF(-radius + 3, 0), label); }
        };
        if (viewDistance_) { circle(viewDistanceChunks_ * 16, Qt::DashLine, {}); }
        if (walkingDistance_) {
            circle(5120, Qt::DashDotLine, QStringLiteral("day + night"));
            circle(3328, Qt::DashDotLine, QStringLiteral("1 day"));
            circle(1280, Qt::DashDotLine, QStringLiteral("5 min."));
        }
        painter.restore();
    }
    if (brush_.tool == Tool::Pan) { return; }
    if (!document_.world().contains(world.toPoint())) { return; }
    const bool fill = brush_.fillMode != FillMode::Brush &&
                      (brush_.tool == Tool::Paint || brush_.tool == Tool::Biome || brush_.tool == Tool::Layer);
    const double radius = brush_.tool == Tool::Pick || brush_.tool == Tool::Spawn || fill ? 7 : brush_.radius * zoom_;
    painter.setPen(QPen(QColor(19, 25, 30, 200), 3));
    painter.setBrush(Qt::NoBrush);
    const QRectF outline(pointer_ - QPointF(radius, radius), QSizeF(radius * 2, radius * 2));
    auto ring = [&] {
        if (isSquareBrush(brush_.shape)) { painter.drawRect(outline); }
        else { painter.drawEllipse(outline); }
    };
    ring();
    painter.setPen(QPen(QColor("#f6d697"), 1));
    ring();
    painter.drawLine(pointer_ - QPointF(4, 0), pointer_ + QPointF(4, 0));
    painter.drawLine(pointer_ - QPointF(0, 4), pointer_ + QPointF(0, 4));
}

void Canvas::resizeEvent(QResizeEvent *event) {
    if (fit_) { fitWorld(); }
    else { origin_ += QPointF(event->size().width() - event->oldSize().width(),
                             event->size().height() - event->oldSize().height()) * 0.5; }
}

void Canvas::updatePointer(QPointF point) {
    pointer_ = point;
    cursorInside_ = true;
    const auto world = toWorld(point);
    const QPoint cell(int(std::floor(world.x())), int(std::floor(world.y())));
    if (document_.world().contains(cell)) { emit cursorMoved(cell); }
    else { emit cursorLeft(); }
    update();
}

void Canvas::updateCursorShape() {
    if (panning_) { setCursor(Qt::ClosedHandCursor); }
    else if (spaceHeld_ || (brush_.tool == Tool::Pan && copyExtent_.isEmpty() && !textPlacement_)) { setCursor(Qt::OpenHandCursor); }
    else { setCursor(Qt::CrossCursor); }
}

void Canvas::repositionFromNavigator(QPointF point) {
    const auto mini = navigatorRect();
    const double x = std::clamp((point.x() - mini.left()) / mini.width(), 0.0, 1.0);
    const double z = std::clamp((point.y() - mini.top()) / mini.height(), 0.0, 1.0);
    origin_ = rect().center() - QPointF(x * raster_.width(), z * raster_.height()) * zoom_;
    fit_ = false;
    update();
}

void Canvas::mousePressEvent(QMouseEvent *event) {
    setFocus(Qt::MouseFocusReason);
    updatePointer(event->position());
    if (event->button() == Qt::LeftButton && navigatorRect().contains(event->position())) {
        navigating_ = true;
        repositionFromNavigator(event->position());
        return;
    }
    if (event->button() == Qt::MiddleButton || spaceHeld_ || (brush_.tool == Tool::Pan && copyExtent_.isEmpty() && !textPlacement_ && !objectPlacement_)) {
        panning_ = true;
        fit_ = false;
        dragStart_ = event->position();
        updateCursorShape();
        return;
    }
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton) { return; }
    const auto position = toWorld(event->position());
    const QPoint column(int(std::floor(position.x())), int(std::floor(position.y())));
    if (objectPlacement_) {
        if (event->button() == Qt::RightButton) { endObjectPlacement(); }
        else if (document_.world().contains(column)) {
            const auto &placement = *objectPlacement_;
            try { document_.stampObject(placement.object, column, placement.rotation, placement.mirror, placement.heightOffset); }
            catch (const std::exception &error) { emit placementError(QString::fromUtf8(error.what())); }
        }
        return;
    }
    if (textPlacement_) {
        if (event->button() == Qt::RightButton) { endTextPlacement(); }
        else if (mapRect().contains(event->position())) {
            auto text = std::move(*textPlacement_);
            endTextPlacement();
            document_.paintText(column - text.anchor, text.image, text.paint, std::move(text.settings));
        }
        return;
    }
    if (!copyExtent_.isEmpty()) {
        if (event->button() == Qt::RightButton || mapRect().contains(event->position()) || copyOptions_.createNewTiles) {
            if (event->button() == Qt::LeftButton) {
                try { document_.copySelection(column, copyOptions_); }
                catch (const std::exception &error) { emit placementError(QString::fromUtf8(error.what())); return; }
            }
            endSelectionCopy();
        }
        return;
    }
    if (!document_.world().contains(column)) { return; }
    if (brush_.tool == Tool::Pick) {
        emit sampled(document_.world().at(column));
    } else {
        try {
            document_.beginStroke(brush_, position - QPointF(0.5, 0.5), event->button() == Qt::RightButton);
        } catch (const std::exception &error) {
            document_.endStroke();
            emit placementError(QString::fromUtf8(error.what()));
            return;
        }
        painting_ = true;
        if (usesTimedBrush(brush_.tool)) { brushTimer_.start(); }
    }
}

void Canvas::mouseMoveEvent(QMouseEvent *event) {
    if (panning_) {
        origin_ += event->position() - dragStart_;
        dragStart_ = event->position();
    } else if (navigating_) {
        repositionFromNavigator(event->position());
    } else if (painting_) {
        document_.moveStroke(toWorld(event->position()) - QPointF(0.5, 0.5));
    }
    updatePointer(event->position());
}

void Canvas::mouseReleaseEvent(QMouseEvent *event) {
    brushTimer_.stop();
    if (painting_) { document_.endStroke(); }
    painting_ = panning_ = navigating_ = false;
    updateCursorShape();
    updatePointer(event->position());
}

void Canvas::adjustZoom(double factor, QPointF anchor) {
    if (raster_.isNull()) { return; }
    const auto point = toWorld(anchor);
    zoom_ = std::clamp(zoom_ * factor, 0.025, 38.0);
    origin_ = anchor - (point - document_.world().bounds.topLeft()) * zoom_;
    fit_ = false;
    emit zoomChanged(zoom_);
    update();
}

void Canvas::wheelEvent(QWheelEvent *event) {
    const auto ticks = event->angleDelta().y();
    if (objectPlacement_ && !(event->modifiers() & Qt::ControlModifier)) {
        raisePlacement(ticks > 0 ? 1 : -1);
    } else if (event->modifiers() & Qt::ShiftModifier) {
        brush_.radius = std::clamp(brush_.radius + (ticks > 0 ? 2 : -2), 1, 256);
    } else {
        adjustZoom(std::pow(1.20, ticks / 120.0), event->position());
    }
    updatePointer(event->position());
    event->accept();
}

void Canvas::tabletEvent(QTabletEvent *event) {
    if (!usesTimedBrush(brush_.tool) || !copyExtent_.isEmpty() || textPlacement_ || objectPlacement_) { event->ignore(); return; }
    event->accept();
    const auto location = toWorld(event->position()) - QPointF(0.5, 0.5);
    updatePointer(event->position());
    if (event->type() == QEvent::TabletPress) {
        setFocus(Qt::MouseFocusReason);
        if (!document_.world().contains(location.toPoint())) { return; }
        painting_ = true;
        document_.beginStroke(brush_, location, event->pointerType() == QPointingDevice::PointerType::Eraser ||
            event->buttons().testFlag(Qt::RightButton), event->pressure());
        brushTimer_.start();
    } else if (event->type() == QEvent::TabletMove && painting_) {
        document_.moveStroke(location, event->pressure());
    } else if (event->type() == QEvent::TabletRelease) {
        brushTimer_.stop();
        document_.endStroke();
        painting_ = false;
    }
}

void Canvas::leaveEvent(QEvent *) { cursorInside_ = false; emit cursorLeft(); update(); }

// While an object is being placed, R, M, Escape and Page Up/Down steer it instead of switching tools.
bool Canvas::event(QEvent *event) {
    if (event->type() == QEvent::ShortcutOverride && objectPlacement_) {
        const auto key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_R || key == Qt::Key_M || key == Qt::Key_Escape || key == Qt::Key_PageUp || key == Qt::Key_PageDown) {
            event->accept();
            return true;
        }
    }
    return QWidget::event(event);
}

void Canvas::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape && !copyExtent_.isEmpty()) { endSelectionCopy(); return; }
    if (event->key() == Qt::Key_Escape && textPlacement_) { endTextPlacement(); return; }
    if (objectPlacement_) {
        if (event->key() == Qt::Key_Escape) { endObjectPlacement(); return; }
        if (event->key() == Qt::Key_R) { rotatePlacement(); return; }
        if (event->key() == Qt::Key_M) { mirrorPlacement(); return; }
        if (event->key() == Qt::Key_PageUp) { raisePlacement(1); return; }
        if (event->key() == Qt::Key_PageDown) { raisePlacement(-1); return; }
    }
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        spaceHeld_ = true;
        updateCursorShape();
        update();
        return;
    }
    QWidget::keyPressEvent(event);
}
void Canvas::keyReleaseEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        spaceHeld_ = false;
        updateCursorShape();
        update();
        return;
    }
    QWidget::keyReleaseEvent(event);
}
void Canvas::focusOutEvent(QFocusEvent *event) {
    brushTimer_.stop();
    document_.endStroke();
    spaceHeld_ = painting_ = panning_ = navigating_ = false;
    updateCursorShape();
    QWidget::focusOutEvent(event);
}

} // namespace wp
