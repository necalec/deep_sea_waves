#pragma once

#include "wavesimulationgpu.h"

#include <cstdint>
#include <memory>
#include <string>

namespace wavesim {

struct WaveSimulationPreparationResult
{
    std::shared_ptr<const Upload> upload;
    WaveCalculationStrategyId strategyId = defaultWaveCalculationStrategyId;
    std::uint64_t meshRevision = 0;
    std::string error;
    bool levelUnsupported = false;
};

WaveSimulationPreparationResult prepareWaveSimulation(
    std::shared_ptr<const globe::Icosphere> mesh,
    std::shared_ptr<const WaveCalculationStrategy> strategy,
    std::uint64_t meshRevision) noexcept;

}
