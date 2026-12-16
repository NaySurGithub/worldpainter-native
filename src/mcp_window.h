#pragma once

#include "mcp.h"
#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;

namespace wp {

class McpWindow : public QDialog {
    Q_OBJECT
public:
    explicit McpWindow(QWidget *parent = nullptr);

private:
    void connectServer();
    void selectTool(int row);
    void invoke();

    McpClient client_;
    QComboBox *transport_;
    QStackedWidget *connectionFields_;
    QLineEdit *endpoint_;
    QLineEdit *token_;
    QLineEdit *command_;
    QLabel *status_;
    QLabel *description_;
    QListWidget *list_;
    QPlainTextEdit *arguments_;
    QPlainTextEdit *result_;
    QPushButton *connect_;
    QPushButton *disconnect_;
    QPushButton *refresh_;
    QPushButton *call_;
    QJsonArray tools_;
};

} // namespace wp
