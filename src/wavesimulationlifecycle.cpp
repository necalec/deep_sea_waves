#include "wavesimulationlifecycle.h"

namespace wavesim {

bool WaveSimulationLifecycle::cancel(PendingAction action) noexcept
{
    if (pendingAction_ != action)
        return false;
    pendingAction_ = PendingAction::None;
    return true;
}

WaveSimulationLifecycle::PendingAction
WaveSimulationLifecycle::takePendingAction() noexcept
{
    const PendingAction action = pendingAction_;
    pendingAction_ = PendingAction::None;
    return action;
}

double WaveSimulationLifecycle::realTimeSeconds() const noexcept
{
    const qint64 activeMilliseconds =
        activeRealTime_.isValid() ? activeRealTime_.elapsed() : 0;
    return static_cast<double>(accumulatedRealMilliseconds_
                               + activeMilliseconds)
           / 1000.0;
}

void WaveSimulationLifecycle::resetRealTime() noexcept
{
    accumulatedRealMilliseconds_ = 0;
    activeRealTime_.invalidate();
}

void WaveSimulationLifecycle::setRealTimeRunning(bool running) noexcept
{
    if (running) {
        if (!activeRealTime_.isValid())
            activeRealTime_.start();
        return;
    }
    if (!activeRealTime_.isValid())
        return;
    accumulatedRealMilliseconds_ += activeRealTime_.elapsed();
    activeRealTime_.invalidate();
}

}
