#pragma once

#include "terrain.h"
#include <QHash>
#include <QTimer>
#include <QWidget>

namespace wp {

class Canvas : public QWidget {
    Q_OBJECT
public:
    enum class View { Relief, Elevation, Biomes };
    explicit Canvas(Document &document, QWidget *parent = nullptr);
    Brush &brush() { return brush_; }
    void fitWorld();
    void zoomBy(double factor);
    void setGrid(bool visible);
    // WorldPainter's view distance (render distance in chunks) and walking distance circles around the pointer.
    void setViewDistance(bool visible);
    void setViewDistanceChunks(int chunks);
    void setWalkingDistance(bool visible);
    void setContours(bool visible);
    void setView(View view);
    void setLayersVisible(bool visible);
    void setTool(Tool tool);
    void beginSelectionCopy(QSize extent, SelectionCopy options);
    void endSelectionCopy();
    void beginTextPlacement(QImage image, QPoint anchor, Brush paint, AnnotationSettings settings);
    void endTextPlacement();
    // Places an object by mouse: a ghost of its footprint follows the pointer; R turns it, M mirrors it, the wheel
    // raises or lowers it, a click places it (repeatable) and Escape or a secondary click stops.
    void beginObjectPlacement(CustomObject object);
    void endObjectPlacement();
    bool placingObject() const { return objectPlacement_.has_value(); }
    void rotatePlacement();
    void mirrorPlacement();
    void raisePlacement(int blocks);

signals:
    void cursorMoved(QPoint point);
    void cursorLeft();
    void zoomChanged(double scale);
    void sampled(Cell cell);
    void selectionCopyFinished();
    void textPlacementFinished();
    void objectPlacementFinished();
    void objectPlacementChanged(QString status);
    void placementError(QString message);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void tabletEvent(QTabletEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    QPointF toWorld(QPointF point) const;
    QPointF toScreen(QPointF point) const;
    QRectF mapRect() const;
    QRectF navigatorRect() const;
    void drawNavigator(QPainter &painter);
    void drawGrid(QPainter &painter);
    void drawOverlays(QPainter &painter);
    void loadOverlays();
    void drawCursor(QPainter &painter);
    void repositionFromNavigator(QPointF point);
    void adjustZoom(double factor, QPointF anchor);
    void rebuild(QRect area);
    void loadLayerPatterns();
    void updatePointer(QPointF point);
    void updateCursorShape();

    Document &document_;
    Brush brush_;
    View view_ = View::Relief;
    QImage raster_;
    struct TextPlacement {
        QImage image;
        QPoint anchor;
        Brush paint;
        AnnotationSettings settings;
    };
    std::optional<TextPlacement> textPlacement_;
    struct ObjectPlacement {
        CustomObject object;
        int rotation = 0, mirror = 0, heightOffset = 0;
        QImage footprint;
        QPoint offset;
    };
    std::optional<ObjectPlacement> objectPlacement_;
    void refreshPlacement();
    struct OverlayImage { QSize pixels; QImage image; };
    QHash<QString, OverlayImage> overlays_;
    QHash<QString, QImage> groundCoverPatterns_;
    QHash<QString, QImage> pocketPatterns_;
    QTimer brushTimer_;
    QPointF origin_;
    QPointF pointer_;
    QPointF dragStart_;
    QSize copyExtent_;
    SelectionCopy copyOptions_;
    double zoom_ = 1;
    bool fit_ = true;
    bool cursorInside_ = false;
    bool spaceHeld_ = false;
    bool panning_ = false;
    bool navigating_ = false;
    bool painting_ = false;
    bool grid_ = false;
    bool viewDistance_ = false;
    int viewDistanceChunks_ = 12;
    bool walkingDistance_ = false;
    bool contours_ = true;
    bool layersVisible_ = true;
};

} // namespace wp
