#ifndef WAVEFORMWIDGET_H
#define WAVEFORMWIDGET_H

#include <QWidget>
#include <QByteArray>
#include <QVector>
#include <QStringList>
#include "decodeddata.h"
class QToolButton;

struct WaveformAnnotation {
    QRectF rect;
    QString label, detail;
    int channel;
    bool error;
};

class WaveformWidget : public QWidget
{
    Q_OBJECT
public:
    explicit WaveformWidget(QWidget *parent = nullptr);
    void setCaptureStatus(quint64 frames, quint64 bytes, bool receiving);
    void setSamples(QByteArray samples, quint64 firstSample, quint64 sampleRate, bool live,
                    QVector<DecodedEvent> decoded={}, quint64 droppedDecodeEvents=0);
    void setDecodeDisplay(int valueFormat, bool showValues);
    QVector<WaveformAnnotation> visibleDecodedAnnotations() const;
    void focusDecoded();
    void clearSamples();
    void fitAll();
    void followLatest();
    void setViewPaused(bool paused);
    qsizetype sampleCount() const { return samples_.size(); }
    quint64 visibleFirstSample() const;
    qsizetype visibleSampleCount() const;
    bool followingLatest() const { return following_; }
    // Labels at evenly spaced positions, measured from the capture's first sample.
    QStringList timeAxisLabels() const;

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
private:
    quint64 receivedFrames_=0, receivedBytes_=0;
    bool receiving_=false;
    struct Column { quint8 first=0, last=0, any=0, all=0xff; };
    QByteArray samples_, latestSamples_;
    QVector<DecodedEvent> decoded_, latestDecoded_;
    int valueFormat_=0;
    bool showDecodedValues_=true;
    quint64 droppedDecodeEvents_=0, latestDroppedDecodeEvents_=0;
    quint64 firstSample_=0, sampleRate_=10000000, latestFirst_=0, latestRate_=10000000;
    double viewStart_=0, viewCount_=256;
    double tailOffset_=0;
    bool following_=true, dragging_=false, dirty_=true;
    QToolButton *pauseButton_=nullptr, *latestButton_=nullptr;
    QPointF lastMouse_;
    QVector<Column> columns_;
    QRectF plotRect() const;
    void displaySamples(const QByteArray &samples, quint64 first, quint64 rate);
    void clampView();
    void rememberTailOffset();
    void updateViewControls();
    void rebuildColumns();
    void zoom(double factor, double anchor);
    void pan(double count);
};

#endif // WAVEFORMWIDGET_H
