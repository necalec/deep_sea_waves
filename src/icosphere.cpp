#include "icosphere.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace globe {
namespace {

using EdgeKey = std::uint64_t;

EdgeKey edgeKey(Icosphere::Index first, Icosphere::Index second) noexcept
{
    const auto low = std::min(first, second);
    const auto high = std::max(first, second);
    return (static_cast<EdgeKey>(low) << 32U) | static_cast<EdgeKey>(high);
}

double dot(const Vec3 &left, const Vec3 &right) noexcept
{
    return left.x * right.x + left.y * right.y + left.z * right.z;
}

Vec3 cross(const Vec3 &left, const Vec3 &right) noexcept
{
    return {
        left.y * right.z - left.z * right.y,
        left.z * right.x - left.x * right.z,
        left.x * right.y - left.y * right.x,
    };
}

Vec3 subtract(const Vec3 &left, const Vec3 &right) noexcept
{
    return {left.x - right.x, left.y - right.y, left.z - right.z};
}

struct TopologyFace
{
    using Index = Icosphere::Index;
    static constexpr Index invalidIndex = std::numeric_limits<Index>::max();

    std::array<Index, 3> vertices{};
    std::array<Index, 3> neighbours{invalidIndex, invalidIndex, invalidIndex};
};

std::size_t neighbourEdge(const TopologyFace &face, Icosphere::Index neighbour) noexcept
{
    const auto found = std::find(face.neighbours.begin(), face.neighbours.end(), neighbour);
    return static_cast<std::size_t>(std::distance(face.neighbours.begin(), found));
}

void connectBaseFaces(std::vector<TopologyFace> &faces)
{
    for (std::size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
        for (std::size_t edge = 0; edge < 3; ++edge) {
            if (faces[faceIndex].neighbours[edge] != TopologyFace::invalidIndex)
                continue;

            const EdgeKey wanted = edgeKey(faces[faceIndex].vertices[edge],
                                           faces[faceIndex].vertices[(edge + 1U) % 3U]);
            bool connected = false;
            for (std::size_t otherIndex = faceIndex + 1;
                 otherIndex < faces.size() && !connected;
                 ++otherIndex) {
                for (std::size_t otherEdge = 0; otherEdge < 3; ++otherEdge) {
                    if (edgeKey(faces[otherIndex].vertices[otherEdge],
                                faces[otherIndex].vertices[(otherEdge + 1U) % 3U])
                        != wanted) {
                        continue;
                    }
                    faces[faceIndex].neighbours[edge] = static_cast<Icosphere::Index>(otherIndex);
                    faces[otherIndex].neighbours[otherEdge] =
                        static_cast<Icosphere::Index>(faceIndex);
                    connected = true;
                    break;
                }
            }
            if (!connected)
                throw std::logic_error("Base icosahedron contains a boundary edge");
        }
    }
}

}

Icosphere::Icosphere(int subdivisionLevel,
                     ProgressCallback progress,
                     bool initializeProceduralTerrain,
                     bool validateTopology)
{
    build(std::clamp(subdivisionLevel, 0, maximumSubdivisionLevel),
          initializeProceduralTerrain,
          validateTopology,
          progress);
}

Vec3 Icosphere::normalized(Vec3 value)
{
    const double length = std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z);
    if (length <= std::numeric_limits<double>::epsilon())
        throw std::invalid_argument("Cannot normalize a zero vector");

    value.x /= length;
    value.y /= length;
    value.z /= length;
    return value;
}

