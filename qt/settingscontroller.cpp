#include "settingscontroller.h"
#include "ui_mainwindow.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <exception>
#include <type_traits>

namespace {
QString protocolName(int protocol) {
    return QStringList{"UART", "SPI", "I²C"}.value(protocol);
}
QFormLayout *form(QWidget *parent) {
    auto *layout = new QFormLayout(parent);
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
    layout->setContentsMargins(6, 6, 6, 6);
    return layout;
}
QVBoxLayout *scrollContent(QWidget *page, QWidget *content) {
    auto *outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    outer->addWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(4, 4, 4, 4);
    return layout;
}
void channels(QComboBox *combo, bool optional) {
    combo->clear();
    if (optional) combo->addItem(QStringLiteral("미사용"), -1);
    for (int ch = 0; ch < 8; ++ch) combo->addItem(QString("CH%1").arg(ch), ch);
}
int channel(QComboBox *combo) { return combo->currentData().toInt(); }
void setChannel(QComboBox *combo, int value) {
    combo->setCurrentIndex(combo->findData(value));
}
QVector<int> usedChannels(const ProtocolGroupSettings &g) {
    if (g.protocol == 0) return {g.uartRx, g.uartTx};
    if (g.protocol == 1) return {int(g.spi.clock), g.spi.mosi, g.spi.miso, g.spi.cs};
    return {int(g.i2c.sda), int(g.i2c.scl)};
}
}

QVector<DecoderConfiguration> CaptureSettings::decoderConfigurations() const {
    QVector<DecoderConfiguration> out;
    for (const auto &g : groups) {
        if (g.protocol == 0) {
            auto append = [&](int ch, const QString &direction) {
                if (ch < 0) return;
                auto config = g.uart;
                config.channel = unsigned(ch);
                config.sampleRate = sampleRate;
                out.push_back({g.id, g.name, direction, config});
            };
            append(g.uartRx, "RX");
            append(g.uartTx, "TX");
        } else if (g.protocol == 1) out.push_back({g.id, g.name, "", g.spi});
        else if (g.protocol == 2) out.push_back({g.id, g.name, "", g.i2c});
    }
    return out;
}

SettingsController::SettingsController(Ui::MainWindow *ui, QObject *parent,
                                       const QString &settingsFile)
    : QObject(parent), ui_(ui), settingsFile_(settingsFile) {
    setObjectName("settingsController");
    if (settingsFile_.isEmpty()) {
        settingsFile_ = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                        + "/protocol-settings.json";
    }
    arrangeWidgets();
    initializeChoices();
    connectWidgets();
    QString error;
    if (!QFileInfo::exists(settingsFile_)) {
        addGroup(0);
    } else if (!loadPreferences(&error)) {
        addGroup(0);
        ui_->plainLog->appendPlainText(QStringLiteral("설정 불러오기 실패: ") + error);
        // Do not overwrite an unreadable file automatically.
    }
    ui_->tabWidget->setCurrentWidget(ui_->tabProtocol);
    ui_->plainLog->setMaximumBlockCount(2000);
    updateStatus();
}

