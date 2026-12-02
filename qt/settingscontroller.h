#pragma once

#include <QObject>
#include <QStringList>
#include <QVector>
#include <variant>
#include <logic/decoder.h>
#include "decodeddata.h"

namespace Ui { class MainWindow; }
class QLabel;
class QPushButton;

// These value objects can be copied to the capture worker before START.
// Editing the UI afterwards cannot change a session's decoder configuration.
struct ProtocolGroupSettings {
    QString id;
    QString name;
    int protocol = 0; // UART=0, SPI=1, I2C=2 (matches the Designer page order)
    int uartRx = 0;
    int uartTx = 2;
    logic::UartConfig uart;
    logic::SpiConfig spi;
    logic::I2cConfig i2c;
};

struct CaptureSettings {
    quint64 sampleRate = 10000000;
    quint32 channelMask = 0xff; // Current driver captures all eight channels.
    QVector<ProtocolGroupSettings> groups;
    int valueFormat = 0; // HEX, ASCII, DEC, BIN
    bool showDecodedValues = true;

    QVector<DecoderConfiguration> decoderConfigurations() const;
};

class SettingsController : public QObject {
    Q_OBJECT
public:
    explicit SettingsController(Ui::MainWindow *ui, QObject *parent,
                                const QString &settingsFile = {});
    bool snapshot(CaptureSettings &result, QString *error = nullptr) const;
    bool savePreferences(QString *error = nullptr);
    void addGroup(int protocol);
    QString preferencesFile() const { return settingsFile_; }

signals:
    void settingsChanged();

private:
    void arrangeWidgets();
    void initializeChoices();
    void connectWidgets();
    void readEditor();
    void showGroup(int row);
    void refreshGroupNames();
    void updateStatus();
    void markChanged();
    bool loadPreferences(QString *error);
    CaptureSettings currentSettings() const;
    QStringList validationErrors(const CaptureSettings &settings) const;

    Ui::MainWindow *ui_;
    QVector<ProtocolGroupSettings> groups_;
    int selected_ = -1;
    bool loading_ = false;
    bool dirty_ = false;
    QString settingsFile_;
    QLabel *status_ = nullptr;
    QPushButton *saveButton_ = nullptr;
};
