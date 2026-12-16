#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sources {

struct GeographicPoint
{
    double latitudeDegrees = 0.0;
    double longitudeDegrees = 0.0;
};

enum class VerticalDirection : std::int8_t
{
    Lowering = -1,
    Rising = 1,
};

struct MotionInterval
{
    std::uint32_t startTimeSeconds = 0;
    std::uint32_t endTimeSeconds = 1;
    VerticalDirection direction = VerticalDirection::Rising;
    double heightMeters = 1.0;
};

struct SourceBlock
{
    std::array<GeographicPoint, 4> corners{};
    std::vector<MotionInterval> intervals{{}};
};

bool validate(const SourceBlock &block, std::string &error);

bool save(const std::filesystem::path &path,
          const std::vector<SourceBlock> &blocks,
          std::string &error);

bool load(const std::filesystem::path &path,
          std::vector<SourceBlock> &blocks,
          std::string &error);

}