Icosphere::TerrainSample Icosphere::proceduralTerrain(const Vec3 &position)
{
    struct ContinentBlob
    {
        double latitude;
        double longitude;
        double latitudeRadius;
        double longitudeRadius;
    };

    constexpr double pi = 3.14159265358979323846;
    constexpr auto radians = [](double degrees) {
        return degrees * 3.14159265358979323846 / 180.0;
    };
    constexpr std::array<ContinentBlob, 13> blobs = {{
        {radians(49.0), radians(-108.0), radians(30.0), radians(43.0)},
        {radians(25.0), radians(-96.0), radians(18.0), radians(24.0)},
        {radians(-13.0), radians(-61.0), radians(31.0), radians(18.0)},
        {radians(-39.0), radians(-68.0), radians(17.0), radians(11.0)},
        {radians(52.0), radians(62.0), radians(27.0), radians(70.0)},
        {radians(24.0), radians(79.0), radians(19.0), radians(17.0)},
        {radians(7.0), radians(20.0), radians(35.0), radians(24.0)},
        {radians(-25.0), radians(134.0), radians(17.0), radians(25.0)},
        {radians(72.0), radians(-41.0), radians(13.0), radians(20.0)},
        {radians(36.0), radians(138.0), radians(8.0), radians(9.0)},
        {radians(-5.0), radians(145.0), radians(8.0), radians(15.0)},
        {radians(57.0), radians(-4.0), radians(8.0), radians(7.0)},
        {radians(64.0), radians(25.0), radians(10.0), radians(18.0)},
    }};

    const double latitude = std::asin(std::clamp(position.y, -1.0, 1.0));
    const double longitude = std::atan2(position.z, position.x);
    double landField = -10.0;

    for (const ContinentBlob &blob : blobs) {
        double longitudeDelta = longitude - blob.longitude;
        longitudeDelta = std::remainder(longitudeDelta, 2.0 * pi);
        longitudeDelta *= std::max(0.28, std::cos((latitude + blob.latitude) * 0.5));
        const double latitudeDelta = (latitude - blob.latitude) / blob.latitudeRadius;
        const double scaledLongitude = longitudeDelta / blob.longitudeRadius;
        const double distance = std::sqrt(latitudeDelta * latitudeDelta
                                          + scaledLongitude * scaledLongitude);
        landField = std::max(landField, 1.0 - distance);
    }

    const double antarcticaEdge = radians(-68.0)
                                  + radians(4.0) * std::sin(5.0 * longitude + 0.6)
                                  + radians(2.0) * std::sin(11.0 * longitude - 0.9);
    if (latitude < antarcticaEdge)
        landField = std::max(landField, (antarcticaEdge - latitude) / radians(20.0));

    const double coastDetail = 0.10 * std::sin(9.0 * longitude + 5.0 * latitude)
                               + 0.06 * std::sin(17.0 * longitude - 8.0 * latitude)
                               + 0.035 * std::cos(29.0 * longitude + 13.0 * latitude);
    landField += coastDetail;

    TerrainSample result;
    if (landField >= 0.0) {
        const double inland = std::clamp(landField / 0.85, 0.0, 1.0);
        const double mountainDetail = 0.5 + 0.5 * std::sin(16.0 * longitude
                                                          - 11.0 * latitude
                                                          + 2.0 * position.x);
        result.isLand = true;
        result.elevationMeters = static_cast<float>(25.0
                                                    + 6900.0 * std::pow(inland, 1.45)
                                                    + 1900.0 * inland * mountainDetail);
        return result;
    }

    const double distanceFromCoast = std::clamp(-landField / 1.45, 0.0, 1.0);
    const double trench = std::pow(std::abs(std::sin(5.0 * longitude
                                                    + 7.0 * latitude
                                                    - 1.3)),
                                   9.0);
    result.depthMeters = static_cast<float>(120.0
                                            + 7600.0 * std::pow(distanceFromCoast, 0.68)
                                            + 3300.0 * distanceFromCoast * trench);
    result.depthMeters = std::min(result.depthMeters, 11000.0f);
    return result;
}