void SettingsController::arrangeWidgets() {
    // Reuse the widgets drawn in Designer; only replace absolute positioning.
    ui_->groupSettings->setMaximumWidth(360);
    ui_->groupSettings->setMinimumWidth(300);
    ui_->groupSettings->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    ui_->horizontalLayout_3->setStretch(0, 1);
    ui_->horizontalLayout_3->setStretch(1, 0);
    auto *outer = new QVBoxLayout(ui_->groupSettings);
    outer->setContentsMargins(4, 4, 4, 4);
    outer->addWidget(ui_->tabWidget);
    status_ = new QLabel(ui_->groupSettings);
    status_->setObjectName("lblSettingsStatus");
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    outer->addWidget(status_);
    saveButton_ = new QPushButton(QStringLiteral("설정 저장"), ui_->groupSettings);
    saveButton_->setObjectName("btnSaveSettings");
    saveButton_->setToolTip(QStringLiteral("그룹과 표시 설정을 저장합니다. 수집을 시작하지 않습니다."));
    outer->addWidget(saveButton_);

    auto *capture = new QVBoxLayout(ui_->tabCapture);
    auto *captureForm = new QFormLayout;
    captureForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    captureForm->addRow(ui_->label, ui_->cmbSampleRate);
    captureForm->addRow(QStringLiteral("수집 채널"), new QLabel("CH0~CH7 (0xFF)", ui_->tabCapture));
    captureForm->addRow(QStringLiteral("수집 방식"), new QLabel(QStringLiteral("STOP까지 연속 수집"), ui_->tabCapture));
    capture->addLayout(captureForm);
    auto *captureNote = new QLabel(QStringLiteral("현재 장치 규격은 10MHz·8채널입니다. "
        "통신 설정은 Qt 디코딩에 적용됩니다."), ui_->tabCapture);
    captureNote->setWordWrap(true);
    capture->addWidget(captureNote);
    capture->addStretch();

    auto *protocol = new QVBoxLayout(ui_->tabProtocol);
    protocol->setContentsMargins(4, 4, 4, 4);
    ui_->listProtocolGroups->setMinimumHeight(64);
    ui_->listProtocolGroups->setMaximumHeight(104);
    protocol->addWidget(ui_->listProtocolGroups);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(ui_->btnAddGroup);
    buttons->addWidget(ui_->btnRemoveGroup);
    protocol->addLayout(buttons);

    auto *editorContent = new QWidget;
    // Put the whole editor in a scroll area so the SPI form fits smaller windows.
    auto *editorScroll = new QScrollArea(ui_->tabProtocol);
    editorScroll->setWidgetResizable(true);
    editorScroll->setFrameShape(QFrame::NoFrame);
    editorScroll->setWidget(editorContent);
    auto *editor = new QVBoxLayout(editorContent);
    editor->setContentsMargins(0, 0, 0, 0);
    auto *identity = new QFormLayout;
    identity->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    identity->setRowWrapPolicy(QFormLayout::WrapLongRows);
    identity->addRow(ui_->label_2, ui_->editGroupName);
    identity->addRow(ui_->label_3, ui_->cmbProtocolType);
    editor->addLayout(identity);
    editor->addWidget(ui_->stackedWidget);
    editor->addStretch();
    protocol->addWidget(editorScroll, 1);

    ui_->uart->setObjectName("pageUart");
    ui_->I2C->setObjectName("pageSpi"); // Designer's page names were swapped.
    ui_->SPI->setObjectName("pageI2c");
    auto *uart = form(ui_->uart);
    uart->addRow(ui_->label_4, ui_->cmbUartRx);
    uart->addRow(ui_->label_5, ui_->cmbUartTx);
    ui_->label_6->setText("Baud rate");
    uart->addRow(ui_->label_6, ui_->spinUartBaud);
    ui_->label_7->setText(QStringLiteral("데이터 비트"));
    uart->addRow(ui_->label_7, ui_->cmbUartDataBits);
    uart->addRow(ui_->label_8, ui_->cmbUartParity);
    ui_->label_9->setText("Stop bit");
    uart->addRow(ui_->label_9, ui_->cmbUartStopBits);
    uart->addRow(ui_->label_10, ui_->chkUartInvert);

    auto *spi = form(ui_->I2C);
    spi->addRow(ui_->label_11, ui_->cmbSpiClk);
    spi->addRow(ui_->label_12, ui_->cmbSpiMosi);
    spi->addRow(ui_->label_13, ui_->cmbSpiMiso);
    spi->addRow(ui_->label_14, ui_->cmbSpiCs);
    spi->addRow(QStringLiteral("CS 활성 레벨"), ui_->cmbSpiCsLevel);
    spi->addRow(ui_->label_15, ui_->cmbSpiCpol);
    spi->addRow(ui_->label_16, ui_->cmbSpiCpha);
    spi->addRow(ui_->label_17, ui_->cmbSpiBitOrder);
    spi->addRow(ui_->label_18, ui_->spinSpiWordBits);
    auto *spiNote = new QLabel(QStringLiteral("CS 미사용: 첫 유효 클록 엣지부터 워드로 묶습니다. "
        "통신 중간부터 수집하면 워드 경계가 어긋날 수 있습니다."), ui_->I2C);
    spiNote->setWordWrap(true);
    spi->addRow(spiNote);

    auto *i2c = form(ui_->SPI);
    i2c->addRow(ui_->label_19, ui_->cmbI2cSda);
    i2c->addRow(ui_->label_20, ui_->cmbI2cScl);
    i2c->addRow(ui_->label_21, ui_->lblI2cSupport);

    auto *displayContent = new QWidget;
    auto *display = scrollContent(ui_->tabDisplay, displayContent);
    auto *displayForm = new QFormLayout;
    displayForm->addRow(ui_->label_22, ui_->cmbValueFormat);
    display->addLayout(displayForm);
    display->addWidget(ui_->chkShowDecodedValues);
    display->addStretch();
}

