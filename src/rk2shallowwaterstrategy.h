#pragma once

#include "wavesimulationstrategy.h"

namespace wavesim {

class Rk2ShallowWaterStrategy : public WaveCalculationStrategy
{
public:
    bool supportsCoriolis() const noexcept final;
    WaveShaderSet shaders() const final;
    WavePassSequence initializationPasses() const noexcept final;
    WavePassSequence timeStepPasses(
        WaveStepOptions options) const noexcept final;
    WavePassSequence displayPasses() const noexcept final;

protected:
    virtual QString stageOneShaderFileName() const = 0;
    virtual QString stageTwoShaderFileName() const = 0;
};

}
