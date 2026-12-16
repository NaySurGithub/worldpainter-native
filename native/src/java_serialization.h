#pragma once

#include <QByteArray>
#include <QString>
#include <map>
#include <memory>
#include <vector>

namespace wp::java {

struct Object {
    enum class Kind { Descriptor, Instance, Array, String, Enum, Class };
    struct Field { char type; QString name; const Object *signature = nullptr; };
    struct Annotation {
        const Object *object = nullptr;
        QByteArray block;
        bool longBlock = false;
        const Object *declaringClass = nullptr;
    };
    Kind kind = Kind::Instance;
    QString text;
    QByteArrayView data;
    QByteArray arrayBytes;
    const Object *descriptor = nullptr;
    const Object *enumName = nullptr;
    quint64 serialVersion = 0;
    quint8 flags = 0;
    bool proxy = false;
    bool longString = false;
    std::vector<QString> interfaces;
    std::vector<Field> definitions;
    std::map<QString, qint64> scalars;
    std::map<QString, qsizetype> scalarOffsets;
    std::map<QString, const Object *> fields;
    std::map<const Field *, qint64> shadowScalars;
    std::map<const Field *, const Object *> shadowFields;
    std::vector<const Object *> children;
    std::vector<Annotation> annotations;

    const Object *get(const QString &name) const;
    qint64 number(const QString &name, qint64 fallback = 0) const;
    bool is(const QString &className) const;
    QByteArrayView primitiveArray() const;
};

// Owns the serialized graph. No Java bytecode or class-specific deserializers are executed.
struct Stream {
    QByteArray bytes;
    std::vector<std::unique_ptr<Object>> objects;
    std::vector<const Object *> roots;
    std::vector<std::size_t> resets;

    Object &create(Object::Kind kind);
};

Stream read(QByteArray bytes);
QByteArray write(const Stream &stream);

} // namespace wp::java
