#include "java_serialization.h"
#include "nbt.h"

#include <QtEndian>
#include <stdexcept>

namespace wp::java {
namespace {

enum Token : quint8 {
    Null = 0x70, Reference = 0x71, Descriptor = 0x72, Instance = 0x73, String = 0x74, Array = 0x75,
    Class = 0x76, Block = 0x77, End = 0x78, Reset = 0x79, LongBlock = 0x7a, LongString = 0x7c,
    Proxy = 0x7d, Enum = 0x7e
};
enum Flag : quint8 { WriteMethod = 1, Serializable = 2, Externalizable = 4, BlockData = 8 };
constexpr quint32 HandleBase = 0x7e0000;

int width(char type) {
    switch (type) {
        case 'B': case 'Z': return 1;
        case 'C': case 'S': return 2;
        case 'F': case 'I': return 4;
        case 'D': case 'J': return 8;
        default: return 0;
    }
}

class Parser {
public:
    explicit Parser(Stream &stream) : stream_(stream), rest_(stream.bytes) {}
    void run() {
        if (scalar<quint32>() != 0xaced0005) { fail("stream header"); }
        while (!rest_.empty()) {
            if (quint8(rest_.front()) == Reset) {
                take(1);
                handles_.clear();
            } else {
                stream_.roots.push_back(object(0));
            }
        }
    }

private:
    [[noreturn]] void fail(const char *reason) const {
        throw std::runtime_error(QStringLiteral("Unsupported or damaged WorldPainter serialization (%1 at byte %2).")
            .arg(QString::fromLatin1(reason)).arg(stream_.bytes.size() - rest_.size()).toStdString());
    }

    QByteArrayView take(qsizetype count) {
        if (count < 0 || count > rest_.size()) { fail("unexpected end of file"); }
        const auto data = rest_.first(count);
        rest_.slice(count);
        return data;
    }
    template <typename T> T scalar() { return qFromBigEndian<T>(take(sizeof(T)).constData()); }
    QString text(qsizetype length) { return nbt::javaString(take(length)); }
    QString text() { return text(scalar<quint16>()); }
    Object &allocate(Object::Kind kind) {
        if (stream_.objects.size() >= 500000) { fail("object limit"); }
        auto &object = *stream_.objects.emplace_back(std::make_unique<Object>());
        object.kind = kind;
        handles_.push_back(&object);
        return object;
    }
    const Object *reference() {
        const auto index = scalar<quint32>() - HandleBase;
        if (index >= handles_.size()) { fail("invalid object handle"); }
        return handles_[index];
    }
    const Object *descriptor(int depth, bool allowNull = false) {
        const auto *value = object(depth + 1);
        if (value ? value->kind != Object::Kind::Descriptor : !allowNull) { fail("invalid class descriptor"); }
        return value;
    }
    void annotations(Object &owner, int depth) {
        for (;;) {
            if (rest_.isEmpty()) { fail("incomplete object annotations"); }
            switch (quint8(rest_.front())) {
                case End: take(1); return;
                case Block: take(1); take(scalar<quint8>()); break;
                case LongBlock: take(1); take(scalar<qint32>()); break;
                default: owner.children.push_back(object(depth + 1)); break;
            }
        }
    }
    qint64 primitive(char type) {
        switch (width(type)) {
            case 1: return scalar<qint8>();
            case 2: return scalar<qint16>();
            case 4: return scalar<qint32>();
            case 8: return scalar<qint64>();
            default: fail("unsupported primitive");
        }
    }
    void fields(Object &owner, const Object *type, int depth) {
        if (!type) { return; }
        if (depth > 256) { fail("class hierarchy depth"); }
        fields(owner, type->descriptor, depth + 1);
        if (type->flags & Externalizable) {
            if (!(type->flags & BlockData)) { fail("unframed externalizable class"); }
            annotations(owner, depth);
            return;
        }
        if (type->flags & Serializable) {
            for (const auto &field : type->definitions) {
                if (field.type == 'L' || field.type == '[') { owner.fields[field.name] = object(depth + 1); }
                else {
                    owner.scalarOffsets[field.name] = stream_.bytes.size() - rest_.size();
                    owner.scalars[field.name] = primitive(field.type);
                }
            }
            if (type->flags & WriteMethod) { annotations(owner, depth); }
        }
    }

