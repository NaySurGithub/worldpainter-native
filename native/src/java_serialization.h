#pragma once

#include <QByteArray>
#include <QString>
#include <map>
#include <memory>
#include <vector>

namespace wp::java {

struct Object {
    enum class Kind { Descriptor, Instance, Array, String, Enum, Class };
    struct Field { char type; QString name; };
    Kind kind = Kind::Instance;
    QString text;
    QByteArrayView data;
    const Object *descriptor = nullptr;
    quint8 flags = 0;
    std::vector<Field> definitions;
    std::map<QString, qint64> scalars;
    std::map<QString, qsizetype> scalarOffsets;
    std::map<QString, const Object *> fields;
    std::vector<const Object *> children;

    const Object *get(const QString &name) const;
    qint64 number(const QString &name, qint64 fallback = 0) const;
    bool is(const QString &className) const;
};

// Owns the serialized graph. No Java bytecode or class-specific deserializers are executed.
struct Stream {
    QByteArray bytes;
    std::vector<std::unique_ptr<Object>> objects;
    std::vector<const Object *> roots;
};

Stream read(QByteArray bytes);

} // namespace wp::java
