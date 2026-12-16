#include "netcdfimporter.h"

#include <QCoreApplication>
#include <QFile>
#include <QLibrary>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace terrain {
namespace {

constexpr int ncNoError = 0;
constexpr int ncNowrite = 0;
constexpr int ncByte = 1;
constexpr int ncChar = 2;
constexpr int ncShort = 3;
constexpr int ncInt = 4;
constexpr int ncFloat = 5;
constexpr int ncDouble = 6;
constexpr int ncUbyte = 7;
constexpr int ncUshort = 8;
constexpr int ncUint = 9;
constexpr int ncInt64 = 10;
constexpr int ncUint64 = 11;
constexpr std::size_t ncMaximumName = 256;

bool numericType(int type) noexcept
{
    return type != ncChar && type >= ncByte && type <= ncUint64;
}

struct NetCdfApi
{
    using Open = int (*)(const char *, int, int *);
    using Close = int (*)(int);
    using InquireVariables = int (*)(int, int *);
    using InquireVariableId = int (*)(int, const char *, int *);
    using InquireVariable = int (*)(int, int, char *, int *, int *, int *, int *);
    using InquireDimension = int (*)(int, int, char *, std::size_t *);
    using GetVariableDouble = int (*)(int, int, double *);
    using GetSectionShort = int (*)(int, int, const std::size_t *, const std::size_t *, short *);
    using GetSectionDouble = int (*)(int, int, const std::size_t *, const std::size_t *, double *);
    using GetAttributeDouble = int (*)(int, int, const char *, double *);
    using ErrorText = const char *(*)(int);

    QLibrary library;
    Open open = nullptr;
    Close close = nullptr;
    InquireVariables inquireVariables = nullptr;
    InquireVariableId inquireVariableId = nullptr;
    InquireVariable inquireVariable = nullptr;
    InquireDimension inquireDimension = nullptr;
    GetVariableDouble getVariableDouble = nullptr;
    GetSectionShort getSectionShort = nullptr;
    GetSectionDouble getSectionDouble = nullptr;
    GetAttributeDouble getAttributeDouble = nullptr;
    ErrorText errorText = nullptr;

    template<typename Function>
    bool resolve(Function &function, const char *name)
    {
        function = reinterpret_cast<Function>(library.resolve(name));
        return function != nullptr;
    }

    bool load(std::string &error)
    {
        const QString applicationDirectory = QCoreApplication::applicationDirPath();
        const QStringList candidates = {
            applicationDirectory + QStringLiteral("/netcdf"),
            applicationDirectory + QStringLiteral("/libnetcdf"),
            QStringLiteral("netcdf"),
            QStringLiteral("libnetcdf"),
        };
        QStringList loadErrors;
        for (const QString &candidate : candidates) {
            library.setFileName(candidate);
            if (library.load())
                break;
            loadErrors.push_back(library.errorString());
        }
        if (!library.isLoaded()) {
            error = "Не найдена библиотека netcdf.dll. Она должна находиться рядом с программой.";
            if (!loadErrors.isEmpty())
                error += " " + loadErrors.constLast().toStdString();
            return false;
        }

        const bool complete = resolve(open, "nc_open")
                              && resolve(close, "nc_close")
                              && resolve(inquireVariables, "nc_inq_nvars")
                              && resolve(inquireVariableId, "nc_inq_varid")
                              && resolve(inquireVariable, "nc_inq_var")
                              && resolve(inquireDimension, "nc_inq_dim")
                              && resolve(getVariableDouble, "nc_get_var_double")
                              && resolve(getSectionShort, "nc_get_vara_short")
                              && resolve(getSectionDouble, "nc_get_vara_double")
                              && resolve(getAttributeDouble, "nc_get_att_double")
                              && resolve(errorText, "nc_strerror");
        if (!complete) {
            error = "Библиотека netcdf.dll не содержит необходимых функций.";
            library.unload();
            return false;
        }
        return true;
    }

