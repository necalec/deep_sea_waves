#include "linearshallowwaterstrategy.h"

#include <QCoreApplication>

namespace wavesim {

WaveCalculationStrategyId LinearShallowWaterStrategy::id() const noexcept
{
    return WaveCalculationStrategyId::LinearShallowWater;
}

QString LinearShallowWaterStrategy::stableId() const
{
    return QStringLiteral("linear-shallow-water-rk2-v1");
}

QString LinearShallowWaterStrategy::displayName() const
{
    return QCoreApplication::translate(
        "WaveCalculationStrategy",
        "Линейная мелкая вода · Rusanov/SSPRK2");
}

WavePhysicalParameters
LinearShallowWaterStrategy::physicalParameters() const noexcept
{
    return {};
}

QString LinearShallowWaterStrategy::stageOneShaderFileName() const
{
    return QStringLiteral("wave_stage1.comp.qsb");
}

QString LinearShallowWaterStrategy::stageTwoShaderFileName() const
{
    return QStringLiteral("wave_stage2.comp.qsb");
}

}
