#pragma once

#include "canvas.h"
#include <QMainWindow>
#include <functional>
#include <optional>

class QAction;
class QButtonGroup;
class QCloseEvent;
class QComboBox;
class QDockWidget;
class QDragEnterEvent;
class QDropEvent;
class QLabel;
class QSlider;
class QStackedWidget;
class QToolButton;
class QTimer;

namespace wp {

class McpWindow;
class ReliefWindow;

class Editor final : public QMainWindow {
    Q_OBJECT
public:
    explicit Editor(QWidget *parent = nullptr);
    ~Editor() override;
    bool open(const QString &path);

protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct Result {
        Result() = default;
        Result(World world, QString message, bool explain = false);
        Result(Project project, QString message, bool explain);
        Result(std::nullopt_t, QString message, bool explain);
        std::optional<Project> project;
        QString message;
        bool explain = false;
    };
    using Task = std::function<Result(const std::function<bool(int)> &)>;

    void buildWorkspace();
    void buildMenus();
    QWidget *buildHeader();
    QWidget *buildTools();
    QWidget *buildInspector();
    QWidget *buildFooter();
    void selectTool(Tool tool);
    void adopt(World world, QString path = {});
    void adopt(Project project, QString path = {});
    void updateDocumentLabels();
    void updateDimensionChoices();
    void newDimension();
    bool confirmDiscard();
    bool save(bool choosePath = false);
    void saveLegacy();
    void chooseOpen();
    void newWorld();
    void importHeight();
    void importMinecraft();
    void exportMinecraft();
    void exportOverworldTiles();
    void exportMinecraftArea(std::optional<QRect> selectedTiles);
    void mergeMinecraft();
    void exportHeight();
    void resizeWorld();
    void editDimensionEdges();
    void editUndergroundBiome();
    void editCavePatches();
    void manageCustomTerrain();
    void manageGroundCover();
    void managePlants();
    void manageTunnelLayers();
    void manageObjectLayers();
    void manageUndergroundPockets();
    void manageCombinedLayers();
    void openBiomeStudio();
    void manageTreeLayers();
    void editDimensionExportSettings();
    void manageAnnotationLayers();
    void transformDimension(bool rotate);
    void placeText();
public:
    bool placeObject(QString path = {});
    // Writes unsaved work to the recovery copy; returns whether it wrote one.
    bool autosaveNow();
    // Offers (or with ask false, performs) recovery of a copy left by a crash; returns whether it recovered one.
    bool offerRecovery(bool ask = true);
    void showWelcome();
    void showShortcuts();
private:
    bool importLayerPresets(QStringList paths = {});
    enum class PresetKind { GroundCover, UndergroundPockets, Combined, Plants, Objects, Tunnel };
    void exportLayerPreset(const QString &id, PresetKind kind);
    void editTerrainLayers();
    bool importTerrainPresets(QStringList paths = {}, std::optional<Terrain> replace = std::nullopt);
    void importTerrainFromProject();
    void chooseProjectTerrain(const QMap<Terrain, CustomTerrain> &definitions);
    void exportTerrainPreset(Terrain slot);
    void selectTerrainMaterial(Terrain terrain);
    void openMcp();
    void openRelief();
    void manageOverlays();
    void manageBrushFilters();
    void copySelection();
    void runTask(QString title, Task task, bool cancellable = true, std::function<void()> completed = {});
    void showError(const QString &text);

    Document document_;
    Canvas *canvas_;
    QButtonGroup *tools_ = nullptr;
    QComboBox *materials_ = nullptr;
    QComboBox *layers_ = nullptr;
    QComboBox *annotationColors_ = nullptr;
    QComboBox *dimensions_ = nullptr;
    QList<DimensionKey> dimensionKeys_;
    QStackedWidget *paintPages_ = nullptr;
    QComboBox *paintMode_ = nullptr;
    QLabel *worldName_ = nullptr;
    QLabel *worldSize_ = nullptr;
    QLabel *toolLabel_ = nullptr;
    QLabel *toolHint_ = nullptr;
    QLabel *position_ = nullptr;
    QLabel *zoom_ = nullptr;
    QString projectPath_;
    QString terrainPresetDirectory_;
    QString layerPresetDirectory_;
    QAction *legacySave_ = nullptr;
    McpWindow *mcp_ = nullptr;
    ReliefWindow *relief_ = nullptr;
    QDockWidget *history_ = nullptr;
    QTimer *autosave_ = nullptr;
    bool busy_ = false;
};

} // namespace wp
