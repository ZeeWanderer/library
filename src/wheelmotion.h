#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QtQml/qqmlregistration.h>

// Positions are in GridView coordinates. Velocity is in those points per second.
struct WheelSegment {
    struct Sample { double position, velocity; };
    static WheelSegment start(Sample initial, double target, double interfaceScale, double interval = 0);
    Sample sample(double seconds) const;

    double from = 0;
    double target = 0;
    double duration = 0;
    double y1 = 0;
};

class WheelMotion : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
public:
    bool running() const { return animating; }
    Q_INVOKABLE void turn(double current, double delta, double minimum, double maximum, double interfaceScale);
    Q_INVOKABLE double advance();
    Q_INVOKABLE void stop();
signals:
    void runningChanged();
private:
    bool animating = false;
    QElapsedTimer clock;
    WheelSegment segment;
};
