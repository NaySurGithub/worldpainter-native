#include "mcp_window.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace wp {
namespace {
QLabel *heading(const QString &text) {
    auto *label = new QLabel(text);
    label->setObjectName("Eyebrow");
    return label;
}
}

McpWindow::McpWindow(QWidget *parent) : QDialog(parent), client_(this) {
    setWindowTitle("MCP connections");
    resize(760, 610);
    setMinimumSize(570, 490);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(21, 21, 21, 21);
    layout->setSpacing(10);

    transport_ = new QComboBox;
    transport_->addItems({"Streamable HTTP", "Local process (stdio)"});
    auto *mode = new QFormLayout;
    mode->addRow("Transport", transport_);
    layout->addLayout(mode);
    connectionFields_ = new QStackedWidget;
    auto *http = new QWidget;
    auto *httpForm = new QFormLayout(http);
    httpForm->setContentsMargins(0, 0, 0, 0);
    endpoint_ = new QLineEdit;
    endpoint_->setPlaceholderText("http://localhost:3000/mcp");
    token_ = new QLineEdit;
    token_->setEchoMode(QLineEdit::Password);
    token_->setPlaceholderText("Optional bearer token");
    httpForm->addRow("Endpoint", endpoint_);
    httpForm->addRow("Token", token_);
    connectionFields_->addWidget(http);
    auto *local = new QWidget;
    auto *localForm = new QFormLayout(local);
    localForm->setContentsMargins(0, 0, 0, 0);
    command_ = new QLineEdit;
    command_->setPlaceholderText("/path/to/mcp-server --stdio");
    localForm->addRow("Command", command_);
    connectionFields_->addWidget(local);
    layout->addWidget(connectionFields_);
    connect(transport_, &QComboBox::currentIndexChanged, connectionFields_, &QStackedWidget::setCurrentIndex);

    auto *buttons = new QHBoxLayout;
    status_ = new QLabel("Disconnected");
    status_->setObjectName("Muted");
    connect_ = new QPushButton("Connect");
    connect_->setObjectName("Primary");
    disconnect_ = new QPushButton("Disconnect");
    disconnect_->setEnabled(false);
    refresh_ = new QPushButton("Refresh tools");
    refresh_->setEnabled(false);
    buttons->addWidget(status_, 1);
    buttons->addWidget(refresh_);
    buttons->addWidget(disconnect_);
    buttons->addWidget(connect_);
    layout->addLayout(buttons);

    auto *split = new QSplitter(Qt::Horizontal);
    auto *toolsPanel = new QWidget;
    auto *toolsLayout = new QVBoxLayout(toolsPanel);
    toolsLayout->setContentsMargins(0, 0, 8, 0);
    toolsLayout->addWidget(heading("SERVER TOOLS"));
    list_ = new QListWidget;
    toolsLayout->addWidget(list_);
    split->addWidget(toolsPanel);
    auto *actionPanel = new QWidget;
    auto *actionLayout = new QVBoxLayout(actionPanel);
    actionLayout->setContentsMargins(6, 0, 0, 0);
    description_ = new QLabel("Select a tool to inspect its schema and call it.");
    description_->setWordWrap(true);
    description_->setTextFormat(Qt::PlainText);
    actionLayout->addWidget(description_);
    actionLayout->addWidget(heading("ARGUMENTS (JSON)"));
    arguments_ = new QPlainTextEdit("{}");
    arguments_->setMaximumHeight(95);
    actionLayout->addWidget(arguments_);
    call_ = new QPushButton("Run selected tool");
    call_->setEnabled(false);
    actionLayout->addWidget(call_, 0, Qt::AlignLeft);
    actionLayout->addWidget(heading("RESPONSE"));
    result_ = new QPlainTextEdit;
    result_->setReadOnly(true);
    result_->setPlaceholderText("Tool schemas and responses appear here.");
    actionLayout->addWidget(result_, 1);
    split->addWidget(actionPanel);
    split->setStretchFactor(1, 1);
    split->setSizes({235, 460});
    layout->addWidget(split, 1);

    connect(connect_, &QPushButton::clicked, this, &McpWindow::connectServer);
    connect(disconnect_, &QPushButton::clicked, &client_, &McpClient::disconnectServer);
    connect(refresh_, &QPushButton::clicked, &client_, &McpClient::refresh);
    connect(call_, &QPushButton::clicked, this, &McpWindow::invoke);
    connect(list_, &QListWidget::currentRowChanged, this, &McpWindow::selectTool);
    connect(&client_, &McpClient::statusChanged, this, [this](const QString &status, bool connected) {
        status_->setText(status);
        const bool disconnected = status == "Disconnected";
        connect_->setEnabled(disconnected);
        disconnect_->setEnabled(!disconnected);
        refresh_->setEnabled(connected);
    });
    connect(&client_, &McpClient::toolsChanged, this, [this](const QJsonArray &tools) {
        tools_ = tools;
        list_->clear();
        for (const auto &entry : tools_) { list_->addItem(entry.toObject().value("name").toString()); }
        if (!tools_.isEmpty()) { list_->setCurrentRow(0); }
    });
    connect(&client_, &McpClient::toolResult, this, [this](const QJsonObject &data) {
        result_->setPlainText(QString::fromUtf8(QJsonDocument(data).toJson()));
        call_->setEnabled(list_->currentRow() >= 0);
    });
    connect(&client_, &McpClient::error, this, [this](const QString &message) {
        result_->setPlainText(message);
        call_->setEnabled(list_->currentRow() >= 0);
    });
}

void McpWindow::connectServer() {
    result_->clear();
    if (transport_->currentIndex() == 0) {
        client_.connectHttp(QUrl(endpoint_->text().trimmed(), QUrl::StrictMode), token_->text().toUtf8());
    } else {
        auto parts = QProcess::splitCommand(command_->text().trimmed());
        if (parts.isEmpty()) { result_->setPlainText("Enter a local MCP server command."); return; }
        auto program = parts.takeFirst();
        client_.connectLocal(std::move(program), std::move(parts));
    }
}

void McpWindow::selectTool(int row) {
    call_->setEnabled(row >= 0);
    if (row < 0 || row >= tools_.size()) {
        description_->setText("Select a tool to inspect its schema and call it.");
        return;
    }
    const auto tool = tools_[row].toObject();
    description_->setText(tool.value("description").toString(tool.value("name").toString()));
    result_->setPlainText(QString::fromUtf8(QJsonDocument(tool.value("inputSchema").toObject()).toJson()));
    arguments_->setPlainText("{}");
}

void McpWindow::invoke() {
    const int row = list_->currentRow();
    if (row < 0 || row >= tools_.size()) { return; }
    QJsonParseError error;
    const auto json = QJsonDocument::fromJson(arguments_->toPlainText().toUtf8(), &error);
    if (!json.isObject()) {
        result_->setPlainText(error.error == QJsonParseError::NoError ? "Arguments must be a JSON object." : error.errorString());
        return;
    }
    call_->setEnabled(false);
    result_->setPlainText("Waiting for the server…");
    client_.callTool(tools_[row].toObject().value("name").toString(), json.object());
}

} // namespace wp
