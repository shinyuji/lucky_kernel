#include "captureclient.h"
#include "captureprotocol.h"
#include "capturedecode.h"
#include <QElapsedTimer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QtEndian>
#include <algorithm>
#include <deque>
#include <utility>

class CaptureWorker : public QObject {
    Q_OBJECT
public:
    explicit CaptureWorker(CaptureTimings timings) : timings_(timings) {}
public slots:
    void initialize() {
        if (socket_) return;
        socket_=new QTcpSocket(this);
        socket_->setReadBufferSize(2*(CaptureWire::FrameSize+CaptureWire::HeaderSize));
        connectionTimer_=timer(timings_.connectMs);
        ackTimer_=timer(timings_.ackMs);
        dataTimer_=timer(timings_.dataMs);
        progressTimer_=new QTimer(this);
        progressTimer_->setInterval(std::max(1,timings_.progressMs));
        connect(connectionTimer_,&QTimer::timeout,this,[this] {
            terminate(-6,QStringLiteral("TCP 연결 시간 초과 (5초)"));
        });
        connect(ackTimer_,&QTimer::timeout,this,[this] {
            recordProblem(-6,QStringLiteral("명령 ACK 대기 시간 초과 · 장치 정리 요청"));
            beginStop();
        });
        connect(dataTimer_,&QTimer::timeout,this,[this] {
            if (state_==CaptureState::Running) {
                recordProblem(-6,QStringLiteral("DATA 수신 무응답 · 장치 정리 요청"));
                beginStop();
            }
        });
        connect(progressTimer_,&QTimer::timeout,this,&CaptureWorker::publishProgress);
        connect(socket_,&QTcpSocket::connected,this,[this] {
            connectionTimer_->stop();
            transition(CaptureState::Idle);
            emit logMessage(QStringLiteral("TCP 연결 성공 · 수집 시작 가능"));
        });
        connect(socket_,&QTcpSocket::readyRead,this,&CaptureWorker::drainSocket);
        connect(socket_,&QTcpSocket::bytesWritten,this,[this](qint64) { flushWrites(); });
        connect(socket_,&QTcpSocket::disconnected,this,[this] {
            if (!aborting_) terminate(-9,QStringLiteral("서버 연결 종료"));
        });
        connect(socket_,&QTcpSocket::errorOccurred,this,[this](QAbstractSocket::SocketError) {
            if (!aborting_) terminate(-9,QStringLiteral("TCP 오류: ")+socket_->errorString());
        });
    }
    void open(const QString &host, quint16 port) {
        initialize();
        if (state_!=CaptureState::Disconnected) return;
        parser_.reset(); pendingWrites_.clear();
        transition(CaptureState::Connecting);
        emit logMessage(QStringLiteral("연결 요청: %1:%2").arg(host).arg(port));
        connectionTimer_->start(); socket_->connectToHost(host,port);
    }
    void disconnectNow() {
        if (!socket_) return;
        emit logMessage(QStringLiteral("연결 해제 요청 · 진행 중인 장치 정리는 서버에서 계속됩니다."));
        closeSocket();
        if (attempt_) { if (!errorCode_) errorCode_=-9; finish(false,-9); }
        transition(CaptureState::Disconnected);
    }
    void start(quint32 sampleRate, quint32 channelMask, DecodeSettings decode) {
        if (state_!=CaptureState::Idle) return;
        if (sampleRate!=10000000 || channelMask!=0xff) {
            emit problem(-1,QStringLiteral("현재 수집은 10MHz / CH0~CH7 전체만 지원합니다."));
            return;
        }
        try {
            decoders_=std::make_unique<CaptureDecodeSession>(decode);
        } catch (const std::exception &e) {
            emit problem(-1,QStringLiteral("디코더 설정 오류: ")+QString::fromUtf8(e.what()));
            return;
        }
        statistics_={}; recent_.clear(); errorCode_=0; started_=false;
        sampleRate_=sampleRate; lastPreviewFrame_=0;
        elapsed_.invalidate(); lastDataMs_=0; attempt_=true;
        configPending_=true; startPending_=stopSent_=keepPendingPacket_=false;
        transition(CaptureState::Configuring);
        emit logMessage(QStringLiteral("TX CONFIG · 10MHz / 0xFF"));
        ackTimer_->start(); send(CaptureWire::configCommand(sampleRate,channelMask));
    }
    void stop() { beginStop(); }
    void acknowledgeStatistics() { progressInFlight_=false; }
    void shutdown() {
        initialize();
        closeSocket();
        attempt_=false; recent_.clear();
    }
signals:
    void stateChanged(CaptureState state);
    void statisticsReady(CaptureStatistics statistics, CapturePreview preview);
    void captureEnded(CaptureSnapshot snapshot);
    void logMessage(QString message);
    void problem(qint32 code, QString message);
private:
    QTimer *timer(int milliseconds) {
        auto *result=new QTimer(this);
        result->setSingleShot(true); result->setInterval(std::max(1,milliseconds));
        return result;
    }
    void transition(CaptureState state) {
        if (state_==state) return;
        state_=state; emit stateChanged(state);
    }
    void recordProblem(qint32 code, const QString &text) {
        if (attempt_ && !errorCode_) errorCode_=code;
        emit problem(code,text);
    }
    void stopTimers() {
        connectionTimer_->stop(); ackTimer_->stop(); dataTimer_->stop(); progressTimer_->stop();
    }
    void closeSocket() {
        stopTimers();
        aborting_=true; socket_->abort(); aborting_=false;
        pendingWrites_.clear(); parser_.reset();
        configPending_=startPending_=stopSent_=keepPendingPacket_=false;
    }
    void terminate(qint32 code, const QString &text) {
        if (state_==CaptureState::Disconnected) return;
        recordProblem(code,text);
        closeSocket();
        transition(CaptureState::Disconnected);
        if (attempt_) finish(false,code);
    }
    void send(const QByteArray &bytes) {
        if (socket_->state()!=QAbstractSocket::ConnectedState) {
            terminate(-9,QStringLiteral("명령을 보낼 TCP 연결이 없습니다.")); return;
        }
        if (pendingWrites_.size()+bytes.size()>64) {
            terminate(-7,QStringLiteral("명령 송신 큐 한도 초과")); return;
        }
        pendingWrites_.append(bytes); flushWrites();
    }
    void flushWrites() {
        if (!socket_ || aborting_ || flushingWrites_) return;
        flushingWrites_=true;
        while (!pendingWrites_.isEmpty() && socket_->state()==QAbstractSocket::ConnectedState) {
            const qint64 accepted=socket_->write(pendingWrites_);
            if (accepted<0) { terminate(-9,QStringLiteral("TCP 명령 송신 실패")); break; }
            if (!accepted) break;
            pendingWrites_.remove(0,accepted);
        }
        flushingWrites_=false;
    }
    void beginStop() {
        if (state_!=CaptureState::Configuring && state_!=CaptureState::Starting && state_!=CaptureState::Running)
            return;
        keepPendingPacket_=parser_.bufferedBytes()>0;
        stopSent_=true;
        ackTimer_->stop(); dataTimer_->stop();
        transition(CaptureState::Stopping);
        emit logMessage(QStringLiteral("TX STOP · 장치 정리 중 (시간제한 없음)"));
        send(CaptureWire::packet(CaptureWire::Stop));
    }
    void updateStatistics() {
        statistics_.elapsedMs=state_==CaptureState::Running && elapsed_.isValid()
            ? elapsed_.elapsed() : lastDataMs_;
        statistics_.bytesPerSecond=statistics_.elapsedMs>0
            ? double(statistics_.bytes)*1000.0/double(statistics_.elapsedMs) : 0;
    }
    void publishProgress() {
        if (progressInFlight_) return; // At most one pending progress event for a blocked GUI.
        updateStatistics();
        CapturePreview preview;
        if (!recent_.empty() && lastPreviewFrame_!=statistics_.frames) {
            preview.samples=recent_.back().right(32768);
            preview.firstSample=statistics_.bytes-quint64(preview.samples.size());
            preview.sampleRate=sampleRate_;
            preview.decoded=decoders_->events(preview.firstSample,statistics_.bytes);
            preview.droppedDecodeEvents=decoders_->droppedEvents();
            lastPreviewFrame_=statistics_.frames;
        }
        progressInFlight_=true; emit statisticsReady(statistics_,std::move(preview));
    }
    void finish(bool acknowledged, qint32 stopResult) {
        if (!attempt_) return;
        attempt_=false; progressTimer_->stop(); updateStatistics();
        CaptureSnapshot snapshot;
        snapshot.statistics=statistics_; snapshot.errorCode=errorCode_;
        snapshot.started=started_; snapshot.stopAcknowledged=acknowledged; snapshot.stopResult=stopResult;
        snapshot.sampleRate=sampleRate_;
        snapshot.recentSamples.reserve(qsizetype(recent_.size())*CaptureWire::FrameSize);
        for (const auto &frame:recent_) snapshot.recentSamples.append(frame);
        snapshot.firstRetainedSample=statistics_.bytes-quint64(snapshot.recentSamples.size());
        decoders_->finish();
        snapshot.decoded=decoders_->events(snapshot.firstRetainedSample,statistics_.bytes);
        snapshot.droppedDecodeEvents=decoders_->droppedEvents();
        emit captureEnded(std::move(snapshot));
    }
    bool protocolFailure(const QString &message) { terminate(-7,message); return false; }
    bool acceptPacket(CaptureWire::Packet &&packet) {
        const bool keep=keepPendingPacket_; keepPendingPacket_=false;
        if (packet.type==CaptureWire::Data) {
            if (state_!=CaptureState::Running && state_!=CaptureState::Stopping)
                return protocolFailure(QStringLiteral("수집 허용 상태 밖에서 DATA 수신"));
            if (state_==CaptureState::Stopping && (!keep || !started_ || errorCode_)) {
                ++statistics_.discardedFrames; statistics_.discardedBytes+=quint64(packet.payload.size());
                return true;
            }
            if (packet.sequence!=statistics_.nextSequence) {
                ++statistics_.discardedFrames; statistics_.discardedBytes+=quint64(packet.payload.size());
                recordProblem(-8,QStringLiteral("DATA sequence 오류: 기대=%1, 수신=%2")
                    .arg(statistics_.nextSequence).arg(packet.sequence));
                beginStop(); return true;
            }
            ++statistics_.nextSequence; ++statistics_.frames;
            statistics_.bytes+=quint64(packet.payload.size());
            decoders_->feed(packet.payload,statistics_.bytes>4*1048576?statistics_.bytes-4*1048576:0);
            lastDataMs_=elapsed_.isValid()?elapsed_.elapsed():0;
            recent_.push_back(std::move(packet.payload));
            while (recent_.size()>4) recent_.pop_front();
            return true;
        }
        const qint32 result=qFromLittleEndian<qint32>(packet.payload.constData());
        if (result>0 || result<-9 || (packet.type==CaptureWire::Error && result==0))
            return protocolFailure(QStringLiteral("ACK/ERROR 결과 코드가 올바르지 않습니다."));
        if (packet.type==CaptureWire::ConfigAck) {
            if (!configPending_) return protocolFailure(QStringLiteral("요청하지 않은 CONFIG_ACK"));
            configPending_=false; ackTimer_->stop();
            emit logMessage(QStringLiteral("RX CONFIG_ACK=%1").arg(result));
            if (state_==CaptureState::Stopping) return true;
            if (result) {
                recordProblem(result,CaptureWire::errorDescription(result));
                transition(CaptureState::Idle); finish(false,result); return true;
            }
            startPending_=true; transition(CaptureState::Starting);
            emit logMessage(QStringLiteral("TX START")); ackTimer_->start();
            send(CaptureWire::packet(CaptureWire::Start));
        } else if (packet.type==CaptureWire::StartAck) {
            if (!startPending_) return protocolFailure(QStringLiteral("요청하지 않은 START_ACK"));
            startPending_=false; ackTimer_->stop();
            emit logMessage(QStringLiteral("RX START_ACK=%1").arg(result));
            if (result==0) started_=true;
            if (state_==CaptureState::Stopping) return true;
            if (result) {
                recordProblem(result,CaptureWire::errorDescription(result));
                transition(result==-4 || result==-6?CaptureState::Error:CaptureState::Idle);
                finish(false,result); return true;
            }
            elapsed_.start(); dataTimer_->start(); progressTimer_->start();
            transition(CaptureState::Running);
        } else if (packet.type==CaptureWire::StopAck) {
            if (!stopSent_ || state_!=CaptureState::Stopping || configPending_ || startPending_)
                return protocolFailure(QStringLiteral("요청/처리 순서가 맞지 않는 STOP_ACK"));
            stopSent_=false; dataTimer_->stop(); ackTimer_->stop();
            emit logMessage(QStringLiteral("RX STOP_ACK=%1").arg(result));
            if (result) recordProblem(result,QStringLiteral("장치 정리 실패 · 재수집 금지 · 점검/재부팅 필요"));
            transition(result==0?CaptureState::Idle:CaptureState::Error);
            finish(true,result);
        } else if (packet.type==CaptureWire::Error) {
            if (!attempt_ || (state_!=CaptureState::Running && state_!=CaptureState::Stopping &&
                state_!=CaptureState::Configuring && state_!=CaptureState::Starting))
                return protocolFailure(QStringLiteral("수집 세션 밖에서 ERROR 수신"));
            recordProblem(result,QStringLiteral("서버 수집 오류: ")+CaptureWire::errorDescription(result));
            beginStop();
        }
        return state_!=CaptureState::Disconnected;
    }
    void drainSocket() {
        if (!socket_ || state_==CaptureState::Disconnected || aborting_) return;
        qsizetype budget=256*1024;
        while (budget>0 && socket_->bytesAvailable()>0 && state_!=CaptureState::Disconnected) {
            const auto bytes=socket_->read(std::min<qint64>(64*1024,budget));
            if (bytes.isEmpty()) break;
            budget-=bytes.size();
            if (state_==CaptureState::Running) dataTimer_->start();
            QString error;
            const bool ok=parser_.feed(QByteArrayView(bytes),[this](CaptureWire::Packet &&packet) {
                return acceptPacket(std::move(packet));
            },&error);
            if (!ok) { if (!error.isEmpty()) terminate(-7,error); return; }
        }
        if (socket_->bytesAvailable()>0 && !readScheduled_) {
            readScheduled_=true;
            QTimer::singleShot(0,this,[this] { readScheduled_=false; drainSocket(); });
        }
    }

