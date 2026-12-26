#include "ui/export/ZipWriter.h"

#include <array>

namespace aquatrack::ui {
namespace {

quint32 checksum(const QByteArray& bytes)
{
    static const auto table = [] {
        std::array<quint32, 256> values{};
        for (quint32 at = 0; at < 256; ++at) {
            quint32 value = at;
            for (int bit = 0; bit < 8; ++bit)
                value = value & 1 ? 0xEDB88320U ^ (value >> 1) : value >> 1;
            values[at] = value;
        }
        return values;
    }();
    quint32 value = 0xFFFFFFFFU;
    for (const char byte : bytes)
        value = table[(value ^ quint8(byte)) & 0xFF] ^ (value >> 8);
    return value ^ 0xFFFFFFFFU;
}

void put(QByteArray& to, quint32 value, int bytes)
{
    for (int at = 0; at < bytes; ++at)
        to.append(char(value >> (8 * at) & 0xFF));
}

// qCompress gives a 4-byte length, a 2-byte zlib header, the deflated data
// and a 4-byte checksum; a zip holds the data alone.
QByteArray deflated(const QByteArray& contents)
{
    const auto packed = qCompress(contents, 9);
    return packed.mid(6, packed.size() - 10);
}

}  // namespace

void ZipWriter::add(const QString& name, const QByteArray& contents)
{
    const QByteArray path = name.toUtf8();
    const auto packed = deflated(contents);
    const bool smaller = !contents.isEmpty() && packed.size() < contents.size();
    const QByteArray& data = smaller ? packed : contents;
    const auto offset = quint32(m_files.size());

    QByteArray common;
    put(common, 20, 2);              // version needed
    put(common, 0x0800, 2);          // the name is UTF-8
    put(common, smaller ? 8 : 0, 2);  // deflated, or as it is
    put(common, quint32(m_at.time().hour() << 11 | m_at.time().minute() << 5 | m_at.time().second() / 2), 2);
    put(common, quint32((m_at.date().year() - 1980) << 9 | m_at.date().month() << 5 | m_at.date().day()), 2);
    put(common, checksum(contents), 4);
    put(common, quint32(data.size()), 4);
    put(common, quint32(contents.size()), 4);
    put(common, quint32(path.size()), 2);
    put(common, 0, 2);  // no extra field

    m_files += QByteArrayLiteral("PK\x03\x04") + common + path + data;
    m_directory += QByteArrayLiteral("PK\x01\x02");
    put(m_directory, 20, 2);  // made by
    m_directory += common;
    put(m_directory, 0, 2);  // no comment
    put(m_directory, 0, 2);  // disk
    put(m_directory, 0, 2);  // attributes
    put(m_directory, 0, 4);
    put(m_directory, offset, 4);
    m_directory += path;
    ++m_count;
}

QByteArray ZipWriter::finish()
{
    const auto start = quint32(m_files.size());
    QByteArray end = QByteArrayLiteral("PK\x05\x06");
    put(end, 0, 2);
    put(end, 0, 2);
    put(end, quint32(m_count), 2);
    put(end, quint32(m_count), 2);
    put(end, quint32(m_directory.size()), 4);
    put(end, start, 4);
    put(end, 0, 2);
    return m_files + m_directory + end;
}

}  // namespace aquatrack::ui
