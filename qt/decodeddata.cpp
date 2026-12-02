#include "decodeddata.h"
#include <algorithm>

QString decodedLabel(const DecodedEvent &decoded, int format) {
    const auto &e=decoded.event;
    if (e.error!=logic::Error::None) {
        switch (e.error) {
        case logic::Error::Parity: return "ERR: parity";
        case logic::Error::Framing: return "ERR: frame";
        case logic::Error::Truncated: return "ERR: partial";
        case logic::Error::UnsupportedAddress: return "ERR: 10-bit address";
        default: return "ERR";
        }
    }
    switch (e.kind) {
    case logic::Kind::Start: return "START";
    case logic::Kind::RepeatedStart: return "RESTART";
    case logic::Kind::Stop: return "STOP";
    case logic::Kind::Ack: return "ACK";
    case logic::Kind::Nack: return "NACK";
    default: break;
    }
    QString value;
    if (format==1) {
        if (e.value>=32 && e.value<=126) value=QString("'%1'").arg(QChar(ushort(e.value)));
        else if (e.value==10) value="\\n";
        else if (e.value==13) value="\\r";
        else if (e.value==9) value="\\t";
    } else if (format==2) value=QString::number(e.value);
    else if (format==3) value="0b"+QString::number(e.value,2).rightJustified(int(e.bits),'0');
    if (value.isEmpty()) value="0x"+QString::number(e.value,16).toUpper().rightJustified(int(std::max(1u,(e.bits+3)/4)),'0');
    if (e.kind==logic::Kind::Address) value="ADDR "+value+(e.read?" R":" W");
    return value;
}
QString decodedDetail(const DecodedEvent &decoded, int format, quint64 rate) {
    const auto &e=decoded.event;
    const QString protocol=e.protocol==logic::Protocol::Uart?"UART":e.protocol==logic::Protocol::Spi?"SPI":"I²C";
    return QString("%1 · %2 %3 · CH%4\n%5\n%6–%7 s · [%8, %9)")
        .arg(decoded.groupName,protocol,decoded.direction).arg(e.channel)
        .arg(decodedLabel(decoded,format))
        .arg(double(e.begin)/double(rate),0,'f',8).arg(double(e.end)/double(rate),0,'f',8)
        .arg(e.begin).arg(e.end);
}
