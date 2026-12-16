#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace terrain {

inline constexpr std::uint32_t topologyVersion = 1;
inline constexpr std::int16_t noDataHeight = static_cast<std::int16_t>(-32768);

struct TerrainData
{
    int subdivision = 0;
    std::uint32_t topology = 0;
    std::vector<std::int16_t> signedHeightsMeters;
    std::string sourceDescription;
    std::int16_t minimumHeight = 0;
    std::int16_t maximumHeight = 0;
};

using ProgressCallback = std::function<void(float)>;

bool save(const std::filesystem::path &path,
          int subdivision,
          const std::vector<std::int16_t> &signedHeightsMeters,
          const std::string &sourceDescription,
          std::string &error,
          const ProgressCallback &progress = {});

bool load(const std::filesystem::path &path,
          int expectedSubdivision,
          std::uint64_t expectedCellCount,
          TerrainData &result,
          std::string &error,
          const ProgressCallback &progress = {});

bool loadForSubdivision(const std::filesystem::path &path,
                        int targetSubdivision,
                        std::uint64_t targetCellCount,
                        TerrainData &result,
                        std::string &error,
                        const ProgressCallback &progress = {});

}