void Icosphere::build(int subdivisionLevel,
                      bool initializeProceduralTerrain,
                      bool validateTopology,
                      const ProgressCallback &progress)
{
    auto reportProgress = [&progress](float value) {
        if (progress)
            progress(std::clamp(value, 0.0f, 1.0f));
    };

    subdivisionLevel_ = subdivisionLevel;
    closed_ = false;
    reportProgress(0.0f);

    constexpr double goldenRatio = 1.6180339887498948482;
    vertices_ = {
        normalized({-1.0, goldenRatio, 0.0}),
        normalized({1.0, goldenRatio, 0.0}),
        normalized({-1.0, -goldenRatio, 0.0}),
        normalized({1.0, -goldenRatio, 0.0}),
        normalized({0.0, -1.0, goldenRatio}),
        normalized({0.0, 1.0, goldenRatio}),
        normalized({0.0, -1.0, -goldenRatio}),
        normalized({0.0, 1.0, -goldenRatio}),
        normalized({goldenRatio, 0.0, -1.0}),
        normalized({goldenRatio, 0.0, 1.0}),
        normalized({-goldenRatio, 0.0, -1.0}),
        normalized({-goldenRatio, 0.0, 1.0}),
    };
    const std::uint64_t expectedCellCount = 20ULL << (subdivisionLevel_ * 2);
    const std::uint64_t expectedVertexCount = expectedCellCount / 2ULL + 2ULL;
    if (expectedVertexCount > std::numeric_limits<Index>::max())
        throw std::length_error("Icosphere vertex index exceeds 32-bit storage");
    vertices_.reserve(static_cast<std::size_t>(expectedVertexCount));

    std::vector<TopologyFace> faces = {
        {{{0, 11, 5}}}, {{{0, 5, 1}}}, {{{0, 1, 7}}}, {{{0, 7, 10}}},
        {{{0, 10, 11}}}, {{{1, 5, 9}}}, {{{5, 11, 4}}}, {{{11, 10, 2}}},
        {{{10, 7, 6}}}, {{{7, 1, 8}}}, {{{3, 9, 4}}}, {{{3, 4, 2}}},
        {{{3, 2, 6}}}, {{{3, 6, 8}}}, {{{3, 8, 9}}}, {{{4, 9, 5}}},
        {{{2, 4, 11}}}, {{{6, 2, 10}}}, {{{8, 6, 7}}}, {{{9, 8, 1}}},
    };

    for (auto &face : faces) {
        const Vec3 &a = vertices_[face.vertices[0]];
        const Vec3 &b = vertices_[face.vertices[1]];
        const Vec3 &c = vertices_[face.vertices[2]];
        if (dot(cross(subtract(b, a), subtract(c, a)), a) < 0.0)
            std::swap(face.vertices[1], face.vertices[2]);
    }
    connectBaseFaces(faces);

    bool finalTopologyBuiltDirectly = false;
    for (int level = 0; level < subdivisionLevel_; ++level) {
        const float levelProgressStart =
            0.05f + 0.25f * static_cast<float>(level)
                        / static_cast<float>(std::max(1, subdivisionLevel_));
        const float levelProgressSpan =
            0.25f / static_cast<float>(std::max(1, subdivisionLevel_));
        const std::size_t newVertexCount = faces.size() * 3U / 2U;
        if (vertices_.size() + newVertexCount
            > static_cast<std::size_t>(std::numeric_limits<Index>::max())) {
            throw std::length_error("Icosphere vertex index exceeds 32-bit storage");
        }
        vertices_.reserve(vertices_.size() + newVertexCount);

        std::vector<std::array<Index, 3>> midpoints(faces.size());
        for (std::size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
            const TopologyFace &face = faces[faceIndex];
            for (std::size_t edge = 0; edge < 3; ++edge) {
                const Index otherIndex = face.neighbours[edge];
                if (faceIndex > otherIndex)
                    continue;

                const std::size_t otherEdge = neighbourEdge(faces[otherIndex],
                                                             static_cast<Index>(faceIndex));
                if (otherEdge >= 3)
                    throw std::logic_error("Icosphere neighbour relation is not reciprocal");

                const Vec3 &a = vertices_[face.vertices[edge]];
                const Vec3 &b = vertices_[face.vertices[(edge + 1U) % 3U]];
                const Index midpoint = static_cast<Index>(vertices_.size());
                vertices_.push_back(normalized({(a.x + b.x) * 0.5,
                                                (a.y + b.y) * 0.5,
                                                (a.z + b.z) * 0.5}));
                midpoints[faceIndex][edge] = midpoint;
                midpoints[otherIndex][otherEdge] = midpoint;
            }
            if ((faceIndex & 0x3FFFFU) == 0U) {
                reportProgress(
                    levelProgressStart
                    + levelProgressSpan * 0.45f
                          * static_cast<float>(faceIndex)
                          / static_cast<float>(std::max<std::size_t>(1, faces.size())));
            }
        }

        const bool lastRefinement = level + 1 == subdivisionLevel_;
        if (lastRefinement) {
            cells_.clear();
            cells_.resize(faces.size() * 4U);
            for (std::size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
                const TopologyFace &face = faces[faceIndex];
                const auto &middle = midpoints[faceIndex];
                const std::size_t base = faceIndex * 4U;
                cells_[base + 0U].vertices = {face.vertices[0], middle[0], middle[2]};
                cells_[base + 1U].vertices = {face.vertices[1], middle[1], middle[0]};
                cells_[base + 2U].vertices = {face.vertices[2], middle[2], middle[1]};
                cells_[base + 3U].vertices = {middle[0], middle[1], middle[2]};
                cells_[base + 0U].neighbours[1] = static_cast<Index>(base + 3U);
                cells_[base + 3U].neighbours[2] = static_cast<Index>(base + 0U);
                cells_[base + 1U].neighbours[1] = static_cast<Index>(base + 3U);
                cells_[base + 3U].neighbours[0] = static_cast<Index>(base + 1U);
                cells_[base + 2U].neighbours[1] = static_cast<Index>(base + 3U);
                cells_[base + 3U].neighbours[1] = static_cast<Index>(base + 2U);

                for (std::size_t edge = 0; edge < 3; ++edge) {
                    const Index otherIndex = face.neighbours[edge];
                    const std::size_t otherEdge = neighbourEdge(
                        faces[otherIndex], static_cast<Index>(faceIndex));
                    if (otherEdge >= 3)
                        throw std::logic_error(
                            "Icosphere neighbour relation is not reciprocal");

                    const std::size_t otherBase = static_cast<std::size_t>(otherIndex) * 4U;
                    cells_[base + edge].neighbours[0] =
                        static_cast<Index>(otherBase + (otherEdge + 1U) % 3U);
                    cells_[base + (edge + 1U) % 3U].neighbours[2] =
                        static_cast<Index>(otherBase + otherEdge);
                }
                if ((faceIndex & 0x3FFFFU) == 0U) {
                    reportProgress(
                        levelProgressStart
                        + levelProgressSpan
                              * (0.45f
                                 + 0.55f
                                       * static_cast<float>(faceIndex)
                                       / static_cast<float>(
                                           std::max<std::size_t>(1, faces.size()))));
                }
            }
            finalTopologyBuiltDirectly = true;
            std::vector<TopologyFace>().swap(faces);
        } else {
            std::vector<TopologyFace> refined(faces.size() * 4U);
            for (std::size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
                const TopologyFace &face = faces[faceIndex];
                const auto &middle = midpoints[faceIndex];
                const std::size_t base = faceIndex * 4U;
                refined[base + 0U].vertices = {face.vertices[0], middle[0], middle[2]};
                refined[base + 1U].vertices = {face.vertices[1], middle[1], middle[0]};
                refined[base + 2U].vertices = {face.vertices[2], middle[2], middle[1]};
                refined[base + 3U].vertices = {middle[0], middle[1], middle[2]};

                refined[base + 0U].neighbours[1] = static_cast<Index>(base + 3U);
                refined[base + 3U].neighbours[2] = static_cast<Index>(base + 0U);
                refined[base + 1U].neighbours[1] = static_cast<Index>(base + 3U);
                refined[base + 3U].neighbours[0] = static_cast<Index>(base + 1U);
                refined[base + 2U].neighbours[1] = static_cast<Index>(base + 3U);
                refined[base + 3U].neighbours[1] = static_cast<Index>(base + 2U);

                for (std::size_t edge = 0; edge < 3; ++edge) {
                    const Index otherIndex = face.neighbours[edge];
                    const std::size_t otherEdge = neighbourEdge(
                        faces[otherIndex], static_cast<Index>(faceIndex));
                    if (otherEdge >= 3)
                        throw std::logic_error(
                            "Icosphere neighbour relation is not reciprocal");

                    const std::size_t otherBase = static_cast<std::size_t>(otherIndex) * 4U;
                    refined[base + edge].neighbours[0] =
                        static_cast<Index>(otherBase + (otherEdge + 1U) % 3U);
                    refined[base + (edge + 1U) % 3U].neighbours[2] =
                        static_cast<Index>(otherBase + otherEdge);
                }
                if ((faceIndex & 0x3FFFFU) == 0U) {
                    reportProgress(
                        levelProgressStart
                        + levelProgressSpan
                              * (0.45f
                                 + 0.55f
                                       * static_cast<float>(faceIndex)
                                       / static_cast<float>(
                                           std::max<std::size_t>(1, faces.size()))));
                }
            }
            faces = std::move(refined);
        }
        reportProgress(levelProgressStart + levelProgressSpan);
    }

    static_assert(sizeof(IcosphereCell) <= 24,
                  "IcosphereCell must stay compact for high subdivision levels");
    if (!finalTopologyBuiltDirectly) {
        cells_.clear();
        cells_.resize(faces.size());
        for (std::size_t index = 0; index < faces.size(); ++index) {
            IcosphereCell &cell = cells_[index];
            cell.vertices = faces[index].vertices;
        }
        for (std::size_t index = 0; index < faces.size(); ++index)
            cells_[index].neighbours = faces[index].neighbours;
        std::vector<TopologyFace>().swap(faces);
    }

    signedHeightsMeters_.clear();
    minimumDepth_ = std::numeric_limits<float>::max();
    maximumDepth_ = 0.0f;
    maximumElevation_ = 0.0f;
    landCellCount_ = 0;
    if (initializeProceduralTerrain) {
        generateProceduralHeights([&reportProgress](float value) {
            reportProgress(0.30f + 0.48f * value);
        });
    } else {
        minimumDepth_ = 0.0f;
        reportProgress(0.78f);
    }

    if (validateTopology) {
        closed_ = validateClosed([&reportProgress](float value) {
            reportProgress(0.78f + 0.22f * value);
        });
        if (!closed_)
            throw std::logic_error("Generated icosphere is not a closed manifold");
    } else {
        closed_ = !cells_.empty();
    }
    reportProgress(1.0f);
}

