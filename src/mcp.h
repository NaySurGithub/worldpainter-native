#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <functional>

namespace wp {

class McpClient : public QObject {
    Q_OBJECT
public:
    explicit McpClient(QObject *parent = nullptr);
    ~McpClient() override;
    void connectLocal(QString program, QStringList arguments);
    void connectHttp(QUrl endpoint, QByteArray token);
    void disconnectServer();
    void refresh();
    void callTool(QString name, QJsonObject arguments);

signals:
    void statusChanged(QString status, bool connected);
    void toolsChanged(QJsonArray tools);
    void toolResult(QJsonObject data);
    void error(QString message);

private:
    using Reply = std::function<void(QJsonObject)>;
    struct Pending { Reply receive; qint64 deadline; };
    void discover();
    void initialize();
    void connected(const QJsonObject &result);
    void listPage(QString cursor);
    void request(QString method, QJsonObject params, Reply reply);
    void notify(QString method);
    void send(QJsonObject message);
    void post(QJsonObject message);
    void incoming(QJsonObject message);
    void fail(QString message);
    void expire();
    void readProcess();

    QPointer<QProcess> process_;
    QNetworkAccessManager network_;
    QSet<QNetworkReply *> replies_;
    QHash<int, Pending> pending_;
    QTimer expiry_;
    QByteArray stdout_;
    QByteArray protocol_;
    QByteArray session_;
    QByteArray token_;
    QUrl endpoint_;
    QJsonArray tools_;
    QSet<QString> cursors_;
    QString server_;
    int nextId_ = 1;
    int probeId_ = -1;
    bool active_ = false;
    bool ready_ = false;
    bool modern_ = false;
    bool listing_ = false;
    bool toolCapability_ = false;
};

} // namespace wp