void SettingsController::initializeChoices() {
    ui_->cmbSampleRate->clear();
    ui_->cmbSampleRate->addItem("10 MHz", 10000000);
    channels(ui_->cmbUartRx, true);
    channels(ui_->cmbUartTx, true);
    channels(ui_->cmbSpiClk, false);
    channels(ui_->cmbSpiMosi, true);
    channels(ui_->cmbSpiMiso, true);
    channels(ui_->cmbSpiCs, true);
    channels(ui_->cmbI2cSda, false);
    channels(ui_->cmbI2cScl, false);
    ui_->spinUartBaud->setRange(1, 2500000);
    ui_->spinUartBaud->setValue(115200);
    ui_->cmbUartDataBits->setCurrentText("8");
    ui_->cmbUartStopBits->setCurrentText("1");
    ui_->spinSpiWordBits->setRange(1, 32);
    ui_->spinSpiWordBits->setValue(8);
    ui_->chkShowDecodedValues->setChecked(true);
}

void SettingsController::connectWidgets() {
    auto *menu = new QMenu(ui_->btnAddGroup);
    const QStringList actionNames{"actionAddUartGroup", "actionAddSpiGroup", "actionAddI2cGroup"};
    for (int protocol = 0; protocol < 3; ++protocol) {
        auto *action = menu->addAction(protocolName(protocol));
        action->setObjectName(actionNames[protocol]);
        connect(action, &QAction::triggered, this, [this, protocol] { addGroup(protocol); });
    }
    ui_->btnAddGroup->setMenu(menu);
    connect(ui_->btnRemoveGroup, &QPushButton::clicked, this, [this] {
        if (selected_ < 0) return;
        const int row = selected_;
        groups_.removeAt(row);
        selected_ = -1;
        {
            QSignalBlocker blocker(ui_->listProtocolGroups);
            delete ui_->listProtocolGroups->takeItem(row);
            ui_->listProtocolGroups->setCurrentRow(-1);
        }
        const int next = groups_.isEmpty() ? -1 : std::min(row, int(groups_.size()) - 1);
        ui_->listProtocolGroups->setCurrentRow(next);
        if (next < 0) showGroup(-1);
        markChanged();
    });
    connect(ui_->listProtocolGroups, &QListWidget::currentRowChanged,
            this, &SettingsController::showGroup);
    connect(ui_->editGroupName, &QLineEdit::textChanged, this, [this] { readEditor(); });
    for (auto *combo : {ui_->cmbProtocolType, ui_->cmbUartRx, ui_->cmbUartTx,
                       ui_->cmbUartDataBits, ui_->cmbUartParity, ui_->cmbUartStopBits,
                       ui_->cmbSpiClk, ui_->cmbSpiMosi, ui_->cmbSpiMiso, ui_->cmbSpiCs,
                       ui_->cmbSpiCsLevel, ui_->cmbSpiCpol, ui_->cmbSpiCpha,
                       ui_->cmbSpiBitOrder, ui_->cmbI2cSda, ui_->cmbI2cScl}) {
        connect(combo, &QComboBox::currentIndexChanged, this, [this] { readEditor(); });
    }
    for (auto *spin : {ui_->spinUartBaud, ui_->spinSpiWordBits})
        connect(spin, &QSpinBox::valueChanged, this, [this] { readEditor(); });
    connect(ui_->chkUartInvert, &QCheckBox::toggled, this, [this] { readEditor(); });
    connect(ui_->cmbValueFormat, &QComboBox::currentIndexChanged, this, [this] { markChanged(); });
    connect(ui_->chkShowDecodedValues, &QCheckBox::toggled, this, [this] { markChanged(); });
    connect(saveButton_, &QPushButton::clicked, this, [this] {
        QString error;
        if (!savePreferences(&error)) {
            status_->setText(error);
            status_->setStyleSheet("color: #b42318;");
            ui_->plainLog->appendPlainText(QStringLiteral("설정 저장 실패: ") + error);
        } else {
            ui_->plainLog->appendPlainText(QStringLiteral("설정 저장 완료: ")
                                           + QDir::toNativeSeparators(settingsFile_));
        }
    });
}

