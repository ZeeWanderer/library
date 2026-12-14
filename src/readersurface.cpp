#include "readersurface.h"

#ifdef Q_OS_LINUX
#include <QtGui/private/qhighdpiscaling_p.h>
#include <QtGui/qpa/qplatformwindow_p.h>
#endif

void ReaderSurface::fit(QQuickWindow *window, QRect cover, int reach)
{
    if (!window) return;
#ifdef Q_OS_LINUX
    if (auto *wayland = window->nativeInterface<QNativeInterface::Private::QWaylandWindow>()) {
        // Subtract space already available inside the window. Qt adds these
        // margins to the backing surface while retaining the xdg window size.
        const int available = cover.top() - logicalMargin;
        // Reserve whole strips. This keeps both margins integral at common
        // fractional scale factors and avoids reallocating for every pixel.
        const int needed = cover.isEmpty() ? 0 : std::max(0, reach + 2 - available);
        const int extra = (needed + 7) / 8 * 8;
        const int native = qRound(QHighDpi::toNativeLocalPosition(qreal(extra),window));
        if (native != nativeMargin) {
            nativeMargin = native;
            wayland->setCustomMargins({0,native,0,native});
        }
        if (logicalMargin != extra) {
            cover.translate(0,extra-logicalMargin);
            logicalMargin = extra;
            emit marginChanged();
        }
    }
#endif
    // Desktop clicks still pass through the entire transparent area.
    window->setMask(cover.isEmpty() ? QRegion{} : QRegion(cover));
}
