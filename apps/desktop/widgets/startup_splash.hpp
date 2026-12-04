#pragma once

#include <QtWidgets>
#include <algorithm>
#include <functional>
#include "services/runtime_paths.hpp"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace desktop {

inline bool startupMotionEnabled() {
  const QSettings settings(preferencesPath(),QSettings::IniFormat);
  if(settings.value("reduceMotion",false).toBool())return false;
#ifdef Q_OS_WIN
  BOOL enabled=TRUE;
  if(SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0))return enabled!=FALSE;
#endif
  return true;
}

class StartupSplash final : public QWidget {
public:
  static constexpr int minimumVisibleMs=5000;
  enum class Stage { Diagnostics, Interface, Workspace, Opening, Ready };

  explicit StartupSplash(bool animate)
    : QWidget(nullptr,Qt::SplashScreen | Qt::FramelessWindowHint),
      icon(":/icons/aerotrace.ico"), animated(animate) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle("Starting AeroTrace");
    setAccessibleName("Starting AeroTrace");
    setAccessibleDescription(stageText());
    resize(480,320);
    if(const auto screen=QGuiApplication::primaryScreen()) {
      const auto area=screen->availableGeometry();
      const auto factor=std::min({1.0,area.width()/520.0,area.height()/360.0});
      resize(qRound(480*factor),qRound(320*factor));
      move(area.center()-rect().center());
    }
    if(animated) {
      connect(&timer,&QTimer::timeout,this,[this]{
        const QRect wave(qFloor(96*width()/480.0),qFloor(211*height()/320.0),
                         qCeil(288*width()/480.0)+1,qCeil(31*height()/320.0)+1);
        update(wave);
      });
    }
  }

  void setStage(Stage value) {
    if(stage==value)return;
    stage=value;
    setAccessibleDescription(stageText());
    update();
  }

  void finishWhenReady(std::function<void()> handoff) {
    setStage(Stage::Opening);
    if(!firstPaint.isValid()) {show();repaint();}
    const int remaining=int(std::max<qint64>(0,minimumVisibleMs-firstPaint.elapsed()));
    QTimer::singleShot(remaining,Qt::PreciseTimer,this,[this,handoff=std::move(handoff)]() mutable {
      timer.stop();
      setStage(Stage::Ready);
      repaint();
      if(!animated) {handoff();return;}
      auto fade=new QPropertyAnimation(this,"windowOpacity",this);
      fade->setDuration(140);
      fade->setStartValue(1.0);
      fade->setEndValue(0.0);
      fade->setEasingCurve(QEasingCurve::OutCubic);
      connect(fade,&QPropertyAnimation::finished,this,std::move(handoff));
      fade->start(QAbstractAnimation::DeleteWhenStopped);
    });
  }

  qint64 visibleElapsed() const {return firstPaint.isValid()?firstPaint.elapsed():0;}

protected:
  void hideEvent(QHideEvent *event) override {
    timer.stop();
    QWidget::hideEvent(event);
  }

  void paintEvent(QPaintEvent *) override {
    if(!firstPaint.isValid())firstPaint.start();
    if(animated && stage!=Stage::Ready && !timer.isActive())timer.start(32);
    const qreal dpr=devicePixelRatioF();
    const QSize pixels(qCeil(width()*dpr),qCeil(height()*dpr));
    if(card.size()!=pixels || !qFuzzyCompare(card.devicePixelRatio(),dpr))renderCard(pixels,dpr);

    QPainter painter(this);
    painter.drawPixmap(QPoint(0,0),card);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(width()/480.0,height()/320.0);

    if(animated && stage!=Stage::Ready) {
      const qreal x=78.0+324.0*(firstPaint.elapsed()%1440)/1440.0;
      QLinearGradient pulse(x-36,0,x+36,0);
      pulse.setColorAt(0,QColor(18,110,72,0));
      pulse.setColorAt(0.5,QColor("#148454"));
      pulse.setColorAt(1,QColor(18,110,72,0));
      painter.setPen(QPen(pulse,4.0,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
      painter.drawPath(trace());
    }

    auto font=painter.font();
    font.setFamily("Segoe UI");
    font.setPixelSize(14);
    painter.setFont(font);
    painter.setPen(QColor("#2f5864"));
    painter.drawText(QRectF(24,180,432,24),Qt::AlignCenter,stageText());

    const int current=static_cast<int>(stage);
    painter.setPen(Qt::NoPen);
    for(int i=0;i<4;++i) {
      painter.setBrush(QColor(i<current?"#247757":i==current?"#81b8a4":"#d6e6e1"));
      painter.drawRoundedRect(QRectF(72+i*85,262,81,5),2.5,2.5);
    }
  }

private:
  QString stageText() const {
    switch(stage) {
      case Stage::Diagnostics:return tr("Initializing diagnostics");
      case Stage::Interface:return tr("Preparing the interface");
      case Stage::Workspace:return tr("Loading operator workspace");
      case Stage::Opening:return tr("Opening operator workspace");
      case Stage::Ready:return tr("Workspace ready");
    }
    return {};
  }

  static const QPainterPath &trace() {
    static const QPainterPath waveform=[] {
      QPainterPath path;
      path.moveTo(110,228);
      for(const QPoint point:{QPoint(175,228),QPoint(183,221),QPoint(191,235),QPoint(199,221),
          QPoint(207,235),QPoint(215,228),QPoint(265,228),QPoint(273,221),QPoint(281,235),
          QPoint(289,221),QPoint(297,235),QPoint(305,228),QPoint(370,228)})path.lineTo(point);
      return path;
    }();
    return waveform;
  }

  void renderCard(QSize pixels,qreal dpr) {
    card=QPixmap(pixels);
    card.setDevicePixelRatio(dpr);
    card.fill(Qt::transparent);
    QPainter painter(&card);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(width()/480.0,height()/320.0);

    QLinearGradient background(0,0,480,320);
    background.setColorAt(0,QColor("#f9fcfd"));
    background.setColorAt(1,QColor("#e7f2f3"));
    painter.setBrush(background);
    painter.setPen(QColor("#a9c6c4"));
    painter.drawRoundedRect(QRectF(0.5,0.5,479,319),12,12);

    icon.paint(&painter,QRect(202,48,76,76));
    auto font=painter.font();
    font.setFamily("Segoe UI");
    font.setPixelSize(30);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(QColor("#0b3426"));
    painter.drawText(QRectF(0,136,480,40),Qt::AlignCenter,"AeroTrace 1553");

    const QString version=QCoreApplication::applicationVersion();
    if(!version.isEmpty()) {
      font.setPixelSize(11);
      painter.setFont(font);
      painter.setBrush(QColor("#e2f1ea"));
      painter.setPen(QColor("#b8d7c8"));
      painter.drawRoundedRect(QRectF(398,16,64,22),11,11);
      painter.setPen(QColor("#145331"));
      painter.drawText(QRectF(398,16,64,22),Qt::AlignCenter,"v"+version);
    }
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(animated?"#a8c9bc":"#377a62"),2.0,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    painter.drawPath(trace());
  }

  QIcon icon;
  bool animated;
  Stage stage=Stage::Diagnostics;
  QPixmap card;
  QElapsedTimer firstPaint;
  QTimer timer;
};

}
