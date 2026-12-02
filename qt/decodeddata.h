#pragma once
#include <QMetaType>
#include <QString>
#include <QVector>
#include <logic/decoder.h>
#include <variant>

struct DecoderConfiguration {
    QString groupId, groupName, direction;
    std::variant<logic::UartConfig, logic::SpiConfig, logic::I2cConfig> config;
};
struct DecodeSettings {
    QVector<DecoderConfiguration> configurations;
};
struct DecodedEvent {
    logic::Event event;
    QString groupId, groupName, direction;
};
Q_DECLARE_METATYPE(DecodeSettings)

QString decodedLabel(const DecodedEvent &decoded, int valueFormat);
QString decodedDetail(const DecodedEvent &decoded, int valueFormat, quint64 sampleRate);
