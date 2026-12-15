#pragma once

#include "terrain.h"
#include <QDialog>
#include <QVector3D>

namespace wp {

class ReliefView : public QWidget {
    Q_OBJECT
public:
    explicit ReliefView(Document &document, QWidget *parent = nullptr);
    void resetCamera();
    void setVerticalScale(double scale);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    struct Sample { QVector3D position; QColor color; bool present; };
    void rebuild();

    Document &document_;
    QVector<Sample> samples_;
    QSize lattice_;
    QPointF lastPointer_;
    QPointF pan_;
    double yaw_ = 0.69;
    double pitch_ = 0.68;
    double zoom_ = 1;
    double vertical_ = 1;
    bool drag_ = false;
    bool orbit_ = true;
    bool stale_ = true;
};

class ReliefWindow : public QDialog {
public:
    explicit ReliefWindow(Document &document, QWidget *parent = nullptr);
};

} // namespace wp
