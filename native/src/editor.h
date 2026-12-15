#pragma once

#include "canvas.h"
#include <QMainWindow>
#include <functional>
#include <optional>

class QAction;
class QButtonGroup;
class QCloseEvent;
class QComboBox;
class QLabel;
class QSlider;
class QStackedWidget;
class QToolButton;

namespace wp {

class McpWindow;
class ReliefWindow;

class Editor final : public QMainWindow {
    Q_OBJECT
public:
    explicit Editor(QWidget *parent = nullptr);
    bool open(const QString &path);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    struct Result {
        std::optional<World> world;
        QString message;
        bool explain = false;
        QByteArray legacySource;
    };
    using Task = std::function<Result(const std::function<bool(int)> &)>;

    void buildWorkspace();
    void buildMenus();
    QWidget *buildHeader();
    QWidget *buildTools();
    QWidget *buildInspector();
    QWidget *buildFooter();
    void selectTool(Tool tool);
    void adopt(World world, QString path = {}, QByteArray legacySource = {});
    void updateDocumentLabels();
    bool confirmDiscard();
    bool save(bool choosePath = false);
    void saveLegacy();
    void chooseOpen();
    void newWorld();
    void importHeight();
    void importMinecraft();
    void exportMinecraft();
    void exportHeight();
    void resizeWorld();
    void openMcp();
    void openRelief();
    void runTask(QString title, Task task);
    void showError(const QString &text);

    Document document_;
    Canvas *canvas_;
    QButtonGroup *tools_ = nullptr;
    QComboBox *materials_ = nullptr;
    QStackedWidget *paintPages_ = nullptr;
    QLabel *worldName_ = nullptr;
    QLabel *worldSize_ = nullptr;
    QLabel *toolLabel_ = nullptr;
    QLabel *toolHint_ = nullptr;
    QLabel *position_ = nullptr;
    QLabel *zoom_ = nullptr;
    QString projectPath_;
    QByteArray legacySource_;
    QAction *legacySave_ = nullptr;
    McpWindow *mcp_ = nullptr;
    ReliefWindow *relief_ = nullptr;
    bool busy_ = false;
};

} // namespace wp