void SettingsController::addGroup(int protocol) {
    if (protocol < 0 || protocol > 2) return;
    ProtocolGroupSettings group;
    group.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    group.protocol = protocol;
    int number = 1;
    for (;;) {
        group.name = protocolName(protocol) + " " + QString::number(number++);
        if (std::none_of(groups_.cbegin(), groups_.cend(), [&](const auto &g) {
                return g.name == group.name;
            })) break;
    }
    bool occupied[8] = {};
    for (const auto &g : groups_) for (int ch : usedChannels(g))
        if (ch >= 0 && ch < 8) occupied[ch] = true;
    auto freeChannel = [&]() {
        for (int ch = 0; ch < 8; ++ch) if (!occupied[ch]) { occupied[ch] = true; return ch; }
        return -1;
    };
    if (protocol == 0) {
        group.uartRx = freeChannel();
        group.uartTx = -1;
        if (groups_.isEmpty()) group.uartTx = 2;
    } else if (protocol == 1) {
        group.spi.clock = unsigned(std::max(0, freeChannel()));
        group.spi.mosi = freeChannel();
        group.spi.miso = group.spi.cs = -1;
    } else {
        group.i2c.sda = unsigned(std::max(0, freeChannel()));
        group.i2c.scl = unsigned(std::max(0, freeChannel()));
    }
    groups_.push_back(group);
    ui_->listProtocolGroups->addItem("");
    refreshGroupNames();
    ui_->listProtocolGroups->setCurrentRow(int(groups_.size()) - 1);
    markChanged();
}

void SettingsController::readEditor() {
    if (loading_ || selected_ < 0 || selected_ >= groups_.size()) return;
    auto &g = groups_[selected_];
    g.name = ui_->editGroupName->text().trimmed();
    g.protocol = ui_->cmbProtocolType->currentIndex();
    ui_->stackedWidget->setCurrentIndex(g.protocol);
    g.uartRx = channel(ui_->cmbUartRx);
    g.uartTx = channel(ui_->cmbUartTx);
    g.uart.baud = unsigned(ui_->spinUartBaud->value());
    g.uart.dataBits = ui_->cmbUartDataBits->currentText().toUInt();
    g.uart.parity = static_cast<logic::Parity>(ui_->cmbUartParity->currentIndex());
    g.uart.stopBits = ui_->cmbUartStopBits->currentText().toDouble();
    g.uart.inverted = ui_->chkUartInvert->isChecked();
    g.spi.clock = unsigned(channel(ui_->cmbSpiClk));
    g.spi.mosi = channel(ui_->cmbSpiMosi);
    g.spi.miso = channel(ui_->cmbSpiMiso);
    g.spi.cs = channel(ui_->cmbSpiCs);
    g.spi.csActiveHigh = ui_->cmbSpiCsLevel->currentIndex() == 1;
    g.spi.cpol = ui_->cmbSpiCpol->currentIndex() == 1;
    g.spi.cpha = ui_->cmbSpiCpha->currentIndex() == 1;
    g.spi.lsbFirst = ui_->cmbSpiBitOrder->currentIndex() == 1;
    g.spi.wordBits = unsigned(ui_->spinSpiWordBits->value());
    g.i2c.sda = unsigned(channel(ui_->cmbI2cSda));
    g.i2c.scl = unsigned(channel(ui_->cmbI2cScl));
    ui_->cmbSpiCsLevel->setEnabled(g.spi.cs >= 0);
    refreshGroupNames();
    markChanged();
}

