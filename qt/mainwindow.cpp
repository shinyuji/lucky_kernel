#include "mainwindow.h"
#include "captureclient.h"
#include "settingscontroller.h"
#include "waveformwidget.h"
#include "ui_mainwindow.h"

#include <QHostAddress>
#include <QStatusBar>
#include <QVBoxLayout>

MainWindow::MainWindow(QWidget *parent, const QString &preferencesFile)
    : QMainWindow(parent), ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    settings_=new SettingsController(ui,this,preferencesFile);
    capture_=new CaptureClient(this);
    connect(ui->btnToggleSettings,&QPushButton::toggled,ui->groupSettings,&QWidget::setVisible);
    if (!ui->groupWaveform->layout()) new QVBoxLayout(ui->groupWaveform);
    waveform_=new WaveformWidget(ui->groupWaveform);
    ui->groupWaveform->layout()->addWidget(waveform_);
    ui->groupWaveform->layout()->setContentsMargins(0,0,0,0);
    ui->groupWaveform->layout()->setSpacing(0);
    ui->groupResults->layout()->setContentsMargins(0,0,0,0);
    ui->groupResults->layout()->setSpacing(0);
    ui->plainLog->setMaximumBlockCount(2000);

    // Display preferences also apply to the data retained after STOP.
    const auto updateDecodeDisplay=[this] {
        waveform_->setDecodeDisplay(ui->cmbValueFormat->currentIndex(),
                                    ui->chkShowDecodedValues->isChecked());
    };
    connect(ui->cmbValueFormat,&QComboBox::currentIndexChanged,this,updateDecodeDisplay);
    connect(ui->chkShowDecodedValues,&QCheckBox::toggled,this,updateDecodeDisplay);
    updateDecodeDisplay();

    // Initialize the TCP connection values.
    if (ui->editIP->text().trimmed().isEmpty()) ui->editIP->setText("127.0.0.1");
    if (ui->editPort->text().trimmed().isEmpty()) ui->editPort->setText("5000");
    ui->btnCancelCapture->setToolTip(QStringLiteral("STOP을 요청하고 최종 장치 정리 결과를 기다립니다."));
    ui->lblCaptureStatus->setMinimumWidth(90);
    ui->lblCaptureStatus->setMaximumWidth(140);
    ui->lblCaptureStatus->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Preferred);

    connect(ui->btnConnect,&QPushButton::clicked,this,[this] {
        const QString host=ui->editIP->text().trimmed();
        QHostAddress address;
        bool ok=false;
        const auto port=ui->editPort->text().trimmed().toUShort(&ok);
        if (!address.setAddress(host) || address.isNull() || address==QHostAddress::Any || address==QHostAddress::AnyIPv6) {
            appendLog(QStringLiteral("접속할 서버 또는 보드의 유효한 IP 주소를 입력하세요.")); return;
        }
        if (!ok || !port) { appendLog(QStringLiteral("포트는 1~65535 범위로 입력하세요.")); return; }
        capture_->connectToServer(host,port);
    });
    connect(ui->btnDisconnect,&QPushButton::clicked,capture_,&CaptureClient::disconnectFromServer);
    connect(ui->btnCancelCapture,&QPushButton::clicked,capture_,&CaptureClient::stopCapture);
    connect(ui->btnStartCapture,&QPushButton::clicked,this,[this] {
        CaptureSettings snapshot;
        QString error;
        if (!settings_->snapshot(snapshot,&error)) { appendLog(QStringLiteral("수집 설정 오류: ")+error); return; }
        activeSettings_=std::move(snapshot);
        waveform_->setDecodeDisplay(activeSettings_->valueFormat,activeSettings_->showDecodedValues);
        latestStatistics_={}; latestCapture_={}; statisticsLog_.start();
        capture_->startCapture(quint32(activeSettings_->sampleRate),activeSettings_->channelMask,
                               DecodeSettings{activeSettings_->decoderConfigurations()});
    });
    connect(settings_,&SettingsController::settingsChanged,this,&MainWindow::refreshUi);
    connect(capture_,&CaptureClient::stateChanged,this,[this](CaptureState state) {
        if (state==CaptureState::Configuring) { latestStatistics_={}; waveform_->clearSamples(); }
        refreshUi();
    });
    connect(capture_,&CaptureClient::logMessage,this,&MainWindow::appendLog);
    connect(capture_,&CaptureClient::samplesReady,this,[this](CapturePreview preview) {
        waveform_->setSamples(std::move(preview.samples),preview.firstSample,preview.sampleRate,true,
                              std::move(preview.decoded),preview.droppedDecodeEvents);
    });
    connect(capture_,&CaptureClient::problem,this,[this](qint32 code,const QString &message) {
        appendLog(QStringLiteral("[오류 %1] %2").arg(code).arg(message));
    });
    connect(capture_,&CaptureClient::statisticsChanged,this,[this](CaptureStatistics statistics) {
        latestStatistics_=statistics;
        waveform_->setCaptureStatus(statistics.frames,statistics.bytes,capture_->state()==CaptureState::Running);
        const QString detail=statisticsText();
        ui->statusbar->showMessage(detail);
        ui->lblCaptureStatus->setToolTip(detail);
        if (capture_->state()==CaptureState::Running || capture_->state()==CaptureState::Stopping) {
            refreshUi();
            if (!statisticsLog_.isValid() || statisticsLog_.elapsed()>=1000) {
                appendLog(QStringLiteral("[수신] ")+detail); statisticsLog_.start();
            }
        }
    });
    connect(capture_,&CaptureClient::captureEnded,this,[this](CaptureSnapshot snapshot) {
        latestCapture_=std::move(snapshot);
        latestStatistics_=latestCapture_.statistics;
        waveform_->setSamples(latestCapture_.recentSamples,latestCapture_.firstRetainedSample,latestCapture_.sampleRate,false,
                              latestCapture_.decoded,latestCapture_.droppedDecodeEvents);
        waveform_->setCaptureStatus(latestStatistics_.frames,latestStatistics_.bytes,false);
        QString status;
        if (latestCapture_.stopAcknowledged && latestCapture_.stopResult==0)
            status=latestCapture_.errorCode ? QStringLiteral("정지 완료 · 수집 오류") : QStringLiteral("정지 완료");
        else if (latestCapture_.stopAcknowledged) status=QStringLiteral("정지 실패 · 점검 필요");
        else status=latestCapture_.started?QStringLiteral("수집 중단"):QStringLiteral("시작 실패");
        ui->lblCaptureStatus->setText(status);
        ui->lblCaptureStatus->setToolTip(statisticsText());
        ui->statusbar->showMessage(statisticsText());
        appendLog(QStringLiteral("%1 · %2 · 최근 샘플 %3 MiB 보관")
            .arg(status,statisticsText()).arg(double(latestCapture_.recentSamples.size())/1048576.0,0,'f',1));
    });
    refreshUi();
}

