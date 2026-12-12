#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

// Just enough of the protobuf wire format for the Android TV Remote protocol:
// varints and length-delimited fields, written and read by field number. The
// messages are small and few, so they are built by hand rather than generated.
namespace proto {

class Writer {
public:
    Writer &varint(quint32 field, quint64 value);
    Writer &bytes(quint32 field, const QByteArray &value);
    Writer &string(quint32 field, const QString &value) { return bytes(field, value.toUtf8()); }
    Writer &message(quint32 field, const Writer &value) { return bytes(field, value.data()); }

    const QByteArray &data() const { return m_data; }

private:
    QByteArray m_data;
};

class Message {
public:
    // False when the bytes aren't a well-formed message.
    bool parse(const QByteArray &data);

    bool has(quint32 field) const;
    quint64 varint(quint32 field, quint64 fallback = 0) const;
    QByteArray bytes(quint32 field) const;
    QString string(quint32 field) const { return QString::fromUtf8(bytes(field)); }
    // The nested message in a field; empty when the field is absent or malformed.
    Message message(quint32 field) const;

private:
    struct Field {
        quint32 number;
        quint64 value;
        QByteArray bytes;
    };
    QList<Field> m_fields;
};

void appendVarint(QByteArray *out, quint64 value);

// A message as it goes on the wire: its length as a varint, then the message.
QByteArray frame(const QByteArray &message);

enum class Frame { Incomplete, Complete, Corrupt };

// Moves the first whole frame out of the buffer. The stream arrives in
// arbitrary pieces, so a frame may be split anywhere, its length included.
Frame takeFrame(QByteArray *buffer, QByteArray *message);

} // namespace proto
