#include "capturedecode.h"
#include <QByteArray>
#include <algorithm>
#include <stdexcept>

struct CaptureDecodeSession::Slot {
    DecoderConfiguration config;
    std::variant<logic::UartDecoder,logic::SpiDecoder,logic::I2cDecoder> decoder;
    std::deque<DecodedEvent> events;
    template<class Config> Slot(const DecoderConfiguration &entry, const Config &config, logic::Sink sink)
        : config(entry), decoder(make(config,std::move(sink))) {}
    static auto make(const logic::UartConfig &c,logic::Sink s) { return logic::UartDecoder(c,std::move(s)); }
    static auto make(const logic::SpiConfig &c,logic::Sink s) { return logic::SpiDecoder(c,std::move(s)); }
    static auto make(const logic::I2cConfig &c,logic::Sink s) { return logic::I2cDecoder(c,std::move(s)); }
};
CaptureDecodeSession::CaptureDecodeSession(const DecodeSettings &settings) {
    if (settings.configurations.size()>8) throw std::invalid_argument("at most eight decoder inputs");
    for (const auto &entry:settings.configurations) {
        const size_t index=slots_.size();
        auto sink=[this,index](const logic::Event &event) {
            auto &slot=*slots_[index];
            if (event.end<=retainFrom_) return;
            if (slot.events.size()>=EventsPerDecoder) { slot.events.pop_front(); ++dropped_; }
            QString direction=slot.config.direction;
            if (const auto *spi=std::get_if<logic::SpiConfig>(&slot.config.config))
                direction=event.channel==spi->mosi?"MOSI":"MISO";
            slot.events.push_back({event,slot.config.groupId,slot.config.groupName,direction});
        };
        std::visit([&](const auto &config) { slots_.push_back(std::make_unique<Slot>(entry,config,sink)); },entry.config);
    }
}
CaptureDecodeSession::~CaptureDecodeSession()=default;
void CaptureDecodeSession::trim() {
    for (auto &slot:slots_)
        while (!slot->events.empty() && slot->events.front().event.end<=retainFrom_) slot->events.pop_front();
}
void CaptureDecodeSession::feed(const QByteArray &samples, quint64 retainFrom) {
    retainFrom_=retainFrom; trim();
    for (auto &slot:slots_) std::visit([&](auto &decoder) {
        decoder.feed(reinterpret_cast<const uint8_t *>(samples.constData()),size_t(samples.size()));
    },slot->decoder);
    trim();
}
void CaptureDecodeSession::finish() {
    for (auto &slot:slots_) std::visit([](auto &decoder) { decoder.finish(); },slot->decoder);
    trim();
}
QVector<DecodedEvent> CaptureDecodeSession::events(quint64 first,quint64 end) const {
    QVector<DecodedEvent> result;
    for (const auto &slot:slots_) for (const auto &event:slot->events)
        if (event.event.end>first && event.event.begin<end) result.append(event);
    std::stable_sort(result.begin(),result.end(),[](const auto &a,const auto &b) {return a.event.begin<b.event.begin;});
    return result;
}
