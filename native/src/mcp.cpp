#include "mcp.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <algorithm>
#include <memory>
#include <utility>

namespace wp {
namespace {
constexpr qsizetype Limit = 16 * 1024 * 1024;
constexpr auto Revision = "2025-11-25";
constexpr auto ModernRevision = "2026-07-28";
constexpr auto ProtocolKey = "io.modelcontextprotocol/protocolVersion";
const QJsonObject ClientInfo{{"name", "worldpainter-native"}, {"version", "0.1.0"}};

QByteArray headerValue(const QJsonValue &value) {
    QByteArray text;
    if (value.isString()) { text = value.toString().toUtf8(); }
    else if (value.isBool()) { text = value.toBool() ? "true" : "false"; }
    else if (value.isDouble()) { text = QByteArray::number(value.toInteger()); }
    if (text.trimmed() != text || (text.startsWith("=?base64?") && text.endsWith("?=")) ||
        std::any_of(text.begin(), text.end(), [](unsigned char ch) { return ch != '\t' && (ch < 32 || ch >= 127); })) {
        return "=?base64?" + text.toBase64() + "?=";
    }
    return text;
}

void mirrorParameters(QNetworkRequest &request, const QJsonObject &schema, const QJsonObject &values, int depth = 0) {
    if (depth > 32) { return; }
    static const QRegularExpression fieldName("^[A-Za-z0-9_-]+$");
    const auto properties = schema.value("properties").toObject();
    for (auto it = properties.begin(); it != properties.end(); ++it) {
        const auto definition = it.value().toObject();
        const auto value = values.value(it.key());
        const auto header = definition.value("x-mcp-header").toString();
        if (value.isString() || value.isBool() || value.isDouble()) {
            if (fieldName.match(header).hasMatch()) {
                request.setRawHeader("Mcp-Param-" + header.toLatin1(), headerValue(value));
            }
        } else if (value.isObject()) {
            mirrorParameters(request, definition, value.toObject(), depth + 1);
        }
    }
}
constexpr int Timeout = 30000;

QByteArray encode(QJsonObject message) {
    message["jsonrpc"] = "2.0";
    return QJsonDocument(message).toJson(QJsonDocument::Compact);
}
} // namespace

McpClient::McpClient(QObject *parent) : QObject(parent) {
    expiry_.setInterval(500);
    connect(&expiry_, &QTimer::timeout, this, &McpClient::expire);
}
McpClient::~McpClient() {
    if (process_) {
        process_->disconnect(this);
        process_->kill();
        process_->waitForFinished(1000);
    }
    for (auto *reply : std::as_const(replies_)) { reply->disconnect(this); }
}

void McpClient::connectLocal(QString program, QStringList arguments) {
    disconnectServer();
    if (program.trimmed().isEmpty()) { emit error("Enter a local MCP server command."); return; }
    active_ = true;
    expiry_.start();
    auto *process = new QProcess(this);
    process_ = process;
    process->setProgram(std::move(program));
    process->setArguments(std::move(arguments));
    process->setStandardErrorFile(QProcess::nullDevice());
    connect(process, &QProcess::started, this, &McpClient::discover);
    connect(process, &QProcess::readyReadStandardOutput, this, &McpClient::readProcess);
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError) {
        if (process_ == process) { fail(process->errorString()); }
    });
    connect(process, &QProcess::finished, this, [this, process](int code) {
        if (process_ == process) { fail(QStringLiteral("The MCP process exited with status %1.").arg(code)); }
    });
    emit statusChanged("Starting local server…", false);
    process->start();
}

void McpClient::connectHttp(QUrl endpoint, QByteArray token) {
    disconnectServer();
    if (!endpoint.isValid() || endpoint.host().isEmpty() || !endpoint.userInfo().isEmpty() || endpoint.hasFragment() ||
        (endpoint.scheme() != "https" && endpoint.scheme() != "http")) {
        emit error("Enter an HTTP or HTTPS MCP endpoint without URL credentials or a fragment.");
        return;
    }
    if (!token.isEmpty() && endpoint.scheme() == "http" && endpoint.host() != "localhost" &&
        endpoint.host() != "127.0.0.1" && endpoint.host() != "::1") {
        emit error("A remote bearer token requires an HTTPS endpoint.");
        return;
    }
    if (token.contains('\n') || token.contains('\r')) { emit error("The token contains a line break."); return; }
    active_ = true;
    endpoint_ = std::move(endpoint);
    token_ = std::move(token);
    expiry_.start();
    emit statusChanged("Connecting…", false);
    discover();
}

