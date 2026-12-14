#include "wheelmotion.h"

#include <algorithm>
#include <cmath>

namespace {
// Same ease-in-out timing and retargeting as Retinue's desktop wheel.
constexpr double x1 = 0.42;
constexpr double x2 = 1 - x1;

double bezier(double t, double a, double b)
{
    const double u = 1 - t;
    return 3 * u * t * (u * a + t * b) + t * t * t;
}

double derivative(double t, double a, double b)
{
    const double u = 1 - t;
    return 3 * (u * u * a + 2 * u * t * (b - a) + t * t * (1 - b));
}
}

WheelSegment WheelSegment::start(Sample initial, double target, double interfaceScale, double interval)
{
    const double distance = target - initial.position;
    if (distance == 0)
        return {target, target};

    // Time depends on pending screen travel, independent of book size.
    const double pixels = std::abs(distance) * interfaceScale;
    double duration = std::clamp(0.2 - (pixels - 120) / 3600, 0.1, 0.2);
    // A slow, steady wheel can report eighth-notches farther apart than
    // the usual 200 ms ease. Leave enough of the curve for the next tick
    // to inherit velocity. An isolated click still uses the original ease.
    if (interval > 0 && interval <= 0.28 && pixels <= 160)
        duration = std::clamp(1.6 * interval, duration, 0.34);
    double y1 = 0;
    if (initial.velocity * distance > 0) {
        // Preserve the incoming slope. Shorten the curve near a stop so
        // its first control point never crosses the destination.
        duration = std::min(duration, distance / (initial.velocity * x1));
        y1 = std::min(1.0, initial.velocity * x1 * duration / distance);
    }
    return {initial.position, target, duration, y1};
}

WheelSegment::Sample WheelSegment::sample(double seconds) const
{
    if (seconds >= duration)
        return {target, 0};

    // Invert the time axis. Its slope is at least 0.87 on the whole curve.
    const double progress = seconds / duration;
    double t = progress;
    for (int i = 0; i < 3; ++i)
        t -= (bezier(t, x1, x2) - progress) / derivative(t, x1, x2);
    const double slope = derivative(t, y1, 1) / derivative(t, x1, x2);
    return {std::lerp(from, target, bezier(t, y1, 1)), (target - from) * slope / duration};
}

void WheelMotion::turn(double current, double delta, double minimum, double maximum, double interfaceScale)
{
    if (!delta || maximum <= minimum)
        return;
    const bool active = running();
    WheelSegment::Sample initial{current, 0};
    double base = current;
    const bool continuing = clock.isValid() && (segment.target - segment.from) * delta > 0;
    const double interval = continuing ? clock.nsecsElapsed() * 1e-9 : 0;
    if (active && continuing) {
        // Sample once per event, including when multiple events arrive
        // between two frames. Reversals instead start at the visible offset.
        initial = segment.sample(interval);
        base = segment.target;
    }
    const double target = std::clamp(base + delta, minimum, maximum);
    if (active && target == segment.target)
        return; // Further ticks at a bound must not extend settling time.

    segment = WheelSegment::start(initial, target, interfaceScale, interval);
    if (segment.duration == 0) {
        stop();
        return;
    }
    clock.start();
    animating = true;
    if (!active)
        emit runningChanged();
}

double WheelMotion::advance()
{
    const double seconds = clock.nsecsElapsed() * 1e-9;
    const auto state = segment.sample(seconds);
    if (seconds >= segment.duration) {
        // Keep the last input time across a natural stop. A drag, reversal
        // or other explicit cancellation starts a fresh sequence.
        animating = false;
        emit runningChanged();
    }
    return state.position;
}

void WheelMotion::stop()
{
    clock.invalidate();
    if (animating) {
        animating = false;
        emit runningChanged();
    }
}
