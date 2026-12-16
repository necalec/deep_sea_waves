#pragma once

#include "wavesimulationstrategy.h"

#include <memory>
#include <vector>

namespace wavesim {

class WaveCalculationStrategyRegistry final
{
public:
    using StrategyPtr = std::shared_ptr<const WaveCalculationStrategy>;
    using StrategyList = std::vector<StrategyPtr>;

    static const WaveCalculationStrategyRegistry &instance();

    const StrategyList &strategies() const noexcept;
    StrategyPtr find(WaveCalculationStrategyId id) const noexcept;
    StrategyPtr find(const QString &stableId) const noexcept;

private:
    WaveCalculationStrategyRegistry();
    void add(StrategyPtr strategy);

    StrategyList strategies_;
};

WaveCalculationStrategyRegistry::StrategyPtr waveCalculationStrategy(
    WaveCalculationStrategyId id);
const WaveCalculationStrategyRegistry::StrategyList &
availableWaveCalculationStrategies();
WaveCalculationStrategyRegistry::StrategyPtr defaultWaveCalculationStrategy();

}
