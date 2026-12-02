#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QElapsedTimer>
#include <optional>
#include "captureclient.h"
#include "settingscontroller.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
}
QT_END_NAMESPACE

class SettingsController;
class WaveformWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr, const QString &preferencesFile = {});
    ~MainWindow() override;

private:
    Ui::MainWindow *ui;
    SettingsController *settings_;
    CaptureClient *capture_;
    WaveformWidget *waveform_;
    std::optional<CaptureSettings> activeSettings_;
    CaptureStatistics latestStatistics_;
    CaptureSnapshot latestCapture_;
    QElapsedTimer statisticsLog_;
    void appendLog(const QString &message);
    void refreshUi();
    QString statisticsText() const;
};
#endif // MAINWINDOW_H
