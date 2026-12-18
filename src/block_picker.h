#pragma once

#include <QString>
#include <QStringList>

class QWidget;

namespace wp {

// The block ids the picker offers, with a readable label and the map colour of each.
struct BlockChoice {
    QString id;
    QString label;
    unsigned int color = 0;
};
const QList<BlockChoice> &blockChoices();

// Filters block choices by every word of a search, matching ids and labels.
QList<BlockChoice> searchBlocks(const QString &query);

// A searchable list of every Minecraft block, with its map colour. Returns the chosen id, or an empty string.
QString pickBlock(QWidget *parent, const QString &current = {});

} // namespace wp
