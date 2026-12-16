#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace waveabs {

inline constexpr std::uint32_t currentFormatVersion = 1;
inline constexpr int maximumSupportedSubdivision = 12;
inline constexpr std::uint64_t maximumStoredCellCount = 335'544'320ULL;
inline constexpr float maximumStoredHeightMeters = 1'000'000'000.0f;
inline constexpr double maximumStoredSimulationTimeSeconds = 1.0e12;
inline constexpr std::uint32_t maximumStoredMareographCount = 1'000'000U;
inline constexpr std::uint32_t maximumStoredSnapshotCount = 1'000'000U;
inline constexpr std::uint32_t maximumStoredNameBytes = 4'096U;

struct MeshIdentity
{
    int subdivision = 0;
    std::uint64_t cellCount = 0;
    std::uint32_t topologyVersion = 0;
    std::uint64_t bathymetryFingerprint = 0;
};

class BathymetryFingerprintBuilder
{
public:
    void appendSignedHeight(std::int16_t signedHeightMeters) noexcept;
    std::uint64_t value() const noexcept { return hash_; }
    std::uint64_t cellCount() const noexcept { return cellCount_; }

private:
    std::uint64_t hash_ = 14695981039346656037ULL;
    std::uint64_t cellCount_ = 0;
};

std::uint64_t computeBathymetryFingerprint(
    const std::vector<std::int16_t> &signedHeightsMeters) noexcept;

struct MaximumHeightData
{
    MeshIdentity mesh;
    double simulationTimeSeconds = 0.0;
    std::vector<float> maximumAbsoluteHeightMeters;
    float maximumHeightMeters = 0.0f;

    std::uint32_t snapshotIntervalSeconds = 0;

    struct MareographSeries
    {
        std::string name;
        double latitudeDegrees = 0.0;
        double longitudeDegrees = 0.0;
        std::vector<double> timeSeconds;
        std::vector<float> heightMeters;
    };

    struct WaveSnapshot
    {
        double simulationTimeSeconds = 0.0;
        std::uint32_t cellLevelShift = 0;
        std::vector<std::uint32_t> cellIndices;
        std::vector<float> heightMeters;
        float maximumAbsoluteHeightMeters = 0.0f;
    };

    std::vector<MareographSeries> mareographs;
    std::vector<WaveSnapshot> snapshots;
};

using ProgressCallback = std::function<void(float)>;

bool fullSphereCellCount(int subdivision, std::uint64_t &cellCount) noexcept;

bool validate(const MaximumHeightData &data, std::string &error);

bool save(const std::filesystem::path &path,
          const MaximumHeightData &data,
          std::string &error,
          const ProgressCallback &progress = {});

bool load(const std::filesystem::path &path,
          MaximumHeightData &result,
          std::string &error,
          const ProgressCallback &progress = {});

bool loadForMesh(const std::filesystem::path &path,
                 const MeshIdentity &expectedMesh,
                 MaximumHeightData &result,
                 std::string &error,
                 const ProgressCallback &progress = {});

}