    CaptureTimings timings_;
    QTcpSocket *socket_=nullptr;
    QTimer *connectionTimer_=nullptr, *ackTimer_=nullptr, *dataTimer_=nullptr, *progressTimer_=nullptr;
    CaptureWire::Parser parser_;
    CaptureState state_=CaptureState::Disconnected;
    CaptureStatistics statistics_;
    std::deque<QByteArray> recent_;
    std::unique_ptr<CaptureDecodeSession> decoders_;
    QByteArray pendingWrites_;
    QElapsedTimer elapsed_;
    qint64 lastDataMs_=0;
    qint32 errorCode_=0;
    quint64 sampleRate_=10000000, lastPreviewFrame_=0;
    bool attempt_=false, started_=false, configPending_=false, startPending_=false;
    bool stopSent_=false, keepPendingPacket_=false, aborting_=false;
    bool readScheduled_=false, progressInFlight_=false, flushingWrites_=false;
};

CaptureClient::CaptureClient(QObject *parent, CaptureTimings timings)
    : QObject(parent), thread_(new QThread(this)), worker_(new CaptureWorker(timings)) {
    setObjectName("captureClient");
    qRegisterMetaType<CaptureState>(); qRegisterMetaType<CaptureStatistics>(); qRegisterMetaType<CaptureSnapshot>();
    qRegisterMetaType<CapturePreview>();
    qRegisterMetaType<DecodeSettings>();
    worker_->moveToThread(thread_);
    connect(thread_,&QThread::started,worker_,&CaptureWorker::initialize);
    connect(thread_,&QThread::finished,worker_,&QObject::deleteLater);
    connect(this,&CaptureClient::connectRequested,worker_,&CaptureWorker::open);
    connect(this,&CaptureClient::disconnectRequested,worker_,&CaptureWorker::disconnectNow);
    connect(this,&CaptureClient::startRequested,worker_,&CaptureWorker::start);
    connect(this,&CaptureClient::stopRequested,worker_,&CaptureWorker::stop);
    connect(this,&CaptureClient::statisticsConsumed,worker_,&CaptureWorker::acknowledgeStatistics);
    connect(worker_,&CaptureWorker::stateChanged,this,[this](CaptureState state) { state_=state; emit stateChanged(state); });
    connect(worker_,&CaptureWorker::statisticsReady,this,[this](CaptureStatistics statistics, CapturePreview preview) {
        statistics_=statistics; emit statisticsChanged(statistics);
        if (!preview.samples.isEmpty()) emit samplesReady(std::move(preview));
        emit statisticsConsumed();
    });
    connect(worker_,&CaptureWorker::captureEnded,this,[this](CaptureSnapshot snapshot) {
        statistics_=snapshot.statistics; emit statisticsChanged(statistics_); emit captureEnded(std::move(snapshot));
    });
    connect(worker_,&CaptureWorker::logMessage,this,&CaptureClient::logMessage);
    connect(worker_,&CaptureWorker::problem,this,&CaptureClient::problem);
    thread_->setObjectName("CaptureNetworkWorker"); thread_->start();
}
CaptureClient::~CaptureClient() {
    if (thread_->isRunning()) {
        QMetaObject::invokeMethod(worker_,"shutdown",Qt::BlockingQueuedConnection);
        thread_->quit(); thread_->wait();
    }
}
void CaptureClient::connectToServer(const QString &host, quint16 port) { emit connectRequested(host,port); }
void CaptureClient::disconnectFromServer() { emit disconnectRequested(); }
void CaptureClient::startCapture(quint32 rate, quint32 mask, DecodeSettings decode) {
    if (state_!=CaptureState::Idle) return;
    statistics_={}; // Never expose the previous session's counters during a new CONFIG.
    emit statisticsChanged(statistics_);
    emit startRequested(rate,mask,std::move(decode));
}
void CaptureClient::stopCapture() { emit stopRequested(); }

#include "captureclient.moc"