void SettingsController::showGroup(int row) {
    loading_ = true;
    selected_ = row;
    const bool selected = row >= 0 && row < groups_.size();
    ui_->editGroupName->setEnabled(selected);
    ui_->cmbProtocolType->setEnabled(selected);
    ui_->stackedWidget->setEnabled(selected);
    ui_->btnRemoveGroup->setEnabled(selected);
    if (selected) {
        const auto &g = groups_[row];
        ui_->editGroupName->setText(g.name);
        ui_->cmbProtocolType->setCurrentIndex(g.protocol);
        ui_->stackedWidget->setCurrentIndex(g.protocol);
        setChannel(ui_->cmbUartRx, g.uartRx);
        setChannel(ui_->cmbUartTx, g.uartTx);
        ui_->spinUartBaud->setValue(int(g.uart.baud));
        ui_->cmbUartDataBits->setCurrentText(QString::number(g.uart.dataBits));
        ui_->cmbUartParity->setCurrentIndex(int(g.uart.parity));
        ui_->cmbUartStopBits->setCurrentText(QString::number(g.uart.stopBits));
        ui_->chkUartInvert->setChecked(g.uart.inverted);
        setChannel(ui_->cmbSpiClk, int(g.spi.clock));
        setChannel(ui_->cmbSpiMosi, g.spi.mosi);
        setChannel(ui_->cmbSpiMiso, g.spi.miso);
        setChannel(ui_->cmbSpiCs, g.spi.cs);
        ui_->cmbSpiCsLevel->setCurrentIndex(g.spi.csActiveHigh ? 1 : 0);
        ui_->cmbSpiCsLevel->setEnabled(g.spi.cs >= 0);
        ui_->cmbSpiCpol->setCurrentIndex(g.spi.cpol ? 1 : 0);
        ui_->cmbSpiCpha->setCurrentIndex(g.spi.cpha ? 1 : 0);
        ui_->cmbSpiBitOrder->setCurrentIndex(g.spi.lsbFirst ? 1 : 0);
        ui_->spinSpiWordBits->setValue(int(g.spi.wordBits));
        setChannel(ui_->cmbI2cSda, int(g.i2c.sda));
        setChannel(ui_->cmbI2cScl, int(g.i2c.scl));
    } else ui_->editGroupName->clear();
    loading_ = false;
    updateStatus();
}

void SettingsController::refreshGroupNames() {
    for (int i = 0; i < groups_.size(); ++i) {
        auto *item = ui_->listProtocolGroups->item(i);
        const auto &g = groups_[i];
        item->setText((g.name.isEmpty() ? QStringLiteral("이름 없음") : g.name)
                      + " (" + protocolName(g.protocol) + ")");
        item->setData(Qt::UserRole, g.id);
    }
}

CaptureSettings SettingsController::currentSettings() const {
    CaptureSettings settings;
    settings.groups = groups_;
    settings.valueFormat = ui_->cmbValueFormat->currentIndex();
    settings.showDecodedValues = ui_->chkShowDecodedValues->isChecked();
    return settings;
}

