#include "waveformwidget.h"

#include <QKeyEvent>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QWheelEvent>
#include <QToolTip>
#include <QToolButton>
#include <QSignalBlocker>
#include <algorithm>
#include <cmath>

namespace {
constexpr int HeaderHeight=50, LabelWidth=90;
constexpr qsizetype MaxSamples=4*1048576;
const QColor Colors[8] = {
    QColor("#F87171"), QColor("#FBBF24"), QColor("#A3E635"), QColor("#34D399"),
    QColor("#22D3EE"), QColor("#60A5FA"), QColor("#A78BFA"), QColor("#F472B6")
};
}
WaveformWidget::WaveformWidget(QWidget *parent) : QWidget(parent) {
    setObjectName("waveformWidget");
    setMinimumSize(320,300);
    setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::OpenHandCursor);
    setToolTip(QStringLiteral("휠: 확대/축소 · 드래그: 이동 · 더블클릭/End: 배율을 유지하고 최신 위치 · F: 전체 보기 · D: 최근 해석 위치\n수집 중에도 확대·이동한 구간이 갱신됩니다. 화면 고정/Space로 표시만 멈춥니다. 해석 상자에 마우스를 올리면 상세 정보를 표시합니다."));
    pauseButton_=new QToolButton(this);
    pauseButton_->setObjectName("btnPauseWaveform");
    pauseButton_->setCheckable(true);
    pauseButton_->setFocusPolicy(Qt::NoFocus);
    pauseButton_->setToolTip(QStringLiteral("수집은 계속하고 파형과 해석 상자의 화면만 고정합니다. Space로도 전환할 수 있습니다."));
    latestButton_=new QToolButton(this);
    latestButton_->setObjectName("btnFollowWaveform");
    latestButton_->setText(QStringLiteral("최신"));
    latestButton_->setFocusPolicy(Qt::NoFocus);
    latestButton_->setToolTip(QStringLiteral("현재 확대 배율을 유지하고 최신 위치부터 갱신합니다."));
    for (auto *button:{pauseButton_,latestButton_})
        button->setStyleSheet("QToolButton { color: #E5E7EB; background: #383C45; border: 1px solid #555B66; border-radius: 3px; padding: 1px 5px; font-size: 11px; } QToolButton:checked { background: #8A4B16; } QToolButton:disabled { color: #828995; }");
    connect(pauseButton_,&QToolButton::toggled,this,&WaveformWidget::setViewPaused);
    connect(latestButton_,&QToolButton::clicked,this,&WaveformWidget::followLatest);
    updateViewControls();
}
void WaveformWidget::setCaptureStatus(quint64 frames, quint64 bytes, bool receiving) {
    receivedFrames_=frames; receivedBytes_=bytes; receiving_=receiving; updateViewControls(); update();
}
void WaveformWidget::clearSamples() {
    samples_.clear(); latestSamples_.clear(); columns_.clear();
    decoded_.clear(); latestDecoded_.clear(); droppedDecodeEvents_=latestDroppedDecodeEvents_=0;
    firstSample_=latestFirst_=0; viewStart_=tailOffset_=0; viewCount_=256;
    following_=true; dragging_=false; dirty_=true; updateViewControls(); update();
}
void WaveformWidget::setSamples(QByteArray samples, quint64 firstSample, quint64 sampleRate, bool live,
                               QVector<DecodedEvent> decoded, quint64 droppedDecodeEvents) {
    if (!sampleRate || samples.isEmpty()) { clearSamples(); return; }
    if (samples.size()>MaxSamples) {
        firstSample+=quint64(samples.size()-MaxSamples);
        samples=samples.right(MaxSamples);
    }
    latestSamples_=std::move(samples); latestFirst_=firstSample; latestRate_=sampleRate;
    latestDecoded_=std::move(decoded); latestDroppedDecodeEvents_=droppedDecodeEvents;
    // Only an explicit display pause freezes samples. Zoom/pan keep the viewport's
    // width and distance from the latest sample while new previews arrive.
    if (live && !following_ && !samples_.isEmpty()) return;
    displaySamples(latestSamples_,latestFirst_,latestRate_);
}
void WaveformWidget::displaySamples(const QByteArray &samples, quint64 first, quint64 rate) {
    const bool hadSamples=!samples_.isEmpty();
    const quint64 oldFirst=visibleFirstSample();
    samples_=samples; firstSample_=first; sampleRate_=rate;
    decoded_=latestDecoded_; droppedDecodeEvents_=latestDroppedDecodeEvents_;
    if (!hadSamples) viewCount_=256;
    if (following_) viewStart_=double(samples_.size())-viewCount_-tailOffset_;
    else viewStart_=oldFirst>=first ? double(oldFirst-first) : 0;
    clampView(); rememberTailOffset(); dirty_=true; updateViewControls(); update();
}
void WaveformWidget::rememberTailOffset() {
    tailOffset_=std::max(0.0,double(samples_.size())-viewStart_-viewCount_);
}
void WaveformWidget::updateViewControls() {
    if (!pauseButton_ || !latestButton_) return;
    const QSignalBlocker blocker(pauseButton_);
    pauseButton_->setChecked(!following_);
    pauseButton_->setText(following_?QStringLiteral("화면 고정"):QStringLiteral("갱신 재개"));
    pauseButton_->setEnabled(receiving_ && !samples_.isEmpty());
    latestButton_->setEnabled(!latestSamples_.isEmpty());
    pauseButton_->setGeometry(std::max(LabelWidth+10,width()-134),2,76,21);
    latestButton_->setGeometry(std::max(LabelWidth+88,width()-54),2,44,21);
}
void WaveformWidget::setViewPaused(bool paused) {
    following_=!paused; dragging_=false; setCursor(Qt::OpenHandCursor);
    if (following_ && !latestSamples_.isEmpty()) displaySamples(latestSamples_,latestFirst_,latestRate_);
    updateViewControls(); update();
}
void WaveformWidget::setDecodeDisplay(int valueFormat, bool showValues) {
    valueFormat_=std::clamp(valueFormat,0,3); showDecodedValues_=showValues; update();
}
QVector<WaveformAnnotation> WaveformWidget::visibleDecodedAnnotations() const {
    QVector<WaveformAnnotation> result;
    if (!showDecodedValues_ || samples_.isEmpty()) return result;
    const auto plot=plotRect();
    const double rowHeight=plot.height()/8;
    for (const auto &decoded:decoded_) {
        const auto &e=decoded.event;
        if (e.channel<0 || e.channel>7 || e.end<=e.begin) continue;
        const auto relative=[this](quint64 sample) {
            return sample>=firstSample_?double(sample-firstSample_):-double(firstSample_-sample);
        };
        const double begin=relative(e.begin)-viewStart_, end=relative(e.end)-viewStart_;
        if (end<=0 || begin>=viewCount_) continue;
        const double left=std::max(plot.left(),plot.left()+begin*plot.width()/viewCount_);
        const double right=std::min(plot.right(),plot.left()+end*plot.width()/viewCount_);
        result.append({QRectF(left,HeaderHeight+e.channel*rowHeight+2,std::max(1.0,right-left),
                             std::clamp(rowHeight*.22,8.0,18.0)),
                       decodedLabel(decoded,valueFormat_),decodedDetail(decoded,valueFormat_,sampleRate_),
                       e.channel,e.error!=logic::Error::None});
    }
    return result;
}
void WaveformWidget::focusDecoded() {
    if (samples_.isEmpty()) return;
    for (auto it=decoded_.crbegin();it!=decoded_.crend();++it) {
        const auto &e=it->event;
        if (e.kind!=logic::Kind::Data && e.kind!=logic::Kind::Address) continue;
        viewCount_=std::max(256.0,double(e.end-e.begin)*4);
        const double position=e.begin>=firstSample_?double(e.begin-firstSample_):-double(firstSample_-e.begin);
        viewStart_=position+double(e.end-e.begin)/2-viewCount_/2;
        clampView(); rememberTailOffset(); dirty_=true; update(); return;
    }
}
bool WaveformWidget::event(QEvent *event) {
    if (event->type()==QEvent::ToolTip) {
        const auto *help=static_cast<QHelpEvent *>(event);
        for (const auto &annotation:visibleDecodedAnnotations()) {
            if (annotation.rect.adjusted(-2,0,2,0).contains(help->pos())) {
                QToolTip::showText(help->globalPos(),annotation.detail,this); return true;
            }
        }
    }
    return QWidget::event(event);
}
void WaveformWidget::clampView() {
    if (samples_.isEmpty()) { viewStart_=0; return; }
    const double size=double(samples_.size());
    viewCount_=std::clamp(viewCount_,std::min(8.0,size),size);
    viewStart_=std::clamp(viewStart_,0.0,std::max(0.0,size-viewCount_));
}
quint64 WaveformWidget::visibleFirstSample() const {
    return firstSample_+quint64(std::max(0.0,std::floor(viewStart_)));
}
qsizetype WaveformWidget::visibleSampleCount() const {
    return samples_.isEmpty()?0:qsizetype(std::ceil(viewCount_));
}
QRectF WaveformWidget::plotRect() const {
    return QRectF(LabelWidth+10,HeaderHeight,std::max(1,width()-LabelWidth-20),std::max(1,height()-HeaderHeight));
}
QStringList WaveformWidget::timeAxisLabels() const {
    if (samples_.isEmpty()) return {};
    // Include the retained buffer's origin as well as the viewport's fractional
    // position. Zooming changes the span; panning changes this capture-time origin.
    const double start=double(firstSample_/sampleRate_)
        +(double(firstSample_%sampleRate_)+viewStart_)/double(sampleRate_);
    const double span=viewCount_/double(sampleRate_);
    const double end=start+span;
    const double scale=end<1e-6?1e9:end<1e-3?1e6:end<1?1e3:1;
    const QString unit=end<1e-6?"ns":end<1e-3?QStringLiteral("µs"):end<1?"ms":"s";
    QFont axisFont=font(); axisFont.setPointSizeF(8.5);
    const QFontMetricsF metrics(axisFont);
    int intervals=std::clamp(int(plotRect().width()/110),2,6);
    QStringList labels;
    while (true) {
        // Keep adjacent ticks distinct even when viewing microseconds several
        // seconds into a capture. Label width, rather than a fixed decimal count,
        // limits the number of ticks on a narrow viewport.
        const int digits=std::clamp(int(std::ceil(-std::log10(span*scale/intervals)))+1,0,12);
        labels.clear();
        qreal widest=0;
        for (int tick=0;tick<=intervals;++tick) {
            const QString label=QString("%1 %2").arg((start+span*tick/intervals)*scale,0,'f',digits).arg(unit);
            widest=std::max(widest,metrics.horizontalAdvance(label));
            labels.append(label);
        }
        // End labels are aligned inward, so allow extra room beside them.
        if (intervals==1 || plotRect().width()/intervals>=widest*1.5+8) break;
        --intervals;
    }
    return labels;
}
void WaveformWidget::fitAll() {
    if (samples_.isEmpty()) return;
    viewStart_=tailOffset_=0; viewCount_=double(samples_.size()); dirty_=true; update();
}
void WaveformWidget::followLatest() {
    following_=true; tailOffset_=0; dragging_=false; setCursor(Qt::OpenHandCursor);
    if (!latestSamples_.isEmpty()) displaySamples(latestSamples_,latestFirst_,latestRate_);
    updateViewControls();
}
void WaveformWidget::zoom(double factor, double anchor) {
    if (samples_.isEmpty()) return;
    const double position=viewStart_+std::clamp(anchor,0.0,1.0)*viewCount_;
    viewCount_*=factor; clampView();
    viewStart_=position-std::clamp(anchor,0.0,1.0)*viewCount_;
    clampView(); rememberTailOffset(); dirty_=true; update();
}
void WaveformWidget::pan(double count) {
    if (samples_.isEmpty()) return;
    viewStart_+=count; clampView(); rememberTailOffset(); dirty_=true; update();
}
void WaveformWidget::rebuildColumns() {
    columns_.clear();
    if (samples_.isEmpty()) { dirty_=false; return; }
    const int pixels=std::max(1,int(plotRect().width()));
    columns_.resize(pixels);
    const auto *data=reinterpret_cast<const quint8 *>(samples_.constData());
    for (int x=0;x<pixels;++x) {
        const qsizetype begin=std::clamp(qsizetype(std::floor(viewStart_+viewCount_*x/pixels)),qsizetype(0),samples_.size()-1);
        const qsizetype end=std::clamp(qsizetype(std::floor(viewStart_+viewCount_*(x+1)/pixels)),begin+1,samples_.size());
        Column column; column.first=data[begin]; column.last=data[end-1];
        // Reduce all eight channels in one pass. OR/AND preserve even a one-sample
        // pulse inside a dense pixel bucket; selecting every Nth sample would lose it.
        for (qsizetype i=begin;i<end;++i) { column.any|=data[i]; column.all&=data[i]; }
        columns_[x]=column;
    }
    dirty_=false;
}
void WaveformWidget::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing,false);
    painter.fillRect(rect(),QColor("#17191D"));
    painter.fillRect(0,0,width(),HeaderHeight,QColor("#292C33"));
    const QRectF plot=plotRect();
    const int available=height()-HeaderHeight;
    const QStringList axisLabels=timeAxisLabels();
    const int intervals=axisLabels.size()-1;
    painter.setPen(QColor("#383C45"));
    if (!samples_.isEmpty()) {
        for (int tick=0;tick<=intervals;++tick) {
            const qreal x=plot.left()+plot.width()*tick/intervals;
            painter.drawLine(QPointF(x,HeaderHeight),QPointF(x,height()));
        }
    }
    for (int ch=0;ch<8;++ch) {
        const int top=HeaderHeight+available*ch/8, bottom=HeaderHeight+available*(ch+1)/8;
        painter.fillRect(0,top,LabelWidth,bottom-top,QColor("#23262D"));
        painter.fillRect(0,top,4,bottom-top,Colors[ch]);
        painter.setPen(Colors[ch]);
        painter.drawText(QRect(15,top,LabelWidth-15,bottom-top),Qt::AlignLeft|Qt::AlignVCenter,QString("CH%1").arg(ch));
        painter.setPen(QColor("#383C45")); painter.drawLine(0,top,width()-1,top);
    }
    painter.setPen(QColor("#454A55")); painter.drawLine(LabelWidth,0,LabelWidth,height());
    if (samples_.isEmpty()) {
        painter.setPen(QColor("#BFC5CF"));
        painter.drawText(QRect(LabelWidth+10,0,width()-LabelWidth-10,HeaderHeight),Qt::AlignLeft|Qt::AlignVCenter,
                         QStringLiteral("시간축 — 수신 데이터 대기"));
        painter.setPen(QColor("#929AA8"));
        painter.drawText(plot,Qt::AlignCenter,receivedFrames_?QStringLiteral("파형용 샘플 수신 대기"):
            (receiving_?QStringLiteral("첫 DATA 수신 대기"):QStringLiteral("수집 데이터 없음")));
        return;
    }
    QFont axisFont=painter.font(); axisFont.setPointSizeF(8.5); painter.setFont(axisFont);
    painter.setPen(QColor("#BFC5CF"));
    const QString mode=receiving_?(following_?QStringLiteral("실시간"):QStringLiteral("화면 고정")):QStringLiteral("정지");
    painter.drawText(QRectF(plot.left(),0,std::max(1.0,plot.width()-126),25),Qt::AlignLeft|Qt::AlignVCenter,
        QStringLiteral("%1 MHz · 시작 %2 s · %3샘플 · %4")
            .arg(double(sampleRate_)/1000000,0,'f',1)
            .arg(double(visibleFirstSample())/double(sampleRate_),0,'f',8)
            .arg(visibleSampleCount()).arg(mode)
            +(showDecodedValues_?QStringLiteral(" · 해석 %1개").arg(decoded_.size()):QString())
            +(droppedDecodeEvents_?QStringLiteral(" · 해석 이력 일부 생략"):QString()));
    for (int tick=0;tick<=intervals;++tick) {
        const double x=plot.left()+plot.width()*tick/intervals;
        const qreal labelWidth=painter.fontMetrics().horizontalAdvance(axisLabels[tick])+4;
        QRectF text(x-labelWidth/2,25,labelWidth,24);
        Qt::Alignment alignment=Qt::AlignHCenter|Qt::AlignVCenter;
        if (!tick) {text.moveLeft(plot.left()); alignment=Qt::AlignLeft|Qt::AlignVCenter;}
        if (tick==intervals) {text.moveRight(plot.right()); alignment=Qt::AlignRight|Qt::AlignVCenter;}
        painter.drawText(text,alignment,axisLabels[tick]);
    }
    if (dirty_) rebuildColumns();
    painter.save(); painter.setClipRect(plot);
    for (int ch=0;ch<8;++ch) {
        const double top=HeaderHeight+available*ch/8.0, rowHeight=available/8.0;
        const double high=top+rowHeight*.28, low=top+rowHeight*.72;
        QVector<QLineF> lines; lines.reserve(columns_.size()*3);
        bool previous=false, havePrevious=false;
        for (qsizetype pixel=0;pixel<columns_.size();++pixel) {
            const Column &column=columns_[pixel];
            const bool first=(column.first>>ch)&1, last=(column.last>>ch)&1;
            const double x=plot.left()+pixel, yFirst=first?high:low, yLast=last?high:low;
            if (havePrevious && previous!=first) lines.append(QLineF(x,previous?high:low,x,yFirst));
            if (((column.any^column.all)>>ch)&1) lines.append(QLineF(x,high,x,low));
            lines.append(QLineF(x,yLast,x+1,yLast));
            previous=last; havePrevious=true;
        }
        painter.setPen(QPen(Colors[ch],1.4)); painter.drawLines(lines);
    }
    QFont decodeFont=font(); decodeFont.setPointSizeF(8); painter.setFont(decodeFont);
    const QFontMetricsF metrics(decodeFont);
    qreal previousRight[8]={};
    for (const auto &annotation:visibleDecodedAnnotations()) {
        if (annotation.rect.right()<=previousRight[annotation.channel]) continue;
        const QColor fill=annotation.error?QColor("#FCA5A5"):Colors[annotation.channel].lighter(125);
        painter.fillRect(annotation.rect,fill);
        painter.setPen(QColor("#17191D"));
        if (annotation.rect.width()>=metrics.horizontalAdvance(annotation.label)+6)
            painter.drawText(annotation.rect.adjusted(2,0,-2,0),Qt::AlignCenter,annotation.label);
        previousRight[annotation.channel]=annotation.rect.right();
    }
    painter.restore();
}
void WaveformWidget::resizeEvent(QResizeEvent *event) { dirty_=true; updateViewControls(); QWidget::resizeEvent(event); }
void WaveformWidget::wheelEvent(QWheelEvent *event) {
    if (samples_.isEmpty() || event->position().x()<plotRect().left()) {event->ignore(); return;}
    const int delta=event->angleDelta().y()?event->angleDelta().y():event->pixelDelta().y();
    if (delta) zoom(std::pow(2.0,-double(delta)/120.0),(event->position().x()-plotRect().left())/plotRect().width());
    setFocus(); event->accept();
}
void WaveformWidget::mousePressEvent(QMouseEvent *event) {
    if (event->button()==Qt::LeftButton && plotRect().contains(event->position()) && !samples_.isEmpty()) {
        dragging_=true; lastMouse_=event->position(); setCursor(Qt::ClosedHandCursor);
        setFocus(); update(); event->accept(); return;
    }
    QWidget::mousePressEvent(event);
}
void WaveformWidget::mouseMoveEvent(QMouseEvent *event) {
    if (dragging_) {
        pan((lastMouse_.x()-event->position().x())*viewCount_/plotRect().width());
        lastMouse_=event->position(); event->accept(); return;
    }
    QWidget::mouseMoveEvent(event);
}
void WaveformWidget::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button()==Qt::LeftButton && dragging_) {
        dragging_=false; setCursor(Qt::OpenHandCursor); event->accept(); return;
    }
    QWidget::mouseReleaseEvent(event);
}
void WaveformWidget::mouseDoubleClickEvent(QMouseEvent *event) {
    if (event->button()==Qt::LeftButton) {followLatest(); event->accept(); return;}
    QWidget::mouseDoubleClickEvent(event);
}
void WaveformWidget::keyPressEvent(QKeyEvent *event) {
    switch(event->key()) {
    case Qt::Key_F: fitAll(); break;
    case Qt::Key_D: focusDecoded(); break;
    case Qt::Key_End: followLatest(); break;
    case Qt::Key_Home: viewStart_=0; rememberTailOffset(); dirty_=true; update(); break;
    case Qt::Key_Space: setViewPaused(following_); break;
    case Qt::Key_Plus: case Qt::Key_Equal: zoom(.5,.5); break;
    case Qt::Key_Minus: zoom(2,.5); break;
    case Qt::Key_Left: pan(-viewCount_/8); break;
    case Qt::Key_Right: pan(viewCount_/8); break;
    default: QWidget::keyPressEvent(event); return;
    }
    event->accept();
}
