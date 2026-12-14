#pragma once

#include <QQuickWindow>
#include <QtQml/qqmlregistration.h>

// A window may draw beyond its compositor geometry, like a drop shadow.
class ReaderSurface : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int margin READ margin NOTIFY marginChanged)
public:
    int margin() const { return logicalMargin; }
    Q_INVOKABLE void fit(QQuickWindow *window, QRect cover, int reach);
signals:
    void marginChanged();
private:
    int logicalMargin = 0;
    int nativeMargin = 0;
};
