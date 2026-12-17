#include "relief_view.h"

#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QLabel>
#include <QLinearGradient>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QSlider>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>

namespace wp {
namespace {

QColor shade(QColor color, double light) {
    return QColor::fromRgbF(std::clamp(color.redF() * light, 0.0, 1.0),
                            std::clamp(color.greenF() * light, 0.0, 1.0),
                            std::clamp(color.blueF() * light, 0.0, 1.0));
}

QColor interpolate(QColor low, QColor high, double strength) {
    return QColor::fromRgbF(std::lerp(low.redF(), high.redF(), strength), std::lerp(low.greenF(), high.greenF(), strength),
                            std::lerp(low.blueF(), high.blueF(), strength));
}

QColor surfaceColor(const World &world, const Cell &cell) {
    if (cell.water > std::round(cell.height)) {
        const auto depth = std::clamp((cell.water - double(cell.height)) / 65.0, 0.0, 1.0);
        if (hasLayer(cell, Layer::Lava)) { return interpolate(QColor("#e8994f"), QColor("#a34222"), depth); }
        if (hasLayer(cell, Layer::Frost)) { return interpolate(QColor("#bfded7"), QColor("#4a7c8e"), depth); }
        return interpolate(QColor("#53999b"), QColor("#234d62"), depth);
    }
    auto surface = world.terrainColor(cell.terrain);
    if (hasLayer(cell, Layer::Snow)) { return color(Layer::Snow); }
    if (hasLayer(cell, Layer::Frost)) { return interpolate(surface, color(Layer::Frost), 0.55); }
    if (hasLayer(cell, Layer::Sand)) { return color(Layer::Sand); }
    for (int i = 0; i < int(TreeLayers.size()); ++i) {
        if (cell.forest[i]) { return interpolate(surface, color(TreeLayers[i]), 0.55); }
    }
    return surface;
}

} // namespace

ReliefView::ReliefView(Document &document, QWidget *parent) : QWidget(parent), document_(document) {
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::OpenHandCursor);
    setMinimumSize(520, 390);
    const auto invalidate = [this] { stale_ = true; update(); };
    connect(&document_, &Document::changed, this, invalidate);
    connect(&document_, &Document::reset, this, invalidate);
    connect(&document_, &Document::spawnChanged, this, [this] { update(); });
}

void ReliefView::resetCamera() {
    yaw_ = 0.69;
    pitch_ = 0.68;
    zoom_ = 1;
    pan_ = {};
    update();
}

void ReliefView::setVerticalScale(double scale) {
    vertical_ = scale;
    update();
}

void ReliefView::rebuild() {
    stale_ = false;
    const auto &world = document_.world();
    const auto &bounds = world.bounds;
    if (!bounds.isValid()) { samples_.clear(); return; }
    const int stride = std::max(1, (std::max(bounds.width(), bounds.height()) + 109) / 110);
    lattice_ = {(bounds.width() - 2) / stride + 2, (bounds.height() - 2) / stride + 2};
    samples_.resize(lattice_.width() * lattice_.height());
    const QPointF center = QRectF(bounds).center();
    for (int z = 0; z < lattice_.height(); ++z) {
        const int worldZ = std::min(bounds.top() + z * stride, bounds.bottom());
        for (int x = 0; x < lattice_.width(); ++x) {
            const int worldX = std::min(bounds.left() + x * stride, bounds.right());
            const auto &cell = world.at({worldX, worldZ});
            const float altitude = std::max(cell.height, float(cell.water));
            samples_[z * lattice_.width() + x] = {QVector3D(worldX - center.x(), altitude - world.seaLevel, worldZ - center.y()),
                 surfaceColor(world, cell), cell.present && !hasLayer(cell, Layer::Void)};
        }
    }
}