    std::string message(int status) const
    {
        if (errorText) {
            if (const char *text = errorText(status))
                return text;
        }
        return "NetCDF error " + std::to_string(status);
    }
};

class OpenDataset
{
public:
    explicit OpenDataset(NetCdfApi &api)
        : api_(api)
    {
    }

    ~OpenDataset()
    {
        if (id_ >= 0)
            api_.close(id_);
    }

    int &id() noexcept { return id_; }
    int id() const noexcept { return id_; }

private:
    NetCdfApi &api_;
    int id_ = -1;
};

struct VariableInformation
{
    int id = -1;
    int type = 0;
    std::array<int, 2> dimensionIds{};
    std::array<std::size_t, 2> dimensions{};
    std::array<std::string, 2> dimensionNames{};
    std::string name;
};

std::optional<VariableInformation> inspectVariable(NetCdfApi &api,
                                                   int dataset,
                                                   int variableId)
{
    std::array<char, ncMaximumName + 1U> variableName{};
    int type = 0;
    int dimensionCount = 0;
    std::array<int, 1024> dimensionIds{};
    int attributeCount = 0;
    if (api.inquireVariable(dataset,
                            variableId,
                            variableName.data(),
                            &type,
                            &dimensionCount,
                            dimensionIds.data(),
                            &attributeCount)
        != ncNoError
        || dimensionCount != 2 || !numericType(type)) {
        return std::nullopt;
    }

    VariableInformation information;
    information.id = variableId;
    information.type = type;
    information.name = variableName.data();
    for (std::size_t dimension = 0; dimension < 2; ++dimension) {
        std::array<char, ncMaximumName + 1U> dimensionName{};
        std::size_t dimensionLength = 0;
        if (api.inquireDimension(dataset,
                                 dimensionIds[dimension],
                                 dimensionName.data(),
                                 &dimensionLength)
            != ncNoError) {
            return std::nullopt;
        }
        information.dimensionIds[dimension] = dimensionIds[dimension];
        information.dimensions[dimension] = dimensionLength;
        information.dimensionNames[dimension] = dimensionName.data();
    }
    return information;
}

std::optional<VariableInformation> findElevationVariable(NetCdfApi &api,
                                                         int dataset)
{
    constexpr std::array<const char *, 5> preferredNames = {
        "elevation", "Elevation", "z", "bathymetry", "Band1",
    };
    for (const char *name : preferredNames) {
        int variableId = -1;
        if (api.inquireVariableId(dataset, name, &variableId) == ncNoError) {
            if (auto information = inspectVariable(api, dataset, variableId))
                return information;
        }
    }

    int variableCount = 0;
    if (api.inquireVariables(dataset, &variableCount) != ncNoError)
        return std::nullopt;
    std::optional<VariableInformation> largest;
    std::uint64_t largestSize = 0;
    for (int variableId = 0; variableId < variableCount; ++variableId) {
        auto candidate = inspectVariable(api, dataset, variableId);
        if (!candidate)
            continue;
        const std::uint64_t size = static_cast<std::uint64_t>(candidate->dimensions[0])
                                   * candidate->dimensions[1];
        if (size > largestSize) {
            largestSize = size;
            largest = std::move(candidate);
        }
    }
    return largest;
}

bool readCoordinate(NetCdfApi &api,
                    int dataset,
                    const std::string &name,
                    std::size_t expectedSize,
                    std::vector<double> &values,
                    std::string &error)
{
    int variableId = -1;
    if (api.inquireVariableId(dataset, name.c_str(), &variableId) != ncNoError) {
        error = "В NetCDF отсутствует координатная переменная " + name + ".";
        return false;
    }
    values.resize(expectedSize);
    const int status = api.getVariableDouble(dataset, variableId, values.data());
    if (status != ncNoError) {
        error = "Не удалось прочитать координаты " + name + ": " + api.message(status);
        return false;
    }
    if (values.size() < 2 || !std::isfinite(values.front()) || !std::isfinite(values.back())
        || std::abs(values.back() - values.front()) < std::numeric_limits<double>::epsilon()) {
        error = "Координаты " + name + " имеют неверный диапазон.";
        return false;
    }
    return true;
}

double coordinateIndex(double coordinate, const std::vector<double> &axis)
{
    const double step = (axis.back() - axis.front())
                        / static_cast<double>(axis.size() - 1U);
    return std::clamp((coordinate - axis.front()) / step,
                      0.0,
                      static_cast<double>(axis.size() - 1U));
}

double longitudeForAxis(double longitude, const std::vector<double> &axis)
{
    const double minimum = std::min(axis.front(), axis.back());
    const double maximum = std::max(axis.front(), axis.back());
    while (longitude < minimum)
        longitude += 360.0;
    while (longitude > maximum)
        longitude -= 360.0;
    return std::clamp(longitude, minimum, maximum);
}

struct SourceRow
{
    std::vector<short> shortValues;
    std::vector<double> doubleValues;
};

bool readRow(NetCdfApi &api,
             int dataset,
             const VariableInformation &variable,
             std::size_t row,
             SourceRow &result,
             std::string &error)
{
    const std::array<std::size_t, 2> start = {row, 0U};
    const std::array<std::size_t, 2> count = {1U, variable.dimensions[1]};
    int status = ncNoError;
    if (variable.type == ncShort) {
        result.shortValues.resize(variable.dimensions[1]);
        result.doubleValues.clear();
        status = api.getSectionShort(dataset,
                                     variable.id,
                                     start.data(),
                                     count.data(),
                                     result.shortValues.data());
    } else {
        result.doubleValues.resize(variable.dimensions[1]);
        result.shortValues.clear();
        status = api.getSectionDouble(dataset,
                                      variable.id,
                                      start.data(),
                                      count.data(),
                                      result.doubleValues.data());
    }
    if (status != ncNoError) {
        error = "Не удалось прочитать строку NetCDF: " + api.message(status);
        return false;
    }
    return true;
}

double rowValue(const SourceRow &row, std::size_t index)
{
    return row.shortValues.empty() ? row.doubleValues[index]
                                   : static_cast<double>(row.shortValues[index]);
}

std::int16_t packedHeight(double value)
{
    if (!std::isfinite(value))
        return noDataHeight;
    value = std::clamp(value,
                       static_cast<double>(std::numeric_limits<std::int16_t>::min() + 1),
                       static_cast<double>(std::numeric_limits<std::int16_t>::max()));
    return static_cast<std::int16_t>(std::lround(value));
}

std::int16_t interpolateHeight(const SourceRow &north,
                               const SourceRow &south,
                               std::size_t west,
                               std::size_t east,
                               double horizontalAmount,
                               double verticalAmount,
                               double fillValue,
                               bool hasFillValue,
                               double scale,
                               double offset)
{
    const std::array<double, 4> raw = {
        rowValue(north, west), rowValue(north, east),
        rowValue(south, west), rowValue(south, east),
    };
    const std::array<double, 4> weights = {
        (1.0 - horizontalAmount) * (1.0 - verticalAmount),
        horizontalAmount * (1.0 - verticalAmount),
        (1.0 - horizontalAmount) * verticalAmount,
        horizontalAmount * verticalAmount,
    };
    double total = 0.0;
    double totalWeight = 0.0;
    for (std::size_t index = 0; index < raw.size(); ++index) {
        if (!std::isfinite(raw[index])
            || (hasFillValue && std::abs(raw[index] - fillValue) < 0.5)) {
            continue;
        }
        total += (raw[index] * scale + offset) * weights[index];
        totalWeight += weights[index];
    }
    return totalWeight > 0.0 ? packedHeight(total / totalWeight) : noDataHeight;
}

std::int16_t sampleIntermediate(const std::vector<std::int16_t> &grid,
                                std::size_t width,
                                std::size_t height,
                                double latitude,
                                double longitude)
{
    double x = (longitude + 180.0) / 360.0 * static_cast<double>(width) - 0.5;
    x = std::fmod(x, static_cast<double>(width));
    if (x < 0.0)
        x += static_cast<double>(width);
    const std::size_t west = static_cast<std::size_t>(std::floor(x));
    const std::size_t east = (west + 1U) % width;
    const double horizontalAmount = x - std::floor(x);

    const double y = std::clamp((90.0 - latitude) / 180.0
                                    * static_cast<double>(height)
                                    - 0.5,
                                0.0,
                                static_cast<double>(height - 1U));
    const std::size_t north = static_cast<std::size_t>(std::floor(y));
    const std::size_t south = std::min(north + 1U, height - 1U);
    const double verticalAmount = y - std::floor(y);
    const std::array<std::int16_t, 4> values = {
        grid[north * width + west], grid[north * width + east],
        grid[south * width + west], grid[south * width + east],
    };
    const std::array<double, 4> weights = {
        (1.0 - horizontalAmount) * (1.0 - verticalAmount),
        horizontalAmount * (1.0 - verticalAmount),
        (1.0 - horizontalAmount) * verticalAmount,
        horizontalAmount * verticalAmount,
    };
    double total = 0.0;
    double totalWeight = 0.0;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (values[index] == noDataHeight)
            continue;
        total += static_cast<double>(values[index]) * weights[index];
        totalWeight += weights[index];
    }
    return totalWeight > 0.0 ? packedHeight(total / totalWeight) : noDataHeight;
}

}