void Icosphere::generateProceduralHeights(const ProgressCallback &progress)
{
    signedHeightsMeters_.clear();
    signedHeightsMeters_.resize(cells_.size());
    minimumDepth_ = std::numeric_limits<float>::max();
    maximumDepth_ = 0.0f;
    maximumElevation_ = 0.0f;
    landCellCount_ = 0;
    for (std::size_t index = 0; index < cells_.size(); ++index) {
        IcosphereCell &cell = cells_[index];
        const TerrainSample terrain = proceduralTerrain(cellCenter(cell));
        const float height = terrain.isLand ? terrain.elevationMeters
                                            : -terrain.depthMeters;
        signedHeightsMeters_[index] = static_cast<std::int16_t>(std::lround(
            std::clamp(height,
                       static_cast<float>(std::numeric_limits<std::int16_t>::min() + 1),
                       static_cast<float>(std::numeric_limits<std::int16_t>::max()))));
        const float depthMeters = terrain.isLand ? 0.0f : -height;
        const float elevationMeters = terrain.isLand ? height : 0.0f;
        minimumDepth_ = std::min(minimumDepth_, depthMeters);
        maximumDepth_ = std::max(maximumDepth_, depthMeters);
        maximumElevation_ = std::max(maximumElevation_, elevationMeters);
        landCellCount_ += terrain.isLand ? 1U : 0U;
        if (progress && (index & 0x3FFFFU) == 0U)
            progress(static_cast<float>(index) / static_cast<float>(cells_.size()));
    }

    if (cells_.empty())
        minimumDepth_ = 0.0f;
    if (progress)
        progress(1.0f);
}

