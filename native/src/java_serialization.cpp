#include "java_serialization.h"
#include "nbt.h"

#include <QtEndian>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <unordered_map>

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
                stream_.resets.push_back(stream_.roots.size());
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
        auto &object = stream_.create(kind);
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
    void annotations(Object &owner, int depth, const Object *declaringClass = nullptr) {
        for (;;) {
            if (rest_.isEmpty()) { fail("incomplete object annotations"); }
            switch (quint8(rest_.front())) {
                case End: take(1); return;
                case Block:
                    take(1);
                    owner.annotations.push_back({.block = take(scalar<quint8>()).toByteArray(), .declaringClass = declaringClass});
                    break;
                case LongBlock:
                    take(1);
                    owner.annotations.push_back({.block = take(scalar<qint32>()).toByteArray(), .longBlock = true, .declaringClass = declaringClass});
                    break;
                default: {
                    const auto *child = object(depth + 1);
                    owner.children.push_back(child);
                    owner.annotations.push_back({.object = child, .declaringClass = declaringClass});
                    break;
                }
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
            annotations(owner, depth, type);
            return;
        }
        if (type->flags & Serializable) {
            for (const auto &field : type->definitions) {
                bool shadowed = false;
                for (auto *derived = owner.descriptor; derived && derived != type; derived = derived->descriptor) {
                    if (std::any_of(derived->definitions.cbegin(), derived->definitions.cend(),
                                    [&](const Object::Field &other) { return other.name == field.name; })) {
                        shadowed = true;
                        break;
                    }
                }
                if (field.type == 'L' || field.type == '[') {
                    const auto *value = object(depth + 1);
                    if (shadowed) { owner.shadowFields[&field] = value; }
                    else { owner.fields[field.name] = value; }
                } else {
                    const auto offset = stream_.bytes.size() - rest_.size();
                    const auto value = primitive(field.type);
                    if (shadowed) { owner.shadowScalars[&field] = value; }
                    else {
                        owner.scalarOffsets[field.name] = offset;
                        owner.scalars[field.name] = value;
                    }
                }
            }
            if (type->flags & WriteMethod) { annotations(owner, depth, type); }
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
                const auto version = scalar<quint64>();
                auto &type = allocate(Object::Kind::Descriptor);
                type.text = std::move(name);
                type.serialVersion = version;
                type.flags = scalar<quint8>();
                const auto count = scalar<quint16>();
                if (count > 2048) { fail("class field limit"); }
                for (int i = 0; i < count; ++i) {
                    const auto kind = scalar<char>();
                    auto name = text();
                    const auto *signature = kind == 'L' || kind == '[' ? object(depth + 1) : nullptr;
                    type.definitions.push_back({kind, std::move(name), signature});
                }
                annotations(type, depth);
                type.descriptor = descriptor(depth, true);
                return &type;
            }
            case Proxy: {
                auto &type = allocate(Object::Kind::Descriptor);
                type.proxy = true;
                const auto count = scalar<qint32>();
                if (count < 0 || count > 2048) { fail("proxy interface limit"); }
                for (int i = 0; i < count; ++i) { type.interfaces.push_back(text()); }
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
                value.longString = token == LongString;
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
                    value.enumName = constant;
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

class Writer {
public:
    QByteArray run(const Stream &stream) {
        scalar<quint32>(0xaced0005);
        auto reset = stream.resets.begin();
        for (std::size_t i = 0; i <= stream.roots.size(); ++i) {
            while (reset != stream.resets.end() && *reset == i) {
                scalar<quint8>(Reset);
                handles_.clear();
                ++reset;
            }
            if (i < stream.roots.size()) { object(stream.roots[i], 0); }
        }
        return std::move(bytes_);
    }

private:
    template <typename T> void scalar(T value) {
        char buffer[sizeof(T)];
        qToBigEndian(value, buffer);
        bytes_.append(buffer, sizeof(T));
    }

    void text(QStringView value) {
        const auto encoded = nbt::javaBytes(value);
        if (encoded.size() > std::numeric_limits<quint16>::max()) {
            throw std::runtime_error("A Java serialization name exceeds 65,535 bytes.");
        }
        scalar<quint16>(encoded.size());
        bytes_.append(encoded);
    }

    void annotations(const Object &owner, int depth, const Object *declaringClass = nullptr) {
        const auto *defaultClass = declaringClass ? owner.descriptor : nullptr;
        while (defaultClass && !(defaultClass->flags & (WriteMethod | Externalizable))) { defaultClass = defaultClass->descriptor; }
        for (const auto &part : owner.annotations) {
            if ((part.declaringClass ? part.declaringClass : defaultClass) != declaringClass) { continue; }
            if (part.block.isNull()) {
                object(part.object, depth + 1);
            } else {
                if (part.longBlock || part.block.size() > 255) {
                    scalar<quint8>(LongBlock);
                    scalar<qint32>(part.block.size());
                } else {
                    scalar<quint8>(Block);
                    scalar<quint8>(part.block.size());
                }
                bytes_.append(part.block);
            }
        }
        scalar<quint8>(End);
    }

    void fields(const Object &owner, const Object *type, int depth) {
        if (!type) { return; }
        if (depth > 256) { throw std::runtime_error("Java class hierarchy is too deep."); }
        fields(owner, type->descriptor, depth + 1);
        if (type->flags & Externalizable) { annotations(owner, depth, type); }
        if (!(type->flags & Serializable)) { return; }
        for (const auto &field : type->definitions) {
            const auto shadow = owner.shadowScalars.find(&field);
            const auto value = shadow == owner.shadowScalars.end() ? owner.number(field.name) : shadow->second;
            switch (width(field.type)) {
                case 1: scalar<quint8>(value); break;
                case 2: scalar<quint16>(value); break;
                case 4: scalar<quint32>(value); break;
                case 8: scalar<quint64>(value); break;
                default: {
                    const auto shadow = owner.shadowFields.find(&field);
                    object(shadow == owner.shadowFields.end() ? owner.get(field.name) : shadow->second, depth + 1);
                    break;
                }
            }
        }
        if (type->flags & WriteMethod) { annotations(owner, depth, type); }
    }

    void registerHandle(const Object *value) {
        const auto index = handles_.size();
        handles_.emplace(value, HandleBase + quint32(index));
    }

    void object(const Object *value, int depth) {
        if (depth > 256) { throw std::runtime_error("Java object graph is too deep."); }
        if (!value) { scalar<quint8>(Null); return; }
        if (const auto handle = handles_.find(value); handle != handles_.end()) {
            scalar<quint8>(Reference);
            scalar(handle->second);
            return;
        }
        switch (value->kind) {
            case Object::Kind::Descriptor:
                scalar<quint8>(value->proxy ? Proxy : Descriptor);
                if (value->proxy) {
                    registerHandle(value);
                    scalar<qint32>(value->interfaces.size());
                    for (const auto &interface : value->interfaces) { text(interface); }
                } else {
                    text(value->text);
                    scalar(value->serialVersion);
                    registerHandle(value);
                    scalar(value->flags);
                    scalar<quint16>(value->definitions.size());
                    for (const auto &field : value->definitions) {
                        scalar<quint8>(field.type);
                        text(field.name);
                        if (field.type == 'L' || field.type == '[') { object(field.signature, depth + 1); }
                    }
                }
                annotations(*value, depth);
                object(value->descriptor, depth + 1);
                break;
            case Object::Kind::String: {
                const auto encoded = nbt::javaBytes(value->text);
                const bool longString = value->longString || encoded.size() > std::numeric_limits<quint16>::max();
                scalar<quint8>(longString ? LongString : String);
                registerHandle(value);
                if (longString) { scalar<qint64>(encoded.size()); }
                else { scalar<quint16>(encoded.size()); }
                bytes_.append(encoded);
                break;
            }
            case Object::Kind::Array:
                scalar<quint8>(Array);
                object(value->descriptor, depth + 1);
                registerHandle(value);
                if (const auto elementSize = width(value->descriptor->text[1].toLatin1())) {
                    const auto data = value->primitiveArray();
                    scalar<qint32>(data.size() / elementSize);
                    bytes_.append(data);
                } else {
                    scalar<qint32>(value->children.size());
                    for (auto *child : value->children) { object(child, depth + 1); }
                }
                break;
            case Object::Kind::Class:
            case Object::Kind::Enum:
            case Object::Kind::Instance:
                scalar<quint8>(value->kind == Object::Kind::Class ? Class : value->kind == Object::Kind::Enum ? Enum : Instance);
                object(value->descriptor, depth + 1);
                registerHandle(value);
                if (value->kind == Object::Kind::Enum) { object(value->enumName, depth + 1); }
                if (value->kind == Object::Kind::Instance) { fields(*value, value->descriptor, depth); }
                break;
        }
    }

    QByteArray bytes_;
    std::unordered_map<const Object *, quint32> handles_;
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
QByteArrayView Object::primitiveArray() const {
    return arrayBytes.isNull() ? data : QByteArrayView(arrayBytes);
}
Object &Stream::create(Object::Kind kind) {
    auto &object = *objects.emplace_back(std::make_unique<Object>());
    object.kind = kind;
    return object;
}
Stream read(QByteArray bytes) {
    Stream stream{.bytes = std::move(bytes)};
    Parser(stream).run();
    return stream;
}
QByteArray write(const Stream &stream) { return Writer().run(stream); }

} // namespace wp::java