void McpClient::disconnectServer() {
    active_ = ready_ = listing_ = toolCapability_ = modern_ = false;
    probeId_ = -1;
    expiry_.stop();
    pending_.clear();
    if (auto *process = process_.data()) {
        process_ = nullptr;
        process->disconnect(this);
        process->closeWriteChannel();
        if (process->state() != QProcess::NotRunning) {
            connect(process, &QProcess::finished, process, &QObject::deleteLater);
            QTimer::singleShot(500, process, [process] { if (process->state() != QProcess::NotRunning) { process->terminate(); } });
            QTimer::singleShot(1500, process, [process] { if (process->state() != QProcess::NotRunning) { process->kill(); } });
        } else { process->deleteLater(); }
    }
    const auto outstanding = std::exchange(replies_, {});
    for (auto *reply : outstanding) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (endpoint_.isValid() && !session_.isEmpty()) {
        QNetworkRequest request(endpoint_);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(3000);
        request.setRawHeader("Mcp-Session-Id", session_);
        request.setRawHeader("MCP-Protocol-Version", protocol_);
        if (!token_.isEmpty()) { request.setRawHeader("Authorization", "Bearer " + token_); }
        auto *reply = network_.deleteResource(request);
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    }
    endpoint_.clear();
    token_.clear();
    session_.clear();
    protocol_.clear();
    stdout_.clear();
    tools_ = {};
    cursors_.clear();
    emit toolsChanged({});
    emit statusChanged("Disconnected", false);
}

void McpClient::discover() {
    modern_ = true;
    protocol_ = ModernRevision;
    probeId_ = nextId_;
    request("server/discover", {}, [this](const QJsonObject &result) {
        probeId_ = -1;
        const auto versions = result.value("supportedVersions").toArray();
        if (versions.contains(ModernRevision) || result.value("protocolVersion") == ModernRevision) {
            connected(result);
        } else {
            initialize();
        }
    });
    if (process_ && pending_.contains(probeId_)) {
        pending_[probeId_].deadline = QDateTime::currentMSecsSinceEpoch() + 2000;
    }
}

void McpClient::initialize() {
    modern_ = false;
    protocol_.clear();
    session_.clear();
    pending_.remove(std::exchange(probeId_, -1));
    request("initialize", {{"protocolVersion", Revision}, {"capabilities", QJsonObject{}}, {"clientInfo", ClientInfo}},
            [this](const QJsonObject &result) {
        const auto version = result.value("protocolVersion").toString().toLatin1();
        if (version != Revision && version != "2025-06-18" && version != "2025-03-26" &&
            !(version == "2024-11-05" && process_)) {
            fail(QStringLiteral("The MCP server selected an unsupported protocol revision (%1).")
                .arg(QString::fromLatin1(version)));
            return;
        }
        protocol_ = version;
        notify("notifications/initialized");
        connected(result);
    });
}

void McpClient::connected(const QJsonObject &result) {
    const auto identity = modern_ ? result.value("_meta").toObject().value("io.modelcontextprotocol/serverInfo")
                                  : result.value("serverInfo");
    server_ = identity.toObject().value("name").toString(QStringLiteral("MCP server"));
    ready_ = true;
    toolCapability_ = result.value("capabilities").toObject().contains("tools");
    emit statusChanged(toolCapability_ ? QStringLiteral("Connected · %1").arg(server_)
        : QStringLiteral("Connected · %1 provides no tools").arg(server_), true);
    if (modern_ || process_) { refresh(); }
}

void McpClient::refresh() {
    if (!ready_ || !toolCapability_ || listing_) { return; }
    listing_ = true;
    tools_ = {};
    cursors_.clear();
    listPage({});
}