Vec3 Icosphere::cellCenter(const IcosphereCell &cell) const noexcept
{
    const Vec3 &a = vertices_[cell.vertices[0]];
    const Vec3 &b = vertices_[cell.vertices[1]];
    const Vec3 &c = vertices_[cell.vertices[2]];
    const Vec3 center{(a.x + b.x + c.x) / 3.0,
                      (a.y + b.y + c.y) / 3.0,
                      (a.z + b.z + c.z) / 3.0};
    const double inverseLength = 1.0 / std::sqrt(dot(center, center));
    return {center.x * inverseLength, center.y * inverseLength, center.z * inverseLength};
}

std::int16_t Icosphere::signedHeight(const IcosphereCell &cell) const noexcept
{
    return signedHeightsMeters_[cellIndex(cell)];
}

float Icosphere::depth(const IcosphereCell &cell) const noexcept
{
    const std::int16_t height = signedHeight(cell);
    return height < 0 ? static_cast<float>(-static_cast<std::int32_t>(height)) : 0.0f;
}

float Icosphere::elevation(const IcosphereCell &cell) const noexcept
{
    return static_cast<float>(std::max<std::int16_t>(0, signedHeight(cell)));
}

bool Icosphere::isLand(const IcosphereCell &cell) const noexcept
{
    return signedHeight(cell) > 0;
}