    const Object *object(int depth) {
        if (depth > 256) { fail("object graph depth"); }
        const auto token = scalar<quint8>();
        switch (token) {
            case Null: return nullptr;
            case Reference: return reference();
            case Descriptor: {
                auto name = text();
                take(8);
                auto &type = allocate(Object::Kind::Descriptor);
                type.text = std::move(name);
                type.flags = scalar<quint8>();
                const auto count = scalar<quint16>();
                if (count > 2048) { fail("class field limit"); }
                for (int i = 0; i < count; ++i) {
                    const auto kind = scalar<char>();
                    type.definitions.push_back({kind, text()});
                    if (kind == 'L' || kind == '[') { object(depth + 1); }
                }
                annotations(type, depth);
                type.descriptor = descriptor(depth, true);
                return &type;
            }
            case Proxy: {
                auto &type = allocate(Object::Kind::Descriptor);
                const auto count = scalar<qint32>();
                if (count < 0 || count > 2048) { fail("proxy interface limit"); }
                for (int i = 0; i < count; ++i) { text(); }
                annotations(type, depth);
                type.descriptor = descriptor(depth, true);
                return &type;
            }
            case String:
            case LongString: {
                auto &value = allocate(Object::Kind::String);
                const auto count = token == String ? scalar<quint16>() : scalar<qint64>();
                if (count < 0 || count > 8 * 1024 * 1024) { fail("string limit"); }
                value.text = text(count);
                return &value;
            }
            case Array: {
                const auto *type = descriptor(depth);
                if (type->text.size() < 2 || !type->text.startsWith('[')) { fail("invalid array class"); }
                auto &value = allocate(Object::Kind::Array);
                value.descriptor = type;
                const auto count = scalar<qint32>();
                const char element = type->text[1].toLatin1();
                if (count < 0 || count > rest_.size()) { fail("invalid array size"); }
                if (const auto bytes = width(element)) {
                    value.data = take(qsizetype(count) * bytes);
                } else {
                    if ((element != 'L' && element != '[') || count > 500000) { fail("object array limit"); }
                    value.children.reserve(count);
                    for (int i = 0; i < count; ++i) { value.children.push_back(object(depth + 1)); }
                }
                return &value;
            }
            case Class:
            case Enum:
            case Instance: {
                const auto *type = descriptor(depth);
                auto &value = allocate(token == Class ? Object::Kind::Class : token == Enum ? Object::Kind::Enum
                                                                                            : Object::Kind::Instance);
                value.descriptor = type;
                if (token == Enum) {
                    const auto *constant = object(depth + 1);
                    if (!constant || constant->kind != Object::Kind::String) { fail("invalid enum constant"); }
                    value.text = constant->text;
                } else if (token == Instance) {
                    fields(value, type, depth);
                }
                return &value;
            }
            default: fail("unknown object tag");
        }
    }

    Stream &stream_;
    QByteArrayView rest_;
    std::vector<const Object *> handles_;
};

} // namespace

const Object *Object::get(const QString &name) const {
    const auto it = fields.find(name);
    return it == fields.end() ? nullptr : it->second;
}
qint64 Object::number(const QString &name, qint64 fallback) const {
    const auto it = scalars.find(name);
    return it == scalars.end() ? fallback : it->second;
}
bool Object::is(const QString &className) const {
    return descriptor && descriptor->text == className;
}
Stream read(QByteArray bytes) {
    Stream stream{.bytes = std::move(bytes)};
    Parser(stream).run();
    return stream;
}

} // namespace wp::java
