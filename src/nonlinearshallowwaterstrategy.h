#pragma once

#include "rk2shallowwaterstrategy.h"

namespace wavesim {

class NonlinearShallowWaterStrategy final : public Rk2ShallowWaterStrategy
{
public:
    WaveCalculationStrategyId id() const noexcept override;
    QString stableId() const override;
    QString displayName() const override;
    WavePhysicalParameters physicalParameters() const noexcept override;

protected:
    QString stageOneShaderFileName() const override;
    QString stageTwoShaderFileName() const override;
};

}
