#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace globe {

struct Vec3
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct GeographicCoordinate
{
    double latitudeDegrees = 0.0;
    double longitudeDegrees = 0.0;
};

struct IcosphereCell
{
    using Index = std::uint32_t;
    static constexpr Index invalidIndex = std::numeric_limits<Index>::max();

    std::array<Index, 3> neighbours{
        invalidIndex, invalidIndex, invalidIndex};
    std::array<Index, 3> vertices{};
};

class Icosphere
{
public:
    using Index = IcosphereCell::Index;
    using ProgressCallback = std::function<void(float)>;
    static constexpr int minimumInteractiveSubdivisionLevel = 8;
    static constexpr int defaultSubdivisionLevel = 11;
    static constexpr int maximumSubdivisionLevel = 11;
    static_assert(minimumInteractiveSubdivisionLevel >= 0
                  && minimumInteractiveSubdivisionLevel
                         <= defaultSubdivisionLevel
                  && defaultSubdivisionLevel <= maximumSubdivisionLevel);

    explicit Icosphere(int subdivisionLevel = 3,
                       ProgressCallback progress = {},
                       bool initializeProceduralTerrain = true,
                       bool validateTopology = true);

    int subdivisionLevel() const noexcept { return subdivisionLevel_; }
    const std::vector<Vec3> &vertices() const noexcept { return vertices_; }
    const std::vector<IcosphereCell> &cells() const noexcept { return cells_; }
    const IcosphereCell *neighbour(const IcosphereCell &cell,
                                   std::size_t edge) const noexcept;
    Index cellIndex(const IcosphereCell &cell) const noexcept;

    bool isClosed() const noexcept { return closed_; }
    float minimumDepth() const noexcept { return minimumDepth_; }
    float maximumDepth() const noexcept { return maximumDepth_; }
    float maximumElevation() const noexcept { return maximumElevation_; }
    std::size_t landCellCount() const noexcept { return landCellCount_; }
    std::int16_t signedHeight(const IcosphereCell &cell) const noexcept;
    float depth(const IcosphereCell &cell) const noexcept;
    float elevation(const IcosphereCell &cell) const noexcept;
    bool isLand(const IcosphereCell &cell) const noexcept;
    Vec3 cellCenter(const IcosphereCell &cell) const noexcept;
    const IcosphereCell *cellAtDirection(Vec3 direction) const noexcept;
    const IcosphereCell *cellAtGeographicCoordinate(double latitudeDegrees,
                                                     double longitudeDegrees) const noexcept;
    bool applySignedHeights(std::vector<std::int16_t> signedHeightsMeters) noexcept;
    void generateProceduralHeights(const ProgressCallback &progress = {});

    static Vec3 directionFromGeographicCoordinate(double latitudeDegrees,
                                                   double longitudeDegrees) noexcept;
    static GeographicCoordinate geographicCoordinateFromDirection(Vec3 direction) noexcept;

private:
    using Face = std::array<Index, 3>;

    struct TerrainSample
    {
        float depthMeters = 0.0f;
        float elevationMeters = 0.0f;
        bool isLand = false;
    };

    static Vec3 normalized(Vec3 value);
    static TerrainSample proceduralTerrain(const Vec3 &position);
    void updateTerrainStatistics() noexcept;
    void build(int subdivisionLevel,
               bool initializeProceduralTerrain,
               bool validateTopology,
               const ProgressCallback &progress);
    bool validateClosed(const ProgressCallback &progress = {}) const;

    int subdivisionLevel_ = 0;
    std::vector<Vec3> vertices_;
    std::vector<IcosphereCell> cells_;
    std::vector<std::int16_t> signedHeightsMeters_;
    bool closed_ = false;
    float minimumDepth_ = 0.0f;
    float maximumDepth_ = 0.0f;
    float maximumElevation_ = 0.0f;
    std::size_t landCellCount_ = 0;
};

}