bool importNetCdf(const std::filesystem::path &sourcePath,
                  const std::filesystem::path &targetPath,
                  const globe::Icosphere &mesh,
                  std::string &error,
                  const ProgressCallback &progress)
{
    error.clear();
    NetCdfApi api;
    if (!api.load(error))
        return false;

    OpenDataset dataset(api);
    const QString sourceString = QString::fromStdWString(sourcePath.wstring());
    const QByteArray encodedPath = QFile::encodeName(sourceString);
    int status = api.open(encodedPath.constData(), ncNowrite, &dataset.id());
    if (status != ncNoError) {
        error = "Не удалось открыть NetCDF: " + api.message(status);
        return false;
    }
    if (progress)
        progress(0.01f);

    const std::optional<VariableInformation> variable = findElevationVariable(api,
                                                                              dataset.id());
    if (!variable) {
        error = "В NetCDF не найден двумерный слой высот elevation.";
        return false;
    }
    if (variable->dimensions[0] < 2U || variable->dimensions[1] < 2U) {
        error = "Слой высот NetCDF имеет слишком маленький размер.";
        return false;
    }

    std::vector<double> latitudes;
    std::vector<double> longitudes;
    if (!readCoordinate(api,
                        dataset.id(),
                        variable->dimensionNames[0],
                        variable->dimensions[0],
                        latitudes,
                        error)
        || !readCoordinate(api,
                           dataset.id(),
                           variable->dimensionNames[1],
                           variable->dimensions[1],
                           longitudes,
                           error)) {
        return false;
    }
    const std::string latitudeName = variable->dimensionNames[0];
    const std::string longitudeName = variable->dimensionNames[1];
    const auto containsText = [](const std::string &text, const std::string &wanted) {
        std::string lower = text;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char value) {
            return static_cast<char>(std::tolower(value));
        });
        return lower.find(wanted) != std::string::npos;
    };
    if ((!containsText(latitudeName, "lat") && !containsText(latitudeName, "y"))
        || (!containsText(longitudeName, "lon") && !containsText(longitudeName, "x"))) {
        error = "Ожидался слой с порядком измерений latitude, longitude.";
        return false;
    }
    if (std::abs(latitudes.back() - latitudes.front()) < 178.0
        || std::abs(longitudes.back() - longitudes.front()) < 358.0) {
        error = "Выбранный NetCDF не покрывает всю планету.";
        return false;
    }

    double fillValue = 0.0;
    bool hasFillValue = api.getAttributeDouble(dataset.id(),
                                               variable->id,
                                               "_FillValue",
                                               &fillValue)
                        == ncNoError;
    if (!hasFillValue) {
        hasFillValue = api.getAttributeDouble(dataset.id(),
                                              variable->id,
                                              "missing_value",
                                              &fillValue)
                       == ncNoError;
    }
    double scale = 1.0;
    double offset = 0.0;
    api.getAttributeDouble(dataset.id(), variable->id, "scale_factor", &scale);
    api.getAttributeDouble(dataset.id(), variable->id, "add_offset", &offset);

    const int level = mesh.subdivisionLevel();
    const std::size_t intermediateWidth = static_cast<std::size_t>(1U) << (level + 3);
    const std::size_t intermediateHeight = intermediateWidth / 2U;
    std::vector<std::int16_t> intermediate(intermediateWidth * intermediateHeight,
                                           noDataHeight);
    std::vector<std::size_t> westIndices(intermediateWidth);
    std::vector<std::size_t> eastIndices(intermediateWidth);
    std::vector<double> horizontalAmounts(intermediateWidth);
    for (std::size_t x = 0; x < intermediateWidth; ++x) {
        const double longitude = -180.0
                                 + (static_cast<double>(x) + 0.5) * 360.0
                                       / static_cast<double>(intermediateWidth);
        const double sourceX = coordinateIndex(longitudeForAxis(longitude, longitudes),
                                               longitudes);
        westIndices[x] = static_cast<std::size_t>(std::floor(sourceX));
        eastIndices[x] = std::min(westIndices[x] + 1U, longitudes.size() - 1U);
        horizontalAmounts[x] = sourceX - std::floor(sourceX);
    }

    SourceRow firstRow;
    SourceRow secondRow;
    for (std::size_t y = 0; y < intermediateHeight; ++y) {
        const double latitude = 90.0
                                - (static_cast<double>(y) + 0.5) * 180.0
                                      / static_cast<double>(intermediateHeight);
        const double sourceY = coordinateIndex(latitude, latitudes);
        const std::size_t firstIndex = static_cast<std::size_t>(std::floor(sourceY));
        const std::size_t secondIndex = std::min(firstIndex + 1U, latitudes.size() - 1U);
        if (!readRow(api, dataset.id(), *variable, firstIndex, firstRow, error)
            || !readRow(api, dataset.id(), *variable, secondIndex, secondRow, error)) {
            return false;
        }
        const double verticalAmount = sourceY - std::floor(sourceY);
        for (std::size_t x = 0; x < intermediateWidth; ++x) {
            intermediate[y * intermediateWidth + x] = interpolateHeight(
                firstRow,
                secondRow,
                westIndices[x],
                eastIndices[x],
                horizontalAmounts[x],
                verticalAmount,
                fillValue,
                hasFillValue,
                scale,
                offset);
        }
        if (progress && (y & 0x1fU) == 0U) {
            progress(0.02f
                     + 0.38f * static_cast<float>(y + 1U)
                           / static_cast<float>(intermediateHeight));
        }
    }

    std::vector<std::int16_t> heights(mesh.cells().size(), noDataHeight);
    for (std::size_t index = 0; index < mesh.cells().size(); ++index) {
        const globe::Vec3 center = mesh.cellCenter(mesh.cells()[index]);
        const globe::GeographicCoordinate coordinate =
            globe::Icosphere::geographicCoordinateFromDirection(center);
        heights[index] = sampleIntermediate(intermediate,
                                            intermediateWidth,
                                            intermediateHeight,
                                            coordinate.latitudeDegrees,
                                            coordinate.longitudeDegrees);
        if (heights[index] == noDataHeight)
            heights[index] = 0;
        if (progress && (index & 0x7ffffU) == 0U) {
            progress(0.40f
                     + 0.45f * static_cast<float>(index + 1U)
                           / static_cast<float>(mesh.cells().size()));
        }
    }
    intermediate.clear();
    intermediate.shrink_to_fit();

    const std::string sourceDescription = sourcePath.filename().u8string()
                                          + " / " + variable->name;
    const bool saved = save(targetPath,
                            level,
                            heights,
                            sourceDescription,
                            error,
                            [&progress](float value) {
                                if (progress)
                                    progress(0.85f + 0.15f * value);
                            });
    if (progress && saved)
        progress(1.0f);
    return saved;
}

}
