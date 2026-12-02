#pragma once
#include "decodeddata.h"
#include <QByteArray>
#include <deque>
#include <memory>
#include <vector>

// Owned by the capture worker. Every accepted sample is fed exactly once.
class CaptureDecodeSession {
public:
    static constexpr size_t EventsPerDecoder=4096;
    explicit CaptureDecodeSession(const DecodeSettings &settings);
    ~CaptureDecodeSession();
    void feed(const QByteArray &samples, quint64 retainFrom);
    void finish();
    QVector<DecodedEvent> events(quint64 first, quint64 end) const;
    quint64 droppedEvents() const { return dropped_; }
private:
    struct Slot;
    std::vector<std::unique_ptr<Slot>> slots_;
    quint64 dropped_=0, retainFrom_=0;
    void trim();
};