void McpClient::listPage(QString cursor) {
    QJsonObject params;
    if (!cursor.isEmpty()) { params["cursor"] = cursor; }
    request("tools/list", params, [this](QJsonObject result) {
        for (const auto &tool : result.value("tools").toArray()) {
            const auto object = tool.toObject();
            if (object.value("name").isString() && object.value("inputSchema").isObject()) { tools_.append(object); }
        }
        const auto next = result.value("nextCursor").toString();
        if (!next.isEmpty() && cursors_.size() < 128 && !cursors_.contains(next)) {
            cursors_.insert(next);
            listPage(next);
            return;
        }
        listing_ = false;
        emit toolsChanged(tools_);
        if (!next.isEmpty()) { emit error("The server returned an invalid or excessively long tool listing."); }
    });
}

void McpClient::callTool(QString name, QJsonObject arguments) {
    if (!ready_ || !toolCapability_ || name.isEmpty()) { return; }
    request("tools/call", {{"name", std::move(name)}, {"arguments", std::move(arguments)}},
            [this](QJsonObject result) { emit toolResult(std::move(result)); });
}

void McpClient::request(QString method, QJsonObject params, Reply reply) {
    if (!active_) { return; }
    const int id = nextId_++;
    pending_.insert(id, {std::move(reply), QDateTime::currentMSecsSinceEpoch() + Timeout});
    QJsonObject message{{"id", id}, {"method", std::move(method)}};
    if (modern_) {
        params["_meta"] = QJsonObject{{ProtocolKey, ModernRevision},
            {"io.modelcontextprotocol/clientInfo", ClientInfo}, {"io.modelcontextprotocol/clientCapabilities", QJsonObject{}}};
    }
    if (!params.isEmpty()) { message["params"] = params; }
    send(std::move(message));
}
void McpClient::notify(QString method) { send({{"method", std::move(method)}}); }

void McpClient::send(QJsonObject message) {
    if (process_) {
        if (process_->write(encode(message) + '\n') < 0) { fail(process_->errorString()); }
    } else if (endpoint_.isValid()) { post(std::move(message)); }
}

void McpClient::post(QJsonObject message) {
    QNetworkRequest request(endpoint_);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(Timeout);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("Accept", "application/json, text/event-stream");
    if (!token_.isEmpty()) { request.setRawHeader("Authorization", "Bearer " + token_); }
    if (!session_.isEmpty()) { request.setRawHeader("Mcp-Session-Id", session_); }
    if (!protocol_.isEmpty()) { request.setRawHeader("MCP-Protocol-Version", protocol_); }
    if (modern_) {
        const auto method = message.value("method").toString();
        request.setRawHeader("Mcp-Method", method.toLatin1());
        if (method == "tools/call") {
            const auto params = message.value("params").toObject();
            const auto name = params.value("name");
            request.setRawHeader("Mcp-Name", headerValue(name));
            for (const auto &item : tools_) {
                const auto tool = item.toObject();
                if (tool.value("name") == name) {
                    mirrorParameters(request, tool.value("inputSchema").toObject(), params.value("arguments").toObject());
                    break;
                }
            }
        }
    }
    auto *reply = network_.post(request, encode(message));
    replies_.insert(reply);
    const int id = message.value("id").toInt(-1);
    const bool initializing = message.value("method") == "initialize";
    const bool initialized = message.value("method") == "notifications/initialized";
    struct Body { QByteArray buffer; QByteArray event; bool error = false; };
    const auto body = std::make_shared<Body>();
    const auto consume = [this, id, initializing, reply, body] {
        if (initializing && session_.isEmpty()) { session_ = reply->rawHeader("Mcp-Session-Id"); }
        body->buffer += reply->readAll();
        if (body->buffer.size() + body->event.size() > Limit) {
            body->error = true;
            reply->abort();
            return;
        }
        if (!reply->rawHeader("Content-Type").toLower().startsWith("text/event-stream")) { return; }
        for (;;) {
            const auto newline = body->buffer.indexOf('\n');
            if (newline < 0) { break; }
            const auto line = body->buffer.first(newline).trimmed();
            body->buffer.remove(0, newline + 1);
            if (line.isEmpty() && !body->event.isEmpty()) {
                const auto json = QJsonDocument::fromJson(body->event);
                body->event.clear();
                if (json.isObject()) { incoming(json.object()); }
                if (!replies_.contains(reply)) { return; }
                if (id >= 0 && !pending_.contains(id)) {
                    reply->abort();
                    return;
                }
            } else if (line.startsWith("data:")) {
                body->event += line.sliced(5).trimmed() + '\n';
            }
        }
    };
    connect(reply, &QIODevice::readyRead, this, consume);
    connect(reply, &QNetworkReply::finished, this, [this, id, initializing, initialized, reply, body] {
        if (!replies_.remove(reply)) { return; }
        reply->deleteLater();
        if (initializing && session_.isEmpty()) { session_ = reply->rawHeader("Mcp-Session-Id"); }
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (id >= 0 && !pending_.contains(id)) { return; }
        const auto json = QJsonDocument::fromJson(body->buffer + reply->readAll());
        if (!body->error && json.isObject() && ((status >= 200 && status < 300) ||
            (id == probeId_ && status >= 400 && status < 500 && status != 401 && status != 403))) {
            incoming(json.object());
        }
        if (id >= 0 && id == probeId_ && status >= 400 && status < 500 && status != 401 && status != 403) {
            initialize();
            return;
        }
        if ((id >= 0 && pending_.contains(id)) || (id < 0 && (status < 200 || status >= 300))) {
            pending_.remove(id);
            listing_ = false;
            const auto info = body->error ? QStringLiteral("The MCP response exceeded 16 MB.") :
                QStringLiteral("MCP HTTP request failed (HTTP %1): %2").arg(status).arg(reply->errorString());
            if (initializing || initialized || id == probeId_ || status == 404) { fail(info); }
            else { emit error(info); }
        } else if (initialized) {
            refresh();
        }
    });
}

