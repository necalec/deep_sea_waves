#include "wavesimulationregistry.h"

#include "linearshallowwaterstrategy.h"
#include "nonlinearshallowwaterstrategy.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace wavesim {

const WaveCalculationStrategyRegistry &
WaveCalculationStrategyRegistry::instance()
{
    static const WaveCalculationStrategyRegistry registry;
    return registry;
}

WaveCalculationStrategyRegistry::WaveCalculationStrategyRegistry()
{
    add(std::make_shared<LinearShallowWaterStrategy>());
    add(std::make_shared<NonlinearShallowWaterStrategy>());
}

void WaveCalculationStrategyRegistry::add(StrategyPtr strategy)
{
    if (!strategy)
        throw std::logic_error("Cannot register a null wave strategy");

    QString validationError;
    if (!validateWaveCalculationStrategy(*strategy, &validationError)) {
        throw std::logic_error(
            QStringLiteral("Invalid wave strategy '%1': %2")
                .arg(strategy->stableId(), validationError)
                .toStdString());
    }

    const auto duplicate = std::find_if(
        strategies_.cbegin(), strategies_.cend(),
        [&strategy](const StrategyPtr &registered) {
            return registered->id() == strategy->id()
                   || registered->stableId() == strategy->stableId();
        });
    if (duplicate != strategies_.cend()) {
        throw std::logic_error(
            QStringLiteral("Duplicate wave strategy id: %1")
                .arg(strategy->stableId())
                .toStdString());
    }
    strategies_.push_back(std::move(strategy));
}

const WaveCalculationStrategyRegistry::StrategyList &
WaveCalculationStrategyRegistry::strategies() const noexcept
{
    return strategies_;
}

WaveCalculationStrategyRegistry::StrategyPtr
WaveCalculationStrategyRegistry::find(WaveCalculationStrategyId id) const noexcept
{
    const auto it = std::find_if(
        strategies_.cbegin(), strategies_.cend(),
        [id](const StrategyPtr &strategy) { return strategy->id() == id; });
    return it == strategies_.cend() ? StrategyPtr{} : *it;
}

WaveCalculationStrategyRegistry::StrategyPtr
WaveCalculationStrategyRegistry::find(const QString &stableId) const noexcept
{
    const auto it = std::find_if(
        strategies_.cbegin(), strategies_.cend(),
        [&stableId](const StrategyPtr &strategy) {
            return strategy->stableId() == stableId;
        });
    return it == strategies_.cend() ? StrategyPtr{} : *it;
}

WaveCalculationStrategyRegistry::StrategyPtr waveCalculationStrategy(
    WaveCalculationStrategyId id)
{
    return WaveCalculationStrategyRegistry::instance().find(id);
}

const WaveCalculationStrategyRegistry::StrategyList &
availableWaveCalculationStrategies()
{
    return WaveCalculationStrategyRegistry::instance().strategies();
}

WaveCalculationStrategyRegistry::StrategyPtr defaultWaveCalculationStrategy()
{
    return waveCalculationStrategy(defaultWaveCalculationStrategyId);
}

}
