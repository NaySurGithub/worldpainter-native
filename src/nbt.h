#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <map>
#include <vector>

namespace wp::nbt {

enum class Type : quint8 { End, Byte, Short, Int, Long, Float, Double, Bytes, String, List, Compound, Ints, Longs };

struct Tag {
    using Compound = std::map<QString, Tag>;
    using List = std::vector<Tag>;

    Type type = Type::End;
    Type element = Type::End;
    qint64 number = 0;
    double real = 0;
    QByteArray bytes;
    QString text;
    Compound fields;
    QStringList keyOrder;
    List children;
    QVector<qint32> ints;
    QVector<qint64> longs;

    const Tag &get(const QString &key) const;
};

Tag byte(qint8 number);
Tag integer(qint32 number);
Tag longInt(qint64 number);
Tag floating(float number);
Tag decimal(double number);
Tag string(QString value);
Tag compound(Tag::Compound fields);
Tag ordered(std::initializer_list<std::pair<QString, Tag>> fields);
Tag list(Type type, Tag::List children = {});
Tag longArray(QVector<qint64> values);
Tag intArray(QVector<qint32> values);
QString javaString(QByteArrayView bytes);
QByteArray javaBytes(QStringView text);
QByteArray write(const Tag &root);
Tag read(QByteArrayView data);
QByteArray zip(QByteArrayView data, bool gzip = false, int compression = -1);
QByteArray unzip(QByteArrayView data, qsizetype limit);

} // namespace wp::nbt
