#include "nonlinearshallowwaterstrategy.h"

#include <QCoreApplication>

namespace wavesim {

WaveCalculationStrategyId NonlinearShallowWaterStrategy::id() const noexcept
{
    return WaveCalculationStrategyId::NonlinearShallowWater;
}

QString NonlinearShallowWaterStrategy::stableId() const
{
    return QStringLiteral("nonlinear-shallow-water-rk2-v1");
}

QString NonlinearShallowWaterStrategy::displayName() const
{
    return QCoreApplication::translate(
        "WaveCalculationStrategy",
        "Нелинейные уравнения мелкой воды (Saint-Venant) · Rusanov/SSPRK2");
}

WavePhysicalParameters
NonlinearShallowWaterStrategy::physicalParameters() const noexcept
{
    WavePhysicalParameters parameters;
    parameters.cflNumber = 0.25f;
    parameters.minimumWaterDepthMetres = 0.05f;
    return parameters;
}

QString NonlinearShallowWaterStrategy::stageOneShaderFileName() const
{
    return QStringLiteral("wave_nonlinear_stage1.comp.qsb");
}

QString NonlinearShallowWaterStrategy::stageTwoShaderFileName() const
{
    return QStringLiteral("wave_nonlinear_stage2.comp.qsb");
}

}
