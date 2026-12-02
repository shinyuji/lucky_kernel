#include "captureprotocol.h"
#include <QtEndian>
#include <algorithm>
#include <utility>

namespace CaptureWire {
QByteArray packet(quint32 type, const QByteArray &payload, quint32 sequence) {
    QByteArray bytes(HeaderSize, Qt::Uninitialized);
    qToLittleEndian(type,bytes.data());
    qToLittleEndian(quint32(payload.size()),bytes.data()+4);
    qToLittleEndian(sequence,bytes.data()+8);
    bytes.append(payload);
    return bytes;
}
QByteArray configCommand(quint32 sampleRate, quint32 channelMask) {
    QByteArray payload(8,Qt::Uninitialized);
    qToLittleEndian(sampleRate,payload.data());
    qToLittleEndian(channelMask,payload.data()+4);
    return packet(Config,payload);
}
QString errorDescription(qint32 code) {
    switch(code) {
    case 0: return QStringLiteral("성공");
    case -1: return QStringLiteral("잘못된 수집 설정");
    case -2: return QStringLiteral("현재 상태에서 허용되지 않는 명령");
    case -3: return QStringLiteral("장치를 사용할 수 없거나 장치 처리 실패");
    case -4: return QStringLiteral("장치 정리 실패 · 장치 점검/재부팅 필요");
    case -5: return QStringLiteral("버퍼 오버런");
    case -6: return QStringLiteral("응답 또는 데이터 수신 시간 초과");
    case -7: return QStringLiteral("잘못된 TCP 메시지 형식");
    case -8: return QStringLiteral("DATA 시퀀스 불연속");
    case -9: return QStringLiteral("네트워크 연결 오류");
    default: return QStringLiteral("알 수 없는 오류");
    }
}
void Parser::reset() {
    header_.clear(); payload_={}; checked_=false; type_=sequence_=length_=0;
}
bool Parser::feed(QByteArrayView bytes, const Handler &handler, QString *error) {
    if (error) error->clear();
    qsizetype at=0;
    while (at<bytes.size()) {
        if (header_.size()<HeaderSize) {
            const auto count=std::min(HeaderSize-header_.size(),bytes.size()-at);
            header_.append(bytes.data()+at,count); at+=count;
            if (header_.size()<HeaderSize) break;
        }
        if (!checked_) {
            type_=qFromLittleEndian<quint32>(header_.constData());
            length_=qFromLittleEndian<quint32>(header_.constData()+4);
            sequence_=qFromLittleEndian<quint32>(header_.constData()+8);
            const bool result=type_==ConfigAck || type_==StartAck || type_==StopAck || type_==Error;
            if (!((type_==Data && length_==FrameSize) || (result && length_==4 && sequence_==0))) {
                if (error) *error=QStringLiteral("헤더 오류: type=0x%1, length=%2, sequence=%3")
                    .arg(type_,0,16).arg(length_).arg(sequence_);
                return false;
            }
            checked_=true; payload_.reserve(qsizetype(length_));
        }
        const auto count=std::min(qsizetype(length_)-payload_.size(),bytes.size()-at);
        payload_.append(bytes.data()+at,count); at+=count;
        if (payload_.size()==qsizetype(length_)) {
            Packet completed{type_,sequence_,std::move(payload_)};
            reset();
            if (!handler(std::move(completed))) return false;
        }
    }
    return true;
}
}
