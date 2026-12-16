#include "wavesimulationpreparation.h"

#include <exception>

namespace wavesim {

WaveSimulationPreparationResult prepareWaveSimulation(
    std::shared_ptr<const globe::Icosphere> mesh,
    std::shared_ptr<const WaveCalculationStrategy> strategy,
    std::uint64_t meshRevision) noexcept
{
    WaveSimulationPreparationResult result;
    result.meshRevision = meshRevision;
    if (strategy)
        result.strategyId = strategy->id();
    else {
        result.error = "unknown wave calculation strategy";
        return result;
    }
    if (!mesh) {
        result.error = "the current map has no mesh";
        return result;
    }
    if (mesh->subdivisionLevel() > maximumMonolithicSubdivisionLevel) {
        result.levelUnsupported = true;
        return result;
    }

    try {
        result.upload = buildUpload(*mesh, *strategy);
        if (!result.upload)
            result.error = "wave upload preparation returned no data";
    } catch (const std::exception &error) {
        result.error = error.what();
    } catch (...) {
        result.error = "unknown wave upload preparation failure";
    }
    return result;
}

}
