#pragma once
#include <QtWidgets>
#include <QAudioSink>
#include <QAudioFormat>
#include <QMediaDevices>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QPainter>
#include <memory>
#include <cmath>
#include <algorithm>

namespace audio_preview {
struct Clip {
    QByteArray pcm;
    int rate{},channels{};
    qint64 frames{};
    QJsonArray waveform,spectrum;
};
inline bool load(const QString& directory,const QString& expected,Clip& clip){
    QFile report(directory+"/preview.json");
    if(!report.open(QIODevice::ReadOnly)||report.size()>2*1024*1024)return false;
    const auto data=QJsonDocument::fromJson(report.readAll()).object();
    if(!data.value("complete").toBool()||data.value("source_sha256").toString()!=expected)return false;
    clip.rate=data.value("rate").toInt();clip.channels=data.value("channels").toInt();
    clip.frames=data.value("frames").toInteger();
    if(clip.rate<8000||clip.rate>96000||clip.channels<1||clip.channels>2||
        clip.frames<clip.rate||clip.frames>qint64(120)*clip.rate)return false;
    QFile raw(directory+"/audition.pcm");
    if(!raw.open(QIODevice::ReadOnly)||raw.size()!=clip.frames*clip.channels*2||raw.size()>64*1024*1024)return false;
    clip.pcm=raw.readAll();
    if(qint64(clip.pcm.size())!=clip.frames*clip.channels*2||
        QString::fromLatin1(QCryptographicHash::hash(clip.pcm,QCryptographicHash::Sha256).toHex())!=data.value("raw_sha256").toString())return false;
    clip.waveform=data.value("waveform").toArray();clip.spectrum=data.value("spectrogram").toArray();
    if(clip.waveform.isEmpty()||clip.waveform.size()>512||clip.spectrum.size()!=128)return false;
    for(const auto v:clip.waveform){
        const auto row=v.toArray();if(row.size()!=2||!row[0].isDouble()||!row[1].isDouble()||
            row[0].toDouble()<-1.01||row[1].toDouble()>1.01||row[0].toDouble()>row[1].toDouble())return false;
    }
    for(const auto v:clip.spectrum){
        const auto row=v.toArray();if(row.size()!=64)return false;
        for(const auto x:row)if(!x.isDouble()||x.toDouble()<0||x.toDouble()>1)return false;
    }
    return true;
}
inline QPixmap render(const Clip& clip,int width=800,int height=260){
    QPixmap pix(width,height);pix.fill(QColor("#20262d"));QPainter p(&pix);
    p.setPen(QColor("#a5b4c5"));p.drawLine(0,65,width,65);
    p.setPen(QColor("#77d9bf"));
    for(qsizetype i=0;i<clip.waveform.size();++i){
        const auto v=clip.waveform[i].toArray();
        const int x=int(i*width/clip.waveform.size());
        p.drawLine(x,65-int(60*v[1].toDouble()),x,65-int(60*v[0].toDouble()));
    }
    for(qsizetype i=0;i<clip.spectrum.size();++i){
        const auto row=clip.spectrum[i].toArray();
        for(qsizetype j=0;j<row.size();++j){
            const double v=row[j].toDouble();
            const int x=int(i*width/clip.spectrum.size()),x2=int((i+1)*width/clip.spectrum.size());
            const int y=height-int((j+1)*128/row.size()),y2=height-int(j*128/row.size());
            p.fillRect(x,y,x2-x,y2-y,QColor::fromHsvF(static_cast<float>(.68-.60*v),.85f,static_cast<float>(.12+.88*v)));
        }
    }
    return pix;
}
inline void show(QWidget* parent,Clip a,Clip b){
    QDialog dialog(parent);dialog.setWindowTitle("Trusted PCM audition | A/B comparison");dialog.resize(850,680);
    auto* layout=new QVBoxLayout(&dialog);
    auto* label=new QLabel("A: original | B: derivative (PCM16 audition only; original files are unchanged)");
    label->setWordWrap(true);layout->addWidget(label);
    auto* image=new QLabel;image->setAlignment(Qt::AlignCenter);layout->addWidget(image);
    auto* choose=new QComboBox;choose->addItems({"A: original","B: derivative"});layout->addWidget(choose);
    auto* progress=new QSlider(Qt::Horizontal);progress->setRange(0,10000);layout->addWidget(progress);
    auto* clock=new QLabel;layout->addWidget(clock);
    auto* row=new QHBoxLayout;layout->addLayout(row);
    auto* play=new QPushButton("Play");auto* pause=new QPushButton("Pause");auto* stop=new QPushButton("Stop");
    row->addWidget(play);row->addWidget(pause);row->addWidget(stop);
    auto* volume=new QSlider(Qt::Horizontal);volume->setRange(0,100);volume->setValue(30);row->addWidget(volume);
    auto* status=new QLabel;layout->addWidget(status);
    QBuffer buffer;std::unique_ptr<QAudioSink> sink;int selected=0;bool started=false;QTimer timer;
    const auto active=[&]()->const Clip&{return selected==0?a:b;};
    const auto position=[&]{return buffer.isOpen()?buffer.pos()/qint64(active().channels*2):qint64(0);};
    const auto load_clip=[&](qint64 frame){
        if(sink){sink->stop();sink.reset();}buffer.close();started=false;
        const auto& c=active();QAudioFormat format;format.setSampleRate(c.rate);format.setChannelCount(c.channels);
        format.setSampleFormat(QAudioFormat::Int16);
        image->setPixmap(render(c));const auto device=QMediaDevices::defaultAudioOutput();
        if(device.isNull()||!device.isFormatSupported(format)){status->setText("No compatible PCM audio output");return;}
        buffer.setData(c.pcm);buffer.open(QIODevice::ReadOnly);
        buffer.seek(std::clamp<qint64>(frame,0,c.frames)*c.channels*2);
        sink=std::make_unique<QAudioSink>(device,format);sink->setVolume(float(volume->value())/100.f);
        status->clear();
    };
    const auto update=[&]{
        const auto& c=active();const auto pos=position();
        if(!progress->isSliderDown())progress->setValue(int(std::clamp<qint64>(pos*10000/c.frames,0,10000)));
        clock->setText(QString("%1 / %2 s").arg(double(pos)/c.rate,0,'f',2).arg(double(c.frames)/c.rate,0,'f',2));
    };
    QObject::connect(play,&QPushButton::clicked,&dialog,[&]{
        if(!sink)return;
        if(position()>=active().frames)load_clip(0);
        if(!sink)return;
        if(started&&sink->state()==QAudio::SuspendedState)sink->resume();
        else if(!started||sink->state()==QAudio::IdleState||sink->state()==QAudio::StoppedState){sink->start(&buffer);started=true;}
    });
    QObject::connect(pause,&QPushButton::clicked,&dialog,[&]{if(sink&&started)sink->suspend();});
    QObject::connect(stop,&QPushButton::clicked,&dialog,[&]{load_clip(0);update();});
    QObject::connect(volume,&QSlider::valueChanged,&dialog,[&](int value){if(sink)sink->setVolume(float(value)/100.f);});
    QObject::connect(progress,&QSlider::sliderReleased,&dialog,[&]{
        const bool playing=sink&&sink->state()==QAudio::ActiveState;
        const auto frame=active().frames*progress->value()/10000;load_clip(frame);
        if(playing&&sink){sink->start(&buffer);started=true;}update();
    });
    QObject::connect(choose,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,[&](int index){
        const double seconds=double(position())/active().rate;const bool playing=sink&&sink->state()==QAudio::ActiveState;
        selected=index;load_clip(qint64(seconds*active().rate));if(playing&&sink){sink->start(&buffer);started=true;}update();
    });
    QObject::connect(&timer,&QTimer::timeout,&dialog,update);timer.start(100);
    load_clip(0);update();dialog.exec();timer.stop();if(sink)sink->stop();
}
}