QStringList SettingsController::validationErrors(const CaptureSettings &settings) const {
    QStringList errors;
    QString owners[8];
    QStringList names;
    for (const auto &g : settings.groups) {
        const QString label = g.name.isEmpty() ? QStringLiteral("이름 없는 그룹") : g.name;
        if (g.name.isEmpty()) errors << QStringLiteral("그룹 이름을 입력하세요.");
        else if (names.contains(g.name, Qt::CaseInsensitive))
            errors << QStringLiteral("그룹 이름 중복: %1").arg(g.name);
        names << g.name;
        if (g.protocol < 0 || g.protocol > 2) {
            errors << label + QStringLiteral(": 통신 종류를 선택하세요.");
            continue;
        }
        if (g.protocol == 0 && g.uartRx < 0 && g.uartTx < 0)
            errors << label + QStringLiteral(": RX 또는 TX 채널이 필요합니다.");
        if (g.protocol == 1 && g.spi.mosi < 0 && g.spi.miso < 0)
            errors << label + QStringLiteral(": MOSI 또는 MISO 채널이 필요합니다.");
        for (int ch : usedChannels(g)) {
            if (ch == -1) continue;
            if (ch < 0 || ch > 7) errors << label + QStringLiteral(": CH0~CH7만 사용할 수 있습니다.");
            else if (!owners[ch].isEmpty())
                errors << QStringLiteral("CH%1 중복: %2 / %3").arg(ch).arg(owners[ch], label);
            else owners[ch] = label;
        }
        if (g.protocol == 0) {
            if (g.uart.parity < logic::Parity::None || g.uart.parity > logic::Parity::Space)
                errors << label + QStringLiteral(": 패리티 설정이 올바르지 않습니다.");
            if (!g.uart.baud || settings.sampleRate / g.uart.baud < 4)
                errors << label + QStringLiteral(": 비트당 최소 4개 샘플이 필요합니다.");
            if (g.uart.dataBits < 5 || g.uart.dataBits > 9 ||
                (g.uart.stopBits != 1 && g.uart.stopBits != 1.5 && g.uart.stopBits != 2))
                errors << label + QStringLiteral(": UART 비트 설정이 올바르지 않습니다.");
        }
    }
    // Use the actual decoder constructors to validate the exported configurations.
    if (errors.isEmpty()) {
        for (const auto &entry : settings.decoderConfigurations()) {
            try {
                std::visit([](const auto &config) {
                    using T = std::decay_t<decltype(config)>;
                    auto sink = [](const logic::Event &) {};
                    if constexpr (std::is_same_v<T, logic::UartConfig>) { logic::UartDecoder d(config, sink); }
                    else if constexpr (std::is_same_v<T, logic::SpiConfig>) { logic::SpiDecoder d(config, sink); }
                    else { logic::I2cDecoder d(config, sink); }
                }, entry.config);
            } catch (const std::exception &e) {
                errors << entry.groupName + ": " + QString::fromUtf8(e.what());
            }
        }
    }
    errors.removeDuplicates();
    return errors;
}

bool SettingsController::snapshot(CaptureSettings &result, QString *error) const {
    auto settings = currentSettings();
    const auto errors = validationErrors(settings);
    if (!errors.isEmpty()) {
        if (error) *error = errors.join('\n');
        return false;
    }
    result = settings;
    if (error) error->clear();
    return true;
}

void SettingsController::markChanged() {
    if (loading_) return;
    dirty_ = true;
    updateStatus();
    emit settingsChanged();
}

void SettingsController::updateStatus() {
    const auto errors = validationErrors(currentSettings());
    if (!errors.isEmpty()) {
        status_->setText(errors.join('\n'));
        status_->setStyleSheet("color: #b42318;");
    } else {
        status_->setText(groups_.isEmpty()
            ? QStringLiteral("통신 그룹 없음: 디코딩 없이 수집할 설정입니다.")
            : QStringLiteral("설정 확인 완료 · %1개 그룹").arg(groups_.size()));
        if (dirty_) status_->setText(status_->text() + QStringLiteral("\n변경 사항은 ‘설정 저장’을 눌러 보관하세요."));
        else status_->setText(status_->text() + QStringLiteral("\n저장된 설정입니다."));
        status_->setStyleSheet("color: #25633b;");
    }
    status_->setToolTip(QDir::toNativeSeparators(settingsFile_));
    saveButton_->setEnabled(errors.isEmpty());
}

bool SettingsController::savePreferences(QString *error) {
    CaptureSettings settings;
    if (!snapshot(settings, error)) return false;
    QJsonArray groups;
    for (const auto &g : settings.groups) {
        groups.append(QJsonObject{
            {"id", g.id}, {"name", g.name}, {"protocol", g.protocol},
            {"uartRx", g.uartRx}, {"uartTx", g.uartTx},
            {"baud", int(g.uart.baud)}, {"dataBits", int(g.uart.dataBits)},
            {"parity", int(g.uart.parity)}, {"stopBits", g.uart.stopBits},
            {"inverted", g.uart.inverted}, {"spiClk", int(g.spi.clock)},
            {"spiMosi", g.spi.mosi}, {"spiMiso", g.spi.miso}, {"spiCs", g.spi.cs},
            {"csActiveHigh", g.spi.csActiveHigh}, {"cpol", g.spi.cpol}, {"cpha", g.spi.cpha},
            {"lsbFirst", g.spi.lsbFirst}, {"wordBits", int(g.spi.wordBits)},
            {"i2cSda", int(g.i2c.sda)}, {"i2cScl", int(g.i2c.scl)}});
    }
    const QJsonObject object{{"version", 1}, {"groups", groups},
        {"selectedRow", selected_}, {"valueFormat", settings.valueFormat},
        {"showDecodedValues", settings.showDecodedValues}};
    if (!QDir().mkpath(QFileInfo(settingsFile_).absolutePath())) {
        if (error) *error = QStringLiteral("설정 폴더를 만들 수 없습니다.");
        return false;
    }
    QSaveFile file(settingsFile_);
    const QByteArray data = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    dirty_ = false;
    updateStatus();
    if (error) error->clear();
    return true;
}

