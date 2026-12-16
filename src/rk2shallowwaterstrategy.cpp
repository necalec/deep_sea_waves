#include "rk2shallowwaterstrategy.h"

namespace wavesim {

namespace {

QString shaderPath(const QString &fileName)
{
    return QStringLiteral(":/deep_sea_waves/shaders/") + fileName;
}

}

bool Rk2ShallowWaterStrategy::supportsCoriolis() const noexcept
{
    return true;
}

WaveShaderSet Rk2ShallowWaterStrategy::shaders() const
{
    return {
        shaderPath(QStringLiteral("wave_init.comp.qsb")),
        shaderPath(QStringLiteral("wave_source.comp.qsb")),
        shaderPath(QStringLiteral("wave_coriolis.comp.qsb")),
        shaderPath(stageOneShaderFileName()),
        shaderPath(stageTwoShaderFileName()),
        shaderPath(QStringLiteral("wave_pack.comp.qsb")),
    };
}

WavePassSequence
Rk2ShallowWaterStrategy::initializationPasses() const noexcept
{
    return makeWavePassSequence(WaveComputePass::Initialize);
}

WavePassSequence Rk2ShallowWaterStrategy::timeStepPasses(
    WaveStepOptions options) const noexcept
{
    if (options.coriolisEnabled && options.hasActiveSources) {
        return makeWavePassSequence(WaveComputePass::ApplyCoriolisHalfStep,
                                    WaveComputePass::ApplySources,
                                    WaveComputePass::StageOne,
                                    WaveComputePass::StageTwo,
                                    WaveComputePass::ApplyCoriolisHalfStep);
    }
    if (options.coriolisEnabled) {
        return makeWavePassSequence(WaveComputePass::ApplyCoriolisHalfStep,
                                    WaveComputePass::StageOne,
                                    WaveComputePass::StageTwo,
                                    WaveComputePass::ApplyCoriolisHalfStep);
    }
    if (options.hasActiveSources) {
        return makeWavePassSequence(WaveComputePass::ApplySources,
                                    WaveComputePass::StageOne,
                                    WaveComputePass::StageTwo);
    }
    return makeWavePassSequence(WaveComputePass::StageOne,
                                WaveComputePass::StageTwo);
}

WavePassSequence Rk2ShallowWaterStrategy::displayPasses() const noexcept
{
    return makeWavePassSequence(WaveComputePass::PackDisplay);
}

}
