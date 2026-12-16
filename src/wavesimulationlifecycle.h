#pragma once

#include <QElapsedTimer>

namespace wavesim {

class WaveSimulationLifecycle final
{
public:
    enum class PendingAction
    {
        None,
        InitializePointSource,
        StartFromBlocks,
        Resume,
    };

    PendingAction pendingAction() const noexcept { return pendingAction_; }
    bool isPending(PendingAction action) const noexcept
    {
        return pendingAction_ == action;
    }
    void request(PendingAction action) noexcept { pendingAction_ = action; }
    bool cancel(PendingAction action) noexcept;
    PendingAction takePendingAction() noexcept;
    void clearPendingAction() noexcept { pendingAction_ = PendingAction::None; }

    double realTimeSeconds() const noexcept;
    void resetRealTime() noexcept;
    void setRealTimeRunning(bool running) noexcept;

private:
    PendingAction pendingAction_ = PendingAction::None;
    QElapsedTimer activeRealTime_;
    qint64 accumulatedRealMilliseconds_ = 0;
};

}