bool SettingsController::loadPreferences(QString *error) {
    QFile file(settingsFile_);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) {
        *error = QStringLiteral("설정 파일을 읽을 수 없거나 크기가 너무 큽니다.");
        return false;
    }
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
    const auto object = document.object();
    if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
        object.value("version").toInt() != 1 || !object.value("groups").isArray()) {
        *error = QStringLiteral("설정 파일 형식을 확인하세요 (version 1).");
        return false;
    }
    QVector<ProtocolGroupSettings> loaded;
    for (const auto &entry : object.value("groups").toArray()) {
        if (!entry.isObject()) { *error = QStringLiteral("그룹 형식 오류"); return false; }
        const auto obj = entry.toObject();
        ProtocolGroupSettings g;
        g.id = obj.value("id").toString();
        g.name = obj.value("name").toString();
        g.protocol = obj.value("protocol").toInt(-1);
        g.uartRx = obj.value("uartRx").toInt(-1);
        g.uartTx = obj.value("uartTx").toInt(-1);
        g.uart.baud = unsigned(obj.value("baud").toInt());
        g.uart.dataBits = unsigned(obj.value("dataBits").toInt());
        g.uart.parity = static_cast<logic::Parity>(obj.value("parity").toInt(-1));
        g.uart.stopBits = obj.value("stopBits").toDouble();
        g.uart.inverted = obj.value("inverted").toBool();
        g.spi.clock = unsigned(obj.value("spiClk").toInt(-1));
        g.spi.mosi = obj.value("spiMosi").toInt(-1);
        g.spi.miso = obj.value("spiMiso").toInt(-1);
        g.spi.cs = obj.value("spiCs").toInt(-1);
        g.spi.csActiveHigh = obj.value("csActiveHigh").toBool();
        g.spi.cpol = obj.value("cpol").toBool();
        g.spi.cpha = obj.value("cpha").toBool();
        g.spi.lsbFirst = obj.value("lsbFirst").toBool();
        g.spi.wordBits = unsigned(obj.value("wordBits").toInt());
        g.i2c.sda = unsigned(obj.value("i2cSda").toInt(-1));
        g.i2c.scl = unsigned(obj.value("i2cScl").toInt(-1));
        if (g.id.isEmpty() || g.protocol < 0 || g.protocol > 2) {
            *error = QStringLiteral("그룹 ID 또는 통신 종류가 올바르지 않습니다.");
            return false;
        }
        loaded.push_back(g);
    }
    CaptureSettings candidate;
    candidate.groups = loaded;
    const auto errors = validationErrors(candidate);
    if (!errors.isEmpty()) { *error = errors.join('\n'); return false; }
    loading_ = true;
    groups_ = loaded;
    ui_->listProtocolGroups->clear();
    for (int i = 0; i < groups_.size(); ++i) ui_->listProtocolGroups->addItem("");
    refreshGroupNames();
    ui_->cmbValueFormat->setCurrentIndex(std::clamp(object.value("valueFormat").toInt(), 0, 3));
    ui_->chkShowDecodedValues->setChecked(object.value("showDecodedValues").toBool(true));
    loading_ = false;
    const int row = groups_.isEmpty() ? -1 : std::clamp(object.value("selectedRow").toInt(), 0, int(groups_.size()) - 1);
    ui_->listProtocolGroups->setCurrentRow(row);
    if (row < 0) showGroup(-1);
    dirty_ = false;
    return true;
}