void ReliefView::paintEvent(QPaintEvent *) {
    if (stale_) { rebuild(); }
    QPainter painter(this);
    QLinearGradient backdrop(rect().topLeft(), rect().bottomRight());
    backdrop.setColorAt(0, QColor("#1e2c32"));
    backdrop.setColorAt(1, QColor("#121a20"));
    painter.fillRect(rect(), backdrop);
    if (samples_.isEmpty()) { return; }

    const auto &world = document_.world();
    const auto extent = std::hypot(world.bounds.width(), world.bounds.height());
    const double scale = std::min(width() / extent, height() / (extent * 0.77)) * 0.86 * zoom_;
    const QPointF origin = QPointF(width() * 0.5, height() * 0.52) + pan_;
    const double sy = std::sin(yaw_), cy = std::cos(yaw_);
    const double sp = std::sin(pitch_), cp = std::cos(pitch_);
    struct Projected { QPointF xy; double depth; };
    const auto project = [&](QVector3D position) {
        const double side = position.x() * cy - position.z() * sy;
        const double forward = position.x() * sy + position.z() * cy;
        const double rise = position.y() * vertical_;
        return Projected{origin + QPointF(side * scale, (forward * sp - rise * cp) * scale), forward * cp + rise * sp};
    };
    QVector<Projected> projected;
    projected.reserve(samples_.size());
    for (const auto &sample : samples_) { projected.push_back(project(sample.position)); }
    struct Face { std::array<QPointF, 4> corners; QColor color; double depth; };
    std::vector<Face> faces;
    faces.reserve(samples_.size());
    const QVector3D sun(-0.45f, 0.82f, -0.37f);
    auto meshFace = [&](int a, int b, int c, int d) {
        if (!samples_[a].present || !samples_[b].present || !samples_[c].present || !samples_[d].present) { return; }
        auto along = samples_[b].position - samples_[a].position;
        auto down = samples_[d].position - samples_[a].position;
        along.setY(along.y() * vertical_);
        down.setY(down.y() * vertical_);
        const auto normal = QVector3D::normal(down, along);
        const auto light = std::clamp(0.56 + 0.58 * QVector3D::dotProduct(normal, sun), 0.38, 1.16);
        const auto &pa = projected[a], &pb = projected[b], &pc = projected[c], &pd = projected[d];
        faces.push_back({{pa.xy, pb.xy, pc.xy, pd.xy}, shade(samples_[a].color, light),
                         (pa.depth + pb.depth + pc.depth + pd.depth) * 0.25});
    };
    auto edgeFace = [&](int a, int b) {
        if (!samples_[a].present || !samples_[b].present) { return; }
        const auto &pa = projected[a], &pb = projected[b];
        auto first = samples_[a].position, second = samples_[b].position;
        first.setY(std::min(first.y(), -22.0f) - 13);
        second.setY(std::min(second.y(), -22.0f) - 13);
        const auto lowA = project(first), lowB = project(second);
        faces.push_back({{pa.xy, pb.xy, lowB.xy, lowA.xy}, shade(samples_[a].color, 0.46),
                         (pa.depth + pb.depth + lowB.depth + lowA.depth) * 0.25});
    };
    const int columns = lattice_.width(), rows = lattice_.height();
    for (int z = 0; z < rows - 1; ++z) {
        for (int x = 0; x < columns - 1; ++x) {
            const int a = z * columns + x;
            meshFace(a, a + 1, a + columns + 1, a + columns);
            if (z == 0) { edgeFace(a, a + 1); }
            if (z == rows - 2) { edgeFace(a + columns, a + columns + 1); }
            if (x == 0) { edgeFace(a, a + columns); }
            if (x == columns - 2) { edgeFace(a + 1, a + columns + 1); }
        }
    }
    std::stable_sort(faces.begin(), faces.end(), [](const Face &a, const Face &b) { return a.depth < b.depth; });
    for (const auto &face : faces) {
        painter.setBrush(face.color);
        painter.setPen(QPen(face.color, 0));
        painter.drawPolygon(face.corners.data(), face.corners.size());
    }
    if (document_.activeDimension() == Overworld && world.contains(world.spawn)) {
        const QPointF center = QRectF(world.bounds).center();
        const auto &cell = world.at(world.spawn);
        const auto marker = project(QVector3D(world.spawn.x() - center.x(),
            std::max(cell.height, float(cell.water)) + 6 - world.seaLevel, world.spawn.y() - center.y())).xy;
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor("#252824"), 2));
        painter.setBrush(QColor("#e9c98d"));
        painter.drawEllipse(marker, 5, 5);
        painter.setPen(QColor("#f4dfb6"));
        painter.drawText(marker + QPointF(9, -5), "Spawn");
    }
}

void ReliefView::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton && event->button() != Qt::RightButton) { return; }
    lastPointer_ = event->position();
    orbit_ = event->button() == Qt::LeftButton && !(event->modifiers() & Qt::ShiftModifier);
    drag_ = true;
    setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void ReliefView::mouseMoveEvent(QMouseEvent *event) {
    if (!drag_) { return; }
    const auto delta = event->position() - lastPointer_;
    lastPointer_ = event->position();
    if (orbit_) {
        yaw_ += delta.x() * 0.011;
        pitch_ = std::clamp(pitch_ + delta.y() * 0.009, 0.15, 1.52);
    } else { pan_ += delta; }
    update();
}

void ReliefView::mouseReleaseEvent(QMouseEvent *) {
    drag_ = false;
    setCursor(Qt::OpenHandCursor);
}

void ReliefView::wheelEvent(QWheelEvent *event) {
    zoom_ = std::clamp(zoom_ * std::pow(1.17, event->angleDelta().y() / 120.0), 0.2, 12.0);
    update();
    event->accept();
}

ReliefWindow::ReliefWindow(Document &document, QWidget *parent) : QDialog(parent) {
    setWindowTitle("3D terrain preview");
    resize(850, 680);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *view = new ReliefView(document, this);
    layout->addWidget(view, 1);
    auto *controls = new QFrame;
    controls->setObjectName("Footer");
    auto *footer = new QHBoxLayout(controls);
    footer->setContentsMargins(14, 8, 14, 8);
    auto *tip = new QLabel("Drag to orbit   ·   Shift + drag to pan   ·   Scroll to zoom");
    tip->setObjectName("Muted");
    footer->addWidget(tip);
    footer->addStretch();
    auto *vertical = new QSlider(Qt::Horizontal);
    vertical->setRange(25, 300);
    vertical->setValue(100);
    vertical->setMaximumWidth(105);
    footer->addWidget(new QLabel("Relief"));
    footer->addWidget(vertical);
    auto *reset = new QPushButton("Reset");
    footer->addWidget(reset);
    auto *capture = new QPushButton("Save image…");
    footer->addWidget(capture);
    layout->addWidget(controls);
    connect(vertical, &QSlider::valueChanged, view, [view](int value) { view->setVerticalScale(value * 0.01); });
    connect(reset, &QPushButton::clicked, view, [view, vertical] { view->resetCamera(); vertical->setValue(100); });
    connect(capture, &QPushButton::clicked, this, [this, view] {
        QFileDialog dialog(this, "Save 3D terrain image");
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setNameFilter("PNG image (*.png)");
        dialog.setDefaultSuffix("png");
        if (dialog.exec() != QDialog::Accepted) { return; }
        QSaveFile file(dialog.selectedFiles().first());
        QImageWriter writer(&file, "png");
        if (!file.open(QIODevice::WriteOnly) || !writer.write(view->grab().toImage()) || !file.commit()) {
            QMessageBox::warning(this, "Save 3D terrain image", "Could not write the terrain preview.");
        }
    });
}

} // namespace wp
