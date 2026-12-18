#pragma once

#include <QDateTime>
#include <optional>
#include <QString>
#include <QStringList>

namespace wp {

// Projects opened or saved recently, newest first, kept in the application's settings.
QStringList recentProjects();
void rememberProject(const QString &path);
void forgetProject(const QString &path);

// The crash-recovery copy: the editor writes unsaved work here every so often and removes it after a save or a
// clean exit. WP_AUTOSAVE_DIR overrides the folder.
struct Autosave {
    QString path;    // the .wpnative recovery file
    QString source;  // the project it was made from, empty for a new world
    QDateTime time;
};
QString autosaveFile();
void writeAutosaveInfo(const QString &source);
std::optional<Autosave> pendingAutosave();
void clearAutosave();

} // namespace wp
