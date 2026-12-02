#pragma once
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <functional>

namespace CaptureWire {
constexpr qsizetype HeaderSize = 12;
constexpr qsizetype FrameSize = 1048576;
enum Type : quint32 { Config=0x01, Start=0x02, Stop=0x03,
    ConfigAck=0x11, StartAck=0x12, StopAck=0x13, Data=0x21, Error=0x31 };
struct Packet { quint32 type=0, sequence=0; QByteArray payload; };
QByteArray packet(quint32 type, const QByteArray &payload = {}, quint32 sequence = 0);
QByteArray configCommand(quint32 sampleRate, quint32 channelMask);
QString errorDescription(qint32 code);

// At most one header + one validated payload is retained. Arbitrary TCP splits
// and merged packets are handled without allocating from an unchecked length.
class Parser {
public:
    using Handler = std::function<bool(Packet &&)>;
    bool feed(QByteArrayView bytes, const Handler &handler, QString *error);
    void reset();
    qsizetype bufferedBytes() const { return header_.size()+payload_.size(); }
private:
    QByteArray header_, payload_;
    quint32 type_=0, sequence_=0, length_=0;
    bool checked_=false;
};
}