MainWindow::~MainWindow()
{
    delete capture_; // Finish network work before deleting the widgets.
    delete ui;
}
void MainWindow::appendLog(const QString &message) { ui->plainLog->appendPlainText(message); }

QString MainWindow::statisticsText() const {
    return QStringLiteral("%1프레임 · %2 MiB · 평균 %3 MB/s · 폐기 %4프레임")
        .arg(latestStatistics_.frames)
        .arg(double(latestStatistics_.bytes)/1048576.0,0,'f',2)
        .arg(latestStatistics_.bytesPerSecond/1000000.0,0,'f',2)
        .arg(latestStatistics_.discardedFrames);
}
void MainWindow::refreshUi() {
    const auto state=capture_->state();
    const bool disconnected=state==CaptureState::Disconnected;
    const bool connecting=state==CaptureState::Connecting;
    const bool busy=state==CaptureState::Configuring || state==CaptureState::Starting ||
        state==CaptureState::Running || state==CaptureState::Stopping;
    ui->btnConnect->setEnabled(disconnected);
    ui->editIP->setEnabled(disconnected); ui->editPort->setEnabled(disconnected); ui->cmbMode->setEnabled(disconnected);
    ui->btnDisconnect->setEnabled(!disconnected);
    ui->lblConnectionStatus->setText(disconnected?QStringLiteral("연결 안 됨"):
        connecting?QStringLiteral("연결 중"):QStringLiteral("연결됨"));
    CaptureSettings settings;
    const bool valid=settings_->snapshot(settings);
    ui->btnStartCapture->setEnabled(state==CaptureState::Idle && valid);
    ui->btnCancelCapture->setEnabled(state==CaptureState::Configuring || state==CaptureState::Starting || state==CaptureState::Running);
    ui->groupSettings->setEnabled(!busy);
    switch (state) {
    case CaptureState::Disconnected: ui->lblCaptureStatus->setText(QStringLiteral("대기")); break;
    case CaptureState::Connecting: ui->lblCaptureStatus->setText(QStringLiteral("연결 중")); break;
    case CaptureState::Idle: ui->lblCaptureStatus->setText(QStringLiteral("수집 대기")); break;
    case CaptureState::Configuring: ui->lblCaptureStatus->setText(QStringLiteral("설정 중")); break;
    case CaptureState::Starting: ui->lblCaptureStatus->setText(QStringLiteral("시작 중")); break;
    case CaptureState::Running: ui->lblCaptureStatus->setText(QStringLiteral("수집 중")); break;
    case CaptureState::Stopping: ui->lblCaptureStatus->setText(QStringLiteral("장치 정리 중")); break;
    case CaptureState::Error: ui->lblCaptureStatus->setText(QStringLiteral("오류 · 재수집 금지")); break;
    }
    if (state==CaptureState::Stopping)
        ui->lblCaptureStatus->setToolTip(QStringLiteral("STOP_ACK 대기에는 시간제한이 없습니다. 연결 해제는 가능합니다.\n")+statisticsText());
}