void Icosphere::updateTerrainStatistics() noexcept
{
    minimumDepth_ = std::numeric_limits<float>::max();
    maximumDepth_ = 0.0f;
    maximumElevation_ = 0.0f;
    landCellCount_ = 0;
    for (const std::int16_t height : signedHeightsMeters_) {
        if (height > 0) {
            maximumElevation_ = std::max(maximumElevation_, static_cast<float>(height));
            ++landCellCount_;
        } else {
            const float depthMeters = static_cast<float>(-static_cast<std::int32_t>(height));
            minimumDepth_ = std::min(minimumDepth_, depthMeters);
            maximumDepth_ = std::max(maximumDepth_, depthMeters);
        }
    }
    if (signedHeightsMeters_.empty() || minimumDepth_ == std::numeric_limits<float>::max())
        minimumDepth_ = 0.0f;
}

bool Icosphere::applySignedHeights(
    std::vector<std::int16_t> signedHeightsMeters) noexcept
{
    if (signedHeightsMeters.size() != cells_.size())
        return false;

    for (std::int16_t &height : signedHeightsMeters) {
        if (height == std::numeric_limits<std::int16_t>::min())
            height = 0;
    }
    signedHeightsMeters_ = std::move(signedHeightsMeters);
    updateTerrainStatistics();
    return true;
}

bool Icosphere::validateClosed(const ProgressCallback &progress) const
{
    for (std::size_t index = 0; index < cells_.size(); ++index) {
        const IcosphereCell &cell = cells_[index];
        for (const Index neighbourIndex : cell.neighbours) {
            if (neighbourIndex >= cells_.size() || neighbourIndex == index)
                return false;
            const IcosphereCell &neighbour = cells_[neighbourIndex];

            const auto reciprocal = std::count(neighbour.neighbours.begin(),
                                               neighbour.neighbours.end(),
                                               static_cast<Index>(index));
            if (reciprocal != 1)
                return false;

            int sharedVertices = 0;
            for (Index ownVertex : cell.vertices) {
                sharedVertices += static_cast<int>(std::count(neighbour.vertices.begin(),
                                                              neighbour.vertices.end(),
                                                              ownVertex));
            }
            if (sharedVertices != 2)
                return false;
        }
        if (progress && (index & 0x3FFFFU) == 0U) {
            progress(static_cast<float>(index)
                     / static_cast<float>(std::max<std::size_t>(1, cells_.size())));
        }
    }
    if (progress)
        progress(1.0f);
    return !cells_.empty();
}

const IcosphereCell *Icosphere::neighbour(const IcosphereCell &cell,
                                          std::size_t edge) const noexcept
{
    if (edge >= cell.neighbours.size())
        return nullptr;
    const Index index = cell.neighbours[edge];
    return index < cells_.size() ? &cells_[index] : nullptr;
}

Icosphere::Index Icosphere::cellIndex(const IcosphereCell &cell) const noexcept
{
    return static_cast<Index>(&cell - cells_.data());
}

