#pragma once
#include <QDialog>
#include <QWidget>

#include "biome_studio.h"

class QLabel;
class QListWidget;
class QTableWidget;
class QLineEdit;
class QComboBox;
class QSlider;
class QSpinBox;
class QCheckBox;
class QTimer;
class QPushButton;
class QStackedWidget;

namespace wp {

// A custom object turned and tilted with the mouse: an isometric voxel render.
class ObjectPreview : public QWidget {
    Q_OBJECT
public:
    explicit ObjectPreview(QWidget *parent = nullptr);
    void setObject(const CustomObject *object);
    void setMirrored(bool mirrored);
    double yaw() const { return yaw_; }
    QSize sizeHint() const override { return {260, 220}; }
protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
private:
    const CustomObject *object_ = nullptr;
    double yaw_ = 0.6, pitch_ = 0.55, zoom_ = 1;
    bool mirrored_ = false;
    QPoint last_;
};

// One place to make custom biomes: ground blocks, cover, plants, trees, objects and the Minecraft biome, with a live
// preview, a preset library and .layer import and export.
class BiomeStudioDialog : public QDialog {
    Q_OBJECT
public:
    BiomeStudioDialog(Document &document, QWidget *parent = nullptr);
    // Open an object file into the current biome (also what dropping does).
    bool addObjectFiles(const QStringList &paths);
    void selectBiome(const QString &id);
    QString currentId() const { return currentId_; }
    // Save the biome on screen to the project.
    bool save();
protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
private:
    void buildUi();
    void refreshList();
    void load(const StudioBiome &biome, const QString &id);
    StudioBiome current() const;
    void schedulePreview();
    void updatePreview();
    void refreshObjects();
    void startFrom(const StudioBiome &preset);
    void exportPreset();
    void importPreset();
    QTableWidget *blockTable(const QString &name);
    void addBlockRow(QTableWidget *table, const QString &block, int weight);
    void addPlantRow(const QString &plant, int weight);

    Document &document_;
    QString currentId_;
    QListWidget *biomes_ = nullptr;
    QListWidget *presets_ = nullptr;
    QStackedWidget *pages_ = nullptr;
    QLineEdit *name_ = nullptr;
    QPushButton *color_ = nullptr;
    QRgb colorValue_ = 0xff5fa55a;
    QComboBox *minecraftBiome_ = nullptr;
    QTableWidget *ground_ = nullptr;
    QTableWidget *cover_ = nullptr;
    QSpinBox *coverThickness_ = nullptr;
    QSlider *coverDensity_ = nullptr;
    QTableWidget *plants_ = nullptr;
    QSlider *plantDensity_ = nullptr;
    std::array<QSlider *, 4> trees_{};
    QListWidget *objects_ = nullptr;
    QSlider *objectDensity_ = nullptr;
    QSpinBox *objectSpacing_ = nullptr;
    QSpinBox *objectFrequency_ = nullptr;
    QComboBox *objectPlacement_ = nullptr;
    QCheckBox *objectRotation_ = nullptr;
    QCheckBox *objectMirror_ = nullptr;
    ObjectPreview *objectPreview_ = nullptr;
    QLabel *preview_ = nullptr;
    QLabel *status_ = nullptr;
    QTimer *previewTimer_ = nullptr;
    QVector<CustomObject> objectList_;
    bool loading_ = false;
};

} // namespace wp
