#include "block_picker.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QVBoxLayout>

#include "biome_studio.h"
#include "custom_terrain.h"

namespace wp {

const QList<BlockChoice> &blockChoices() {
    static const auto choices = [] {
        QList<BlockChoice> result;
        for (const auto &id : knownBlockIds()) {
            result.append({id, QString(id).remove("minecraft:").replace('_', ' '), terrainMaterialInfo(studioMaterial(id)).color});
        }
        return result;
    }();
    return choices;
}

QList<BlockChoice> searchBlocks(const QString &query) {
    const auto words = query.simplified().split(' ', Qt::SkipEmptyParts);
    QList<BlockChoice> result;
    for (const auto &choice : blockChoices()) {
        const bool match = std::all_of(words.cbegin(), words.cend(), [&](const QString &word) {
            return choice.id.contains(QString(word), Qt::CaseInsensitive) || choice.label.contains(word, Qt::CaseInsensitive);
        });
        if (match) { result.append(choice); }
    }
    return result;
}

namespace {

QIcon swatch(QRgb color) {
    QPixmap pixmap(18, 18);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QColor(255, 255, 255, 60));
    painter.setBrush(QColor::fromRgba(color | 0xff000000));
    painter.drawRoundedRect(QRectF(1.5, 1.5, 15, 15), 3, 3);
    return pixmap;
}

// Keeps the arrow keys and Enter working on the list while the search field has focus.
class SearchKeys final : public QObject {
public:
    SearchKeys(QListWidget *list, QDialog *dialog) : QObject(dialog), list_(list), dialog_(dialog) {}
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() != QEvent::KeyPress) { return QObject::eventFilter(watched, event); }
        const auto key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up || key == Qt::Key_PageDown || key == Qt::Key_PageUp) {
            QCoreApplication::sendEvent(list_, event);
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (list_->currentItem() && !list_->currentItem()->isHidden()) { dialog_->accept(); }
            return true;
        }
        return QObject::eventFilter(watched, event);
    }
private:
    QListWidget *list_;
    QDialog *dialog_;
};

} // namespace

QString pickBlock(QWidget *parent, const QString &current) {
    QDialog dialog(parent);
    dialog.setObjectName("BlockPicker");
    dialog.setWindowTitle("Choose a block");
    auto *layout = new QVBoxLayout(&dialog);
    auto *search = new QLineEdit(&dialog);
    search->setObjectName("BlockSearch");
    search->setPlaceholderText("Search blocks, for example moss, oak or terracotta");
    search->setClearButtonEnabled(true);
    auto *count = new QLabel(&dialog);
    count->setObjectName("Muted");
    auto *list = new QListWidget(&dialog);
    list->setObjectName("BlockList");
    list->setUniformItemSizes(true);
    for (const auto &choice : blockChoices()) {
        auto *item = new QListWidgetItem(swatch(choice.color), choice.label, list);
        item->setData(Qt::UserRole, choice.id);
        item->setToolTip(choice.id);
        if (choice.id == current) { list->setCurrentItem(item); }
    }
    const auto filter = [list, count](const QString &text) {
        const auto words = text.simplified().split(' ', Qt::SkipEmptyParts);
        int shown = 0;
        QListWidgetItem *first = nullptr;
        for (int i = 0; i < list->count(); ++i) {
            auto *item = list->item(i);
            const auto id = item->data(Qt::UserRole).toString();
            const bool match = std::all_of(words.cbegin(), words.cend(), [&](const QString &word) {
                return id.contains(word, Qt::CaseInsensitive) || item->text().contains(word, Qt::CaseInsensitive);
            });
            item->setHidden(!match);
            if (match) { ++shown; if (!first) { first = item; } }
        }
        if (!list->currentItem() || list->currentItem()->isHidden()) { list->setCurrentItem(first); }
        count->setText(shown == 1 ? QStringLiteral("1 block") : QStringLiteral("%1 blocks").arg(shown));
    };
    QObject::connect(search, &QLineEdit::textChanged, list, filter);
    filter({});
    search->installEventFilter(new SearchKeys(list, &dialog));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    layout->addWidget(search);
    layout->addWidget(count);
    layout->addWidget(list, 1);
    layout->addWidget(buttons);
    dialog.resize(400, 540);
    if (list->currentItem()) { list->scrollToItem(list->currentItem(), QAbstractItemView::PositionAtCenter); }
    search->setFocus();
    if (dialog.exec() != QDialog::Accepted || !list->currentItem() || list->currentItem()->isHidden()) { return {}; }
    return list->currentItem()->data(Qt::UserRole).toString();
}

} // namespace wp