void McpClient::incoming(QJsonObject message) {
    if (message.value("jsonrpc") != "2.0") { return; }
    const auto id = message.value("id");
    const auto method = message.value("method").toString();
    if (!method.isEmpty()) {
        if (!id.isUndefined() && (!modern_ || process_)) {
            if (method == "ping") { send({{"id", id}, {"result", QJsonObject{}}}); }
            else { send({{"id", id}, {"error", QJsonObject{{"code", -32601}, {"message", "Unsupported client request"}}}}); }
        } else if (method == "notifications/tools/list_changed") { refresh(); }
        return;
    }
    if (!id.isDouble() || !pending_.contains(id.toInt(-1))) { return; }
    auto pending = pending_.take(id.toInt());
    if (message.contains("error")) {
        const auto rpcError = message.value("error").toObject();
        const auto description = rpcError.value("message").toString("MCP request failed.");
        if (id.toInt() == probeId_) {
            if (rpcError.value("code").toInt() == -32022) {
                const auto supported = rpcError.value("data").toObject().value("supported").toArray();
                if (!supported.contains(Revision) && !supported.contains("2025-06-18") && !supported.contains("2025-03-26")) {
                    fail(description);
                    return;
                }
            }
            initialize();
            return;
        }
        listing_ = false;
        if (!ready_) { fail(description); }
        else { emit error(description); }
    } else if (message.value("result").isObject()) {
        pending.receive(message.value("result").toObject());
    } else {
        fail("The MCP server returned an invalid result.");
    }
}

void McpClient::fail(QString message) {
    disconnectServer();
    emit error(std::move(message));
}

void McpClient::expire() {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = pending_.cbegin(); it != pending_.cend(); ++it) {
        if (it->deadline < now) {
            if (it.key() == probeId_ && process_) { initialize(); }
            else { fail("The MCP server did not respond within 30 seconds."); }
            return;
        }
    }
}

void McpClient::readProcess() {
    if (!process_) { return; }
    stdout_ += process_->readAllStandardOutput();
    if (stdout_.size() > Limit) { fail("The MCP response exceeded 16 MB."); return; }
    while (process_) {
        const auto newline = stdout_.indexOf('\n');
        if (newline < 0) { break; }
        const auto line = stdout_.first(newline);
        stdout_.remove(0, newline + 1);
        const auto json = QJsonDocument::fromJson(line);
        if (!json.isObject()) { fail("The MCP server wrote invalid JSON to standard output."); return; }
        incoming(json.object());
    }
}

} // namespace wp
