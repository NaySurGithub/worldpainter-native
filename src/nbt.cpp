#include "nbt.h"

#include <QtEndian>
#include <bit>
#include <stdexcept>
#include <zlib.h>

namespace wp::nbt {
namespace {

[[noreturn]] void malformed() { throw std::runtime_error("Invalid or truncated NBT data."); }

// Java NBT strings use Java's modified UTF-8. Each UTF-16 code unit is encoded independently.
QByteArray modifiedUtf8(QStringView string) {
    QByteArray out;
    for (QChar character : string) {
        const ushort code = character.unicode();
        if (code > 0 && code <= 0x7f) {
            out.push_back(char(code));
        } else if (code <= 0x7ff) {
            out.push_back(char(0xc0 | (code >> 6)));
            out.push_back(char(0x80 | (code & 0x3f)));
        } else {
            out.push_back(char(0xe0 | (code >> 12)));
            out.push_back(char(0x80 | ((code >> 6) & 0x3f)));
            out.push_back(char(0x80 | (code & 0x3f)));
        }
    }
    return out;
}

QString fromModifiedUtf8(QByteArrayView bytes) {
    QString out;
    out.reserve(bytes.size());
    for (qsizetype i = 0; i < bytes.size(); ++i) {
        const auto first = quint8(bytes[i]);
        if (first < 0x80) {
            out.push_back(QChar(first));
            continue;
        }
        if (first >= 0xf0 || first < 0xc0) { return QString::fromUtf8(bytes); }
        const int extras = first < 0xe0 ? 1 : 2;
        ushort value = first & (extras == 1 ? 0x1f : 0x0f);
        for (int extra = 0; extra < extras; ++extra) {
            if (++i >= bytes.size() || (quint8(bytes[i]) & 0xc0) != 0x80) { malformed(); }
            value = (value << 6) | (quint8(bytes[i]) & 0x3f);
        }
        out.push_back(QChar(value));
    }
    return out;
}

class Writer {
public:
    QByteArray data;
    void tag(QStringView name, const Tag &value) {
        scalar(quint8(value.type));
        text(name);
        payload(value);
    }
private:
    template <typename T> void scalar(T value) {
        const auto bits = qToBigEndian(value);
        data.append(reinterpret_cast<const char *>(&bits), sizeof(T));
    }
    void text(QStringView value) {
        const auto bytes = modifiedUtf8(value);
        if (bytes.size() > 65535) { throw std::runtime_error("NBT string exceeds 65,535 encoded bytes."); }
        scalar(quint16(bytes.size()));
        data.append(bytes);
    }
    void payload(const Tag &value) {
        switch (value.type) {
            case Type::Byte: scalar(qint8(value.number)); break;
            case Type::Short: scalar(qint16(value.number)); break;
            case Type::Int: scalar(qint32(value.number)); break;
            case Type::Long: scalar(value.number); break;
            case Type::Float: scalar(std::bit_cast<quint32>(float(value.real))); break;
            case Type::Double: scalar(std::bit_cast<quint64>(value.real)); break;
            case Type::String: text(value.text); break;
            case Type::Bytes: scalar(qint32(value.bytes.size())); data.append(value.bytes); break;
            case Type::Ints:
                scalar(qint32(value.ints.size()));
                for (auto number : value.ints) { scalar(number); }
                break;
            case Type::Longs:
                scalar(qint32(value.longs.size()));
                for (auto number : value.longs) { scalar(number); }
                break;
            case Type::List:
                scalar(quint8(value.element));
                scalar(qint32(value.children.size()));
                for (const auto &child : value.children) { payload(child); }
                break;
            case Type::Compound:
                if (value.keyOrder.isEmpty()) {
                    for (const auto &[name, child] : value.fields) { tag(name, child); }
                } else {
                    for (const auto &name : value.keyOrder) {
                        if (const auto child = value.fields.find(name); child != value.fields.end()) { tag(name, child->second); }
                    }
                    for (const auto &[name, child] : value.fields) {
                        if (!value.keyOrder.contains(name)) { tag(name, child); }
                    }
                }
                scalar(quint8(0));
                break;
            case Type::End: malformed();
        }
    }
};

class Reader {
public:
    explicit Reader(QByteArrayView data) : rest_(data) {}
    Tag root() {
        if (type() != Type::Compound) { malformed(); }
        text();
        return payload(Type::Compound, 0);
    }
private:
    QByteArrayView take(qsizetype size) {
        if (size < 0 || size > rest_.size()) { malformed(); }
        const auto value = rest_.first(size);
        rest_.slice(size);
        return value;
    }
    template <typename T> T scalar() { return qFromBigEndian<T>(take(sizeof(T)).constData()); }
    Type type() {
        const auto code = scalar<quint8>();
        if (code > quint8(Type::Longs)) { malformed(); }
        return Type(code);
    }
    QString text() { return fromModifiedUtf8(take(scalar<quint16>())); }
    qsizetype count(qsizetype elementSize) {
        const auto size = scalar<qint32>();
        if (size < 0 || size > rest_.size() / elementSize) { malformed(); }
        return size;
    }
    Tag payload(Type type, int depth) {
        if (depth > 64 || ++nodes_ > 250000) { malformed(); }
        Tag result;
        result.type = type;
        switch (type) {
            case Type::Byte: result.number = scalar<qint8>(); break;
            case Type::Short: result.number = scalar<qint16>(); break;
            case Type::Int: result.number = scalar<qint32>(); break;
            case Type::Long: result.number = scalar<qint64>(); break;
            case Type::Float: result.real = std::bit_cast<float>(scalar<quint32>()); break;
            case Type::Double: result.real = std::bit_cast<double>(scalar<quint64>()); break;
            case Type::String: result.text = text(); break;
            case Type::Bytes: result.bytes = take(count(1)).toByteArray(); break;
            case Type::Ints: {
                const auto size = count(4);
                result.ints.resize(size);
                for (auto &value : result.ints) { value = scalar<qint32>(); }
                break;
            }
            case Type::Longs: {
                const auto size = count(8);
                result.longs.resize(size);
                for (auto &value : result.longs) { value = scalar<qint64>(); }
                break;
            }
            case Type::List: {
                result.element = this->type();
                const auto size = scalar<qint32>();
                if (size <= 0) { break; }
                if (result.element == Type::End || size > rest_.size() || size > 250000 - nodes_) { malformed(); }
                for (int i = 0; i < size; ++i) { result.children.push_back(payload(result.element, depth + 1)); }
                break;
            }
            case Type::Compound:
                for (auto child = this->type(); child != Type::End; child = this->type()) {
                    auto name = text();
                    if (!result.fields.contains(name)) { result.keyOrder.push_back(name); }
                    result.fields.insert_or_assign(std::move(name), payload(child, depth + 1));
                }
                break;
            case Type::End: malformed();
        }
        return result;
    }
    QByteArrayView rest_;
    int nodes_ = 0;
};
} // namespace

QString javaString(QByteArrayView bytes) { return fromModifiedUtf8(bytes); }
QByteArray javaBytes(QStringView text) { return modifiedUtf8(text); }

const Tag &Tag::get(const QString &key) const {
    static const Tag empty;
    const auto it = fields.find(key);
    return it == fields.end() ? empty : it->second;
}
Tag byte(qint8 number) { return {.type = Type::Byte, .number = number}; }
Tag integer(qint32 number) { return {.type = Type::Int, .number = number}; }
Tag longInt(qint64 number) { return {.type = Type::Long, .number = number}; }
Tag floating(float number) { return {.type = Type::Float, .real = number}; }
Tag decimal(double number) { return {.type = Type::Double, .real = number}; }
Tag string(QString value) { return {.type = Type::String, .text = std::move(value)}; }
Tag compound(Tag::Compound fields) { return {.type = Type::Compound, .fields = std::move(fields)}; }
Tag ordered(std::initializer_list<std::pair<QString, Tag>> fields) {
    Tag result{.type = Type::Compound};
    for (const auto &[name, value] : fields) {
        result.fields.emplace(name, value);
        result.keyOrder.push_back(name);
    }
    return result;
}
Tag list(Type type, Tag::List children) { return {.type = Type::List, .element = type, .children = std::move(children)}; }
Tag longArray(QVector<qint64> values) { return {.type = Type::Longs, .longs = std::move(values)}; }
Tag intArray(QVector<qint32> values) { return {.type = Type::Ints, .ints = std::move(values)}; }

QByteArray write(const Tag &root) {
    Writer writer;
    writer.tag(QStringView{}, root);
    return std::move(writer.data);
}
Tag read(QByteArrayView data) { return Reader(data).root(); }

QByteArray zip(QByteArrayView data, bool gzip, int compression) {
    z_stream stream{};
    if (deflateInit2(&stream, compression, Z_DEFLATED, gzip ? MAX_WBITS + 16 : MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        throw std::runtime_error("Could not initialize zlib compression.");
    }
    gz_header header{};
    if (gzip) {
        header.os = 255;
        deflateSetHeader(&stream, &header);
    }
    QByteArray compressed(qsizetype(deflateBound(&stream, data.size())), Qt::Uninitialized);
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.constData()));
    stream.avail_in = uInt(data.size());
    stream.next_out = reinterpret_cast<Bytef *>(compressed.data());
    stream.avail_out = uInt(compressed.size());
    const int result = deflate(&stream, Z_FINISH);
    compressed.resize(stream.total_out);
    deflateEnd(&stream);
    if (result != Z_STREAM_END) { throw std::runtime_error("Could not compress NBT."); }
    return compressed;
}

QByteArray unzip(QByteArrayView data, qsizetype limit) {
    z_stream stream{};
    if (inflateInit2(&stream, MAX_WBITS + 32) != Z_OK) {
        throw std::runtime_error("Could not initialize zlib decompression.");
    }
    struct Cleanup {
        z_stream &stream;
        ~Cleanup() { inflateEnd(&stream); }
    } cleanup{stream};
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(data.constData()));
    stream.avail_in = uInt(data.size());
    QByteArray output;
    int result;
    do {
        constexpr qsizetype step = 65536;
        const auto head = output.size();
        output.resize(head + step);
        stream.next_out = reinterpret_cast<Bytef *>(output.data() + head);
        stream.avail_out = step;
        result = inflate(&stream, Z_NO_FLUSH);
        output.resize(head + step - stream.avail_out);
        if ((result != Z_OK && result != Z_STREAM_END) || output.size() > limit) {
            throw std::runtime_error("Compressed data is invalid or exceeds the size limit.");
        }
    } while (result != Z_STREAM_END);
    return output;
}

} // namespace wp::nbt
