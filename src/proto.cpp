#include "proto.h"

namespace proto {

namespace {

// The largest message either side sends is a few hundred bytes; a length far
// beyond that means the stream is out of step.
constexpr quint64 maxFrame = 1 << 20;

// Reads a varint at *pos. 0 when it is cut short, -1 when it is malformed,
// 1 when read, with *pos moved past it.
int readVarint(const QByteArray &data, qsizetype *pos, quint64 *value) {
    quint64 result = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (*pos >= data.size())
            return 0;
        const quint8 byte = static_cast<quint8>(data[(*pos)++]);
        result |= static_cast<quint64>(byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            *value = result;
            return 1;
        }
    }
    return -1;
}

} // namespace

void appendVarint(QByteArray *out, quint64 value) {
    while (value >= 0x80) {
        out->append(static_cast<char>((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out->append(static_cast<char>(value));
}

Writer &Writer::varint(quint32 field, quint64 value) {
    appendVarint(&m_data, static_cast<quint64>(field) << 3);
    appendVarint(&m_data, value);
    return *this;
}

Writer &Writer::bytes(quint32 field, const QByteArray &value) {
    appendVarint(&m_data, (static_cast<quint64>(field) << 3) | 2);
    appendVarint(&m_data, static_cast<quint64>(value.size()));
    m_data.append(value);
    return *this;
}

bool Message::parse(const QByteArray &data) {
    m_fields.clear();
    qsizetype pos = 0;
    while (pos < data.size()) {
        quint64 tag = 0;
        if (readVarint(data, &pos, &tag) != 1 || (tag >> 3) == 0 || (tag >> 3) > 0x1fffffff)
            return false;
        Field field{static_cast<quint32>(tag >> 3), 0, {}};
        switch (tag & 7) {
        case 0:
            if (readVarint(data, &pos, &field.value) != 1)
                return false;
            break;
        case 1:
        case 5: {
            // Fixed-width numbers: unused by this protocol, skipped when met.
            const qsizetype width = (tag & 7) == 1 ? 8 : 4;
            if (data.size() - pos < width)
                return false;
            pos += width;
            break;
        }
        case 2: {
            quint64 length = 0;
            if (readVarint(data, &pos, &length) != 1 || length > static_cast<quint64>(data.size() - pos))
                return false;
            field.bytes = data.mid(pos, static_cast<qsizetype>(length));
            pos += static_cast<qsizetype>(length);
            break;
        }
        default:
            return false;
        }
        m_fields.append(field);
    }
    return true;
}

bool Message::has(quint32 number) const {
    for (const Field &field : m_fields)
        if (field.number == number)
            return true;
    return false;
}

// The last occurrence wins, as protobuf has it for a field that isn't repeated.
quint64 Message::varint(quint32 number, quint64 fallback) const {
    for (auto it = m_fields.crbegin(); it != m_fields.crend(); ++it)
        if (it->number == number)
            return it->value;
    return fallback;
}

QByteArray Message::bytes(quint32 number) const {
    for (auto it = m_fields.crbegin(); it != m_fields.crend(); ++it)
        if (it->number == number)
            return it->bytes;
    return {};
}

Message Message::message(quint32 number) const {
    Message nested;
    if (!nested.parse(bytes(number)))
        return {};
    return nested;
}

QByteArray frame(const QByteArray &message) {
    QByteArray framed;
    appendVarint(&framed, static_cast<quint64>(message.size()));
    framed.append(message);
    return framed;
}

Frame takeFrame(QByteArray *buffer, QByteArray *message) {
    qsizetype pos = 0;
    quint64 length = 0;
    const int read = readVarint(*buffer, &pos, &length);
    if (read == 0)
        return Frame::Incomplete;
    if (read < 0 || length > maxFrame)
        return Frame::Corrupt;
    if (static_cast<quint64>(buffer->size() - pos) < length)
        return Frame::Incomplete;
    *message = buffer->mid(pos, static_cast<qsizetype>(length));
    buffer->remove(0, pos + static_cast<qsizetype>(length));
    return Frame::Complete;
}

} // namespace proto
