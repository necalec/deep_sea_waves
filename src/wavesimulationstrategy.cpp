#include "wavesimulationstrategy.h"

#include <cmath>

namespace wavesim {

namespace {

bool reject(const QString &reason, QString *errorMessage)
{
    if (errorMessage)
        *errorMessage = reason;
    return false;
}

bool validSequence(const WavePassSequence &sequence)
{
    return sequence.count > 0 && sequence.count <= WavePassSequence::capacity;
}

}

bool validateWaveCalculationStrategy(const WaveCalculationStrategy &strategy,
                                     QString *errorMessage)
{
    if (strategy.stableId().trimmed().isEmpty())
        return reject(QStringLiteral("stableId is empty"), errorMessage);
    if (strategy.displayName().trimmed().isEmpty())
        return reject(QStringLiteral("displayName is empty"), errorMessage);

    const WavePhysicalParameters physical = strategy.physicalParameters();
    const auto positiveFinite = [](float value) {
        return std::isfinite(value) && value > 0.0f;
    };
    if (!positiveFinite(physical.gravityMetresPerSecondSquared)
        || !positiveFinite(physical.earthRadiusMetres)
        || !positiveFinite(physical.cflNumber)
        || !positiveFinite(physical.minimumTimeStepSeconds)
        || !positiveFinite(physical.maximumTimeStepSeconds)
        || physical.maximumTimeStepSeconds < physical.minimumTimeStepSeconds
        || !positiveFinite(physical.minimumWaterDepthMetres)
        || physical.localWorkgroupSize == 0U
        || !std::isfinite(physical.earthAngularVelocityRadiansPerSecond)
        || physical.earthAngularVelocityRadiansPerSecond < 0.0f
        || !std::isfinite(physical.linearDampingCoefficient)
        || physical.linearDampingCoefficient < 0.0f) {
        return reject(QStringLiteral("physical parameters are invalid"),
                      errorMessage);
    }

    const WaveShaderSet shaders = strategy.shaders();
    if (shaders.initialize.isEmpty() || shaders.applySources.isEmpty()
        || shaders.stageOne.isEmpty() || shaders.stageTwo.isEmpty()
        || shaders.packDisplay.isEmpty()
        || (strategy.supportsCoriolis() && shaders.applyCoriolis.isEmpty())) {
        return reject(QStringLiteral("one or more required shaders are missing"),
                      errorMessage);
    }

    if (!validSequence(strategy.initializationPasses())
        || !validSequence(strategy.displayPasses())) {
        return reject(QStringLiteral("initialization or display plan is empty"),
                      errorMessage);
    }
    for (const bool sourceEnabled : {false, true}) {
        for (const bool coriolisEnabled : {false, true}) {
            if (!validSequence(strategy.timeStepPasses(
                    {sourceEnabled,
                     coriolisEnabled && strategy.supportsCoriolis()}))) {
                return reject(QStringLiteral("time-step plan is empty"),
                              errorMessage);
            }
        }
    }

    if (errorMessage)
        errorMessage->clear();
    return true;
}

}
