#pragma once

#include <QString>

#include <array>
#include <cstddef>
#include <cstdint>

namespace wavesim {

enum class WaveComputePass
{
    Initialize,
    ApplySources,
    ApplyCoriolisHalfStep,
    StageOne,
    StageTwo,
    PackDisplay,
};

struct WavePassSequence
{
    static constexpr std::size_t capacity = 6;

    std::array<WaveComputePass, capacity> passes{};
    std::size_t count = 0;

    const WaveComputePass *begin() const noexcept { return passes.data(); }
    const WaveComputePass *end() const noexcept
    {
        return passes.data() + count;
    }
};

template<typename... Passes>
constexpr WavePassSequence makeWavePassSequence(Passes... passes) noexcept
{
    static_assert(sizeof...(passes) <= WavePassSequence::capacity,
                  "A wave strategy pass sequence exceeds its fixed capacity");
    return {{{passes...}}, sizeof...(passes)};
}

struct WavePhysicalParameters
{
    float gravityMetresPerSecondSquared = 9.80665f;
    float earthRadiusMetres = 6'371'000.0f;
    float earthAngularVelocityRadiansPerSecond = 7.2921159e-5f;
    float cflNumber = 0.35f;
    float minimumTimeStepSeconds = 0.01f;
    float maximumTimeStepSeconds = 1.0f;
    float linearDampingCoefficient = 0.0f;
    float minimumWaterDepthMetres = 0.05f;
    std::uint32_t localWorkgroupSize = 128U;
};

struct WaveShaderSet
{
    QString initialize;
    QString applySources;
    QString applyCoriolis;
    QString stageOne;
    QString stageTwo;
    QString packDisplay;
};

struct WaveStepOptions
{
    bool hasActiveSources = false;
    bool coriolisEnabled = false;
};

enum class WaveCalculationStrategyId : int
{
    LinearShallowWater = 0,
    NonlinearShallowWater = 1,
};

class WaveCalculationStrategy
{
public:
    virtual ~WaveCalculationStrategy() = default;

    virtual WaveCalculationStrategyId id() const noexcept = 0;
    virtual QString stableId() const = 0;
    virtual QString displayName() const = 0;
    virtual bool supportsCoriolis() const noexcept = 0;
    virtual WavePhysicalParameters physicalParameters() const noexcept = 0;
    virtual WaveShaderSet shaders() const = 0;

    virtual WavePassSequence initializationPasses() const noexcept = 0;
    virtual WavePassSequence timeStepPasses(
        WaveStepOptions options) const noexcept = 0;
    virtual WavePassSequence displayPasses() const noexcept = 0;
};

inline constexpr WaveCalculationStrategyId
    defaultWaveCalculationStrategyId =
        WaveCalculationStrategyId::LinearShallowWater;

bool validateWaveCalculationStrategy(const WaveCalculationStrategy &strategy,
                                     QString *errorMessage = nullptr);

}