const IcosphereCell *Icosphere::cellAtDirection(Vec3 direction) const noexcept
{
    const double length = std::sqrt(dot(direction, direction));
    if (length <= std::numeric_limits<double>::epsilon())
        return nullptr;
    direction.x /= length;
    direction.y /= length;
    direction.z /= length;

    using DirectionFace = std::array<Vec3, 3>;
    auto contains = [&direction](const DirectionFace &face) {
        for (std::size_t edge = 0; edge < 3; ++edge) {
            const Vec3 &first = face[edge];
            const Vec3 &second = face[(edge + 1U) % 3U];
            if (dot(cross(first, second), direction) < -1.0e-9)
                return false;
        }
        return true;
    };
    auto midpoint = [](const Vec3 &first, const Vec3 &second) {
        Vec3 result{(first.x + second.x) * 0.5,
                    (first.y + second.y) * 0.5,
                    (first.z + second.z) * 0.5};
        const double inverseLength = 1.0 / std::sqrt(dot(result, result));
        result.x *= inverseLength;
        result.y *= inverseLength;
        result.z *= inverseLength;
        return result;
    };

    constexpr std::array<Face, 20> baseFaces = {{
        {0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11},
        {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
        {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9},
        {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1},
    }};

    std::size_t currentFace = baseFaces.size();
    DirectionFace currentTriangle{};
    for (std::size_t index = 0; index < baseFaces.size(); ++index) {
        const Face &indices = baseFaces[index];
        DirectionFace triangle = {
            vertices_[indices[0]],
            vertices_[indices[1]],
            vertices_[indices[2]],
        };
        if (dot(cross(subtract(triangle[1], triangle[0]),
                      subtract(triangle[2], triangle[0])),
                triangle[0]) < 0.0) {
            std::swap(triangle[1], triangle[2]);
        }
        if (contains(triangle)) {
            currentFace = index;
            currentTriangle = triangle;
            break;
        }
    }
    if (currentFace == baseFaces.size())
        return nullptr;

    for (int level = 0; level < subdivisionLevel_; ++level) {
        const Vec3 ab = midpoint(currentTriangle[0], currentTriangle[1]);
        const Vec3 bc = midpoint(currentTriangle[1], currentTriangle[2]);
        const Vec3 ca = midpoint(currentTriangle[2], currentTriangle[0]);
        const std::array<DirectionFace, 4> children = {{
            {currentTriangle[0], ab, ca},
            {currentTriangle[1], bc, ab},
            {currentTriangle[2], ca, bc},
            {ab, bc, ca},
        }};

        std::size_t matchingChild = children.size();
        for (std::size_t child = 0; child < children.size(); ++child) {
            if (contains(children[child])) {
                matchingChild = child;
                break;
            }
        }
        if (matchingChild == children.size())
            return nullptr;
        currentFace = currentFace * 4U + matchingChild;
        currentTriangle = children[matchingChild];
    }

    return currentFace < cells_.size() ? &cells_[currentFace] : nullptr;
}

const IcosphereCell *Icosphere::cellAtGeographicCoordinate(
    double latitudeDegrees,
    double longitudeDegrees) const noexcept
{
    if (!std::isfinite(latitudeDegrees) || !std::isfinite(longitudeDegrees)
        || latitudeDegrees < -90.0 || latitudeDegrees > 90.0
        || longitudeDegrees < -180.0 || longitudeDegrees > 180.0) {
        return nullptr;
    }
    return cellAtDirection(directionFromGeographicCoordinate(latitudeDegrees,
                                                              longitudeDegrees));
}

Vec3 Icosphere::directionFromGeographicCoordinate(double latitudeDegrees,
                                                   double longitudeDegrees) noexcept
{
    constexpr double degreesToRadians = 3.14159265358979323846 / 180.0;
    const double latitude = latitudeDegrees * degreesToRadians;
    const double longitude = longitudeDegrees * degreesToRadians;
    const double parallelRadius = std::cos(latitude);
    return {
        parallelRadius * std::cos(longitude),
        std::sin(latitude),
        parallelRadius * std::sin(longitude),
    };
}

GeographicCoordinate Icosphere::geographicCoordinateFromDirection(Vec3 direction) noexcept
{
    const double length = std::sqrt(dot(direction, direction));
    if (length <= std::numeric_limits<double>::epsilon())
        return {};

    constexpr double radiansToDegrees = 180.0 / 3.14159265358979323846;
    direction.x /= length;
    direction.y /= length;
    direction.z /= length;
    return {
        std::asin(std::clamp(direction.y, -1.0, 1.0)) * radiansToDegrees,
        std::atan2(direction.z, direction.x) * radiansToDegrees,
    };
}

}
