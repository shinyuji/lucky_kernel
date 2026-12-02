#pragma once
#include <QByteArray>
#include <QObject>
#include "decodeddata.h"

class QThread;
class CaptureWorker;
enum class CaptureState { Disconnected, Connecting, Idle, Configuring, Starting, Running, Stopping, Error };
struct CaptureTimings { int connectMs=5000, ackMs=3000, dataMs=3000, progressMs=250; };
struct CaptureStatistics {
    quint64 frames=0, bytes=0, discardedFrames=0, discardedBytes=0;
    quint32 nextSequence=0;
    qint64 elapsedMs=0;
    double bytesPerSecond=0;
};
struct CaptureSnapshot {
    CaptureStatistics statistics;
    QByteArray recentSamples; // Last <=4MiB only; never a whole-session archive.
    quint64 firstRetainedSample=0;
    qint32 errorCode=0, stopResult=0;
    bool started=false, stopAcknowledged=false;
    quint64 sampleRate=10000000;
    QVector<DecodedEvent> decoded;
    quint64 droppedDecodeEvents=0;
};
struct CapturePreview {
    QByteArray samples; // At most 32KiB, coalesced with the progress update.
    quint64 firstSample=0, sampleRate=10000000;
    QVector<DecodedEvent> decoded;
    quint64 droppedDecodeEvents=0;
};
Q_DECLARE_METATYPE(CaptureState)
Q_DECLARE_METATYPE(CaptureStatistics)
Q_DECLARE_METATYPE(CaptureSnapshot)
Q_DECLARE_METATYPE(CapturePreview)

// GUI-thread facade. QTcpSocket, framing, timers and recent samples are owned
// exclusively by the worker thread. No per-frame payloads are queued to the GUI.
class CaptureClient : public QObject {
    Q_OBJECT
public:
    explicit CaptureClient(QObject *parent=nullptr, CaptureTimings timings={});
    ~CaptureClient() override;
    CaptureState state() const { return state_; }
    CaptureStatistics statistics() const { return statistics_; }
public slots:
    void connectToServer(const QString &host, quint16 port);
    void disconnectFromServer();
    void startCapture(quint32 sampleRate=10000000, quint32 channelMask=0xff, DecodeSettings decode={});
    void stopCapture();
signals:
    void stateChanged(CaptureState state);
    void statisticsChanged(CaptureStatistics statistics);
    void captureEnded(CaptureSnapshot snapshot);
    void samplesReady(CapturePreview preview);
    void logMessage(QString message);
    void problem(qint32 code, QString message);
    void connectRequested(QString host, quint16 port);
    void disconnectRequested();
    void startRequested(quint32 sampleRate, quint32 channelMask, DecodeSettings decode);
    void stopRequested();
    void statisticsConsumed();
private:
    QThread *thread_;
    CaptureWorker *worker_;
    CaptureState state_=CaptureState::Disconnected;
    CaptureStatistics statistics_;
};
