#include "session.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>

namespace wp {
namespace {

QSettings settings() {
    return QSettings(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("session.ini"), QSettings::IniFormat);
}

QDir autosaveDirectory() {
    const auto overridden = qEnvironmentVariable("WP_AUTOSAVE_DIR");
    QDir directory(overridden.isEmpty() ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("autosave")
                                        : overridden);
    directory.mkpath(".");
    return directory;
}

constexpr int RecentLimit = 10;

} // namespace

QStringList recentProjects() {
    QStringList result;
    for (const auto &path : settings().value("recentProjects").toStringList()) {
        if (QFileInfo(path).isFile() && !result.contains(path)) { result.append(path); }
    }
    return result.mid(0, RecentLimit);
}

void rememberProject(const QString &path) {
    if (path.isEmpty()) { return; }
    const auto absolute = QFileInfo(path).absoluteFilePath();
    auto list = settings().value("recentProjects").toStringList();
    list.removeAll(absolute);
    list.prepend(absolute);
    auto store = settings();
    store.setValue("recentProjects", list.mid(0, RecentLimit));
    store.sync();
}

void forgetProject(const QString &path) {
    auto list = settings().value("recentProjects").toStringList();
    list.removeAll(QFileInfo(path).absoluteFilePath());
    auto store = settings();
    store.setValue("recentProjects", list);
    store.sync();
}

QString autosaveFile() { return autosaveDirectory().filePath("recovery.wpnative"); }

void writeAutosaveInfo(const QString &source) {
    QFile file(autosaveDirectory().filePath("recovery.json"));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return; }
    file.write(QJsonDocument(QJsonObject{{"source", source}, {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}}).toJson());
}

std::optional<Autosave> pendingAutosave() {
    const auto path = autosaveFile();
    if (!QFileInfo(path).isFile()) { return std::nullopt; }
    QFile file(autosaveDirectory().filePath("recovery.json"));
    QJsonObject info;
    if (file.open(QIODevice::ReadOnly)) { info = QJsonDocument::fromJson(file.readAll()).object(); }
    auto time = QDateTime::fromString(info.value("time").toString(), Qt::ISODate);
    if (!time.isValid()) { time = QFileInfo(path).lastModified(); }
    return Autosave{path, info.value("source").toString(), time};
}

void clearAutosave() {
    const auto directory = autosaveDirectory();
    QFile::remove(directory.filePath("recovery.wpnative"));
    QFile::remove(directory.filePath("recovery.json"));
}

} // namespace wp
