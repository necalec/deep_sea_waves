#include "terrainfile.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>
#include <type_traits>

namespace terrain {
namespace {

constexpr std::array<char, 8> fileMagic = {'D', 'S', 'W', 'T', 'R', 'N', '1', '\0'};
constexpr std::uint32_t formatVersion = 1;
constexpr std::uint32_t littleEndianMarker = 0x01020304U;
constexpr std::size_t maximumSourceLength = 64U * 1024U;
constexpr std::uint64_t fnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t fnvPrime = 1099511628211ULL;

template<typename Value>
void writeValue(std::ostream &stream, Value value)
{
    static_assert(std::is_integral_v<Value>);
    std::array<unsigned char, sizeof(Value)> bytes{};
    using Unsigned = std::make_unsigned_t<Value>;
    Unsigned bits = static_cast<Unsigned>(value);
    for (std::size_t index = 0; index < bytes.size(); ++index)
        bytes[index] = static_cast<unsigned char>((bits >> (index * 8U)) & 0xffU);
    stream.write(reinterpret_cast<const char *>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
}

template<typename Value>
bool readValue(std::istream &stream, Value &value)
{
    static_assert(std::is_integral_v<Value>);
    std::array<unsigned char, sizeof(Value)> bytes{};
    stream.read(reinterpret_cast<char *>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    if (!stream)
        return false;
    using Unsigned = std::make_unsigned_t<Value>;
    Unsigned bits = 0;
    for (std::size_t index = 0; index < bytes.size(); ++index)
        bits |= static_cast<Unsigned>(bytes[index]) << (index * 8U);
    value = static_cast<Value>(bits);
    return true;
}

std::uint64_t heightHash(const std::vector<std::int16_t> &values,
                         const ProgressCallback &progress,
                         float progressStart,
                         float progressEnd)
{
    std::uint64_t hash = fnvOffset;
    for (std::size_t index = 0; index < values.size(); ++index) {
        const std::uint16_t bits = static_cast<std::uint16_t>(values[index]);
        hash ^= static_cast<unsigned char>(bits & 0xffU);
        hash *= fnvPrime;
        hash ^= static_cast<unsigned char>((bits >> 8U) & 0xffU);
        hash *= fnvPrime;
        if (progress && (index & 0xFFFFFU) == 0U) {
            const float amount = values.empty()
                                     ? 1.0f
                                     : static_cast<float>(index)
                                           / static_cast<float>(values.size());
            progress(progressStart + (progressEnd - progressStart) * amount);
        }
    }
    return hash;
}

bool replaceFile(const std::filesystem::path &temporary,
                 const std::filesystem::path &target,
                 std::string &error)
{
    std::error_code fileError;
    if (std::filesystem::exists(target, fileError)) {
        std::filesystem::path backup = target;
        backup += ".bak";
        std::filesystem::remove(backup, fileError);
        fileError.clear();
        std::filesystem::rename(target, backup, fileError);
        if (fileError) {
            error = "Не удалось заменить существующий файл карты: " + fileError.message();
            return false;
        }
        std::filesystem::rename(temporary, target, fileError);
        if (fileError) {
            std::error_code restoreError;
            std::filesystem::rename(backup, target, restoreError);
            error = "Не удалось сохранить новый файл карты: " + fileError.message();
            return false;
        }
        std::filesystem::remove(backup, fileError);
        return true;
    }

    fileError.clear();
    std::filesystem::rename(temporary, target, fileError);
    if (fileError) {
        error = "Не удалось сохранить файл карты: " + fileError.message();
        return false;
    }
    return true;
}

}

bool save(const std::filesystem::path &path,
          int subdivision,
          const std::vector<std::int16_t> &signedHeightsMeters,
          const std::string &sourceDescription,
          std::string &error,
          const ProgressCallback &progress)
{
    error.clear();
    if (path.empty() || signedHeightsMeters.empty()) {
        error = "Не указан путь к карте или карта не содержит данных";
        return false;
    }
    if (sourceDescription.size() > maximumSourceLength) {
        error = "Описание источника карты слишком длинное";
        return false;
    }

    const auto [minimum, maximum] = std::minmax_element(signedHeightsMeters.begin(),
                                                        signedHeightsMeters.end());
    const std::uint64_t hash = heightHash(signedHeightsMeters, progress, 0.0f, 0.30f);
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    std::error_code fileError;
    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path(), fileError);
    std::filesystem::remove(temporary, fileError);

    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "Не удалось создать файл карты";
        return false;
    }

    output.write(fileMagic.data(), static_cast<std::streamsize>(fileMagic.size()));
    writeValue(output, formatVersion);
    writeValue(output, littleEndianMarker);
    writeValue(output, static_cast<std::uint32_t>(subdivision));
    writeValue(output, topologyVersion);
    writeValue(output, static_cast<std::uint64_t>(signedHeightsMeters.size()));
    writeValue(output, *minimum);
    writeValue(output, *maximum);
    writeValue(output, noDataHeight);
    writeValue(output, static_cast<std::uint16_t>(0));
    writeValue(output, static_cast<std::uint32_t>(sourceDescription.size()));
    writeValue(output, hash);
    output.write(sourceDescription.data(),
                 static_cast<std::streamsize>(sourceDescription.size()));

    constexpr std::size_t blockValues = 1U << 20U;
    std::vector<unsigned char> block(blockValues * sizeof(std::int16_t));
    for (std::size_t offset = 0; offset < signedHeightsMeters.size(); offset += blockValues) {
        const std::size_t count = std::min(blockValues,
                                           signedHeightsMeters.size() - offset);
        for (std::size_t index = 0; index < count; ++index) {
            const std::uint16_t bits = static_cast<std::uint16_t>(
                signedHeightsMeters[offset + index]);
            block[index * 2U] = static_cast<unsigned char>(bits & 0xffU);
            block[index * 2U + 1U] = static_cast<unsigned char>((bits >> 8U) & 0xffU);
        }
        output.write(reinterpret_cast<const char *>(block.data()),
                     static_cast<std::streamsize>(count * 2U));
        if (!output) {
            error = "Ошибка при записи высот в файл карты";
            output.close();
            std::filesystem::remove(temporary, fileError);
            return false;
        }
        if (progress) {
            progress(0.30f
                     + 0.70f * static_cast<float>(offset + count)
                           / static_cast<float>(signedHeightsMeters.size()));
        }
    }
    output.flush();
    output.close();
    if (!output) {
        error = "Не удалось завершить запись файла карты";
        std::filesystem::remove(temporary, fileError);
        return false;
    }

    if (!replaceFile(temporary, path, error)) {
        std::filesystem::remove(temporary, fileError);
        return false;
    }
    if (progress)
        progress(1.0f);
    return true;
}

bool load(const std::filesystem::path &path,
          int expectedSubdivision,
          std::uint64_t expectedCellCount,
          TerrainData &result,
          std::string &error,
          const ProgressCallback &progress)
{
    error.clear();
    result = {};
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "Не удалось открыть файл карты";
        return false;
    }

    std::array<char, fileMagic.size()> magic{};
    input.read(magic.data(), static_cast<std::streamsize>(magic.size()));
    std::uint32_t version = 0;
    std::uint32_t endianMarker = 0;
    std::uint32_t subdivision = 0;
    std::uint32_t topology = 0;
    std::uint64_t cellCount = 0;
    std::int16_t minimum = 0;
    std::int16_t maximum = 0;
    std::int16_t noData = 0;
    std::uint16_t reserved = 0;
    std::uint32_t sourceLength = 0;
    std::uint64_t expectedHash = 0;
    if (!input || magic != fileMagic
        || !readValue(input, version)
        || !readValue(input, endianMarker)
        || !readValue(input, subdivision)
        || !readValue(input, topology)
        || !readValue(input, cellCount)
        || !readValue(input, minimum)
        || !readValue(input, maximum)
        || !readValue(input, noData)
        || !readValue(input, reserved)
        || !readValue(input, sourceLength)
        || !readValue(input, expectedHash)) {
        error = "Заголовок файла карты повреждён";
        return false;
    }
    if (version != formatVersion || endianMarker != littleEndianMarker
        || topology != topologyVersion || noData != noDataHeight) {
        error = "Версия файла карты не поддерживается";
        return false;
    }
    if (static_cast<int>(subdivision) != expectedSubdivision
        || cellCount != expectedCellCount) {
        error = "Файл карты создан для другого уровня икосферы";
        return false;
    }
    if (sourceLength > maximumSourceLength
        || cellCount > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "В заголовке карты указаны неверные размеры";
        return false;
    }

    result.subdivision = static_cast<int>(subdivision);
    result.topology = topology;
    result.minimumHeight = minimum;
    result.maximumHeight = maximum;
    result.sourceDescription.resize(sourceLength);
    input.read(result.sourceDescription.data(),
               static_cast<std::streamsize>(sourceLength));
    result.signedHeightsMeters.resize(static_cast<std::size_t>(cellCount));

    constexpr std::size_t blockValues = 1U << 20U;
    std::vector<unsigned char> block(blockValues * sizeof(std::int16_t));
    for (std::size_t offset = 0; offset < result.signedHeightsMeters.size();
         offset += blockValues) {
        const std::size_t count = std::min(blockValues,
                                           result.signedHeightsMeters.size() - offset);
        input.read(reinterpret_cast<char *>(block.data()),
                   static_cast<std::streamsize>(count * 2U));
        if (!input) {
            error = "Файл карты закончился раньше, чем были прочитаны все ячейки";
            result = {};
            return false;
        }
        for (std::size_t index = 0; index < count; ++index) {
            const std::uint16_t bits = static_cast<std::uint16_t>(block[index * 2U])
                                       | (static_cast<std::uint16_t>(block[index * 2U + 1U])
                                          << 8U);
            result.signedHeightsMeters[offset + index] = static_cast<std::int16_t>(bits);
        }
        if (progress) {
            progress(0.70f * static_cast<float>(offset + count)
                     / static_cast<float>(result.signedHeightsMeters.size()));
        }
    }

    const std::uint64_t actualHash = heightHash(result.signedHeightsMeters,
                                                progress,
                                                0.70f,
                                                1.0f);
    if (actualHash != expectedHash) {
        error = "Контрольная сумма карты не совпадает с её данными";
        result = {};
        return false;
    }
    if (progress)
        progress(1.0f);
    return true;
}

bool loadForSubdivision(const std::filesystem::path &path,
                        int targetSubdivision,
                        std::uint64_t targetCellCount,
                        TerrainData &result,
                        std::string &error,
                        const ProgressCallback &progress)
{
    error.clear();
    result = {};
    if (targetSubdivision < 0 || targetCellCount == 0
        || targetCellCount
               > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "Указаны неверные размеры целевой карты";
        return false;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "Не удалось открыть файл карты";
        return false;
    }

    std::array<char, fileMagic.size()> magic{};
    input.read(magic.data(), static_cast<std::streamsize>(magic.size()));
    std::uint32_t version = 0;
    std::uint32_t endianMarker = 0;
    std::uint32_t subdivision = 0;
    std::uint32_t topology = 0;
    std::uint64_t cellCount = 0;
    std::int16_t minimum = 0;
    std::int16_t maximum = 0;
    std::int16_t noData = 0;
    std::uint16_t reserved = 0;
    std::uint32_t sourceLength = 0;
    std::uint64_t expectedHash = 0;
    if (!input || magic != fileMagic
        || !readValue(input, version)
        || !readValue(input, endianMarker)
        || !readValue(input, subdivision)
        || !readValue(input, topology)
        || !readValue(input, cellCount)
        || !readValue(input, minimum)
        || !readValue(input, maximum)
        || !readValue(input, noData)
        || !readValue(input, reserved)
        || !readValue(input, sourceLength)
        || !readValue(input, expectedHash)) {
        error = "Заголовок файла карты повреждён";
        return false;
    }
    if (version != formatVersion || endianMarker != littleEndianMarker
        || topology != topologyVersion || noData != noDataHeight) {
        error = "Версия файла карты не поддерживается";
        return false;
    }

    const std::uint32_t targetLevel = static_cast<std::uint32_t>(targetSubdivision);
    if (subdivision == targetLevel) {
        input.close();
        return load(path,
                    targetSubdivision,
                    targetCellCount,
                    result,
                    error,
                    progress);
    }
    if (subdivision < targetLevel) {
        error = "Файл карты создан для более грубого уровня икосферы";
        return false;
    }
    if (sourceLength > maximumSourceLength) {
        error = "В заголовке карты указаны неверные размеры";
        return false;
    }

    std::uint64_t descendantsPerTargetCell = 1;
    for (std::uint32_t level = targetLevel; level < subdivision; ++level) {
        if (descendantsPerTargetCell
            > std::numeric_limits<std::uint64_t>::max() / 4U) {
            error = "Разница уровней карты слишком велика";
            return false;
        }
        descendantsPerTargetCell *= 4U;
    }
    if (targetCellCount
            > std::numeric_limits<std::uint64_t>::max()
                  / descendantsPerTargetCell
        || targetCellCount * descendantsPerTargetCell != cellCount
        || descendantsPerTargetCell
               > static_cast<std::uint64_t>(
                     std::numeric_limits<std::int64_t>::max())
                     / 32768U) {
        error = "Размер карты не соответствует иерархии икосферы";
        return false;
    }

    result.subdivision = targetSubdivision;
    result.topology = topology;
    result.sourceDescription.resize(sourceLength);
    input.read(result.sourceDescription.data(),
               static_cast<std::streamsize>(sourceLength));
    if (!input) {
        error = "Файл карты закончился внутри описания источника";
        result = {};
        return false;
    }
    result.signedHeightsMeters.resize(static_cast<std::size_t>(targetCellCount));

    constexpr std::size_t blockValues = 1U << 20U;
    std::vector<unsigned char> block(blockValues * sizeof(std::int16_t));
    std::uint64_t actualHash = fnvOffset;
    std::uint64_t processedValues = 0;
    std::uint64_t valuesInGroup = 0;
    std::uint64_t outputIndex = 0;
    std::uint64_t landCount = 0;
    std::uint64_t waterCount = 0;
    std::int64_t landSum = 0;
    std::int64_t waterSum = 0;

    const auto roundedAverage = [](std::int64_t sum,
                                   std::uint64_t count) -> std::int16_t {
        const std::int64_t divisor = static_cast<std::int64_t>(count);
        if (sum >= 0)
            return static_cast<std::int16_t>((sum + divisor / 2) / divisor);
        return static_cast<std::int16_t>(
            -((-sum + divisor / 2) / divisor));
    };
    const auto finishGroup = [&]() {
        std::int16_t aggregated = noDataHeight;
        if (landCount >= waterCount && landCount > 0)
            aggregated = roundedAverage(landSum, landCount);
        else if (waterCount > 0)
            aggregated = roundedAverage(waterSum, waterCount);
        result.signedHeightsMeters[static_cast<std::size_t>(outputIndex++)] = aggregated;
        valuesInGroup = 0;
        landCount = 0;
        waterCount = 0;
        landSum = 0;
        waterSum = 0;
    };

    while (processedValues < cellCount) {
        const std::size_t count = static_cast<std::size_t>(
            std::min<std::uint64_t>(blockValues, cellCount - processedValues));
        input.read(reinterpret_cast<char *>(block.data()),
                   static_cast<std::streamsize>(count * sizeof(std::int16_t)));
        if (!input) {
            error = "Файл карты закончился раньше, чем были прочитаны все ячейки";
            result = {};
            return false;
        }

        for (std::size_t index = 0; index < count; ++index) {
            const unsigned char low = block[index * 2U];
            const unsigned char high = block[index * 2U + 1U];
            actualHash ^= low;
            actualHash *= fnvPrime;
            actualHash ^= high;
            actualHash *= fnvPrime;

            const std::uint16_t bits = static_cast<std::uint16_t>(low)
                                       | (static_cast<std::uint16_t>(high) << 8U);
            const std::int16_t height = static_cast<std::int16_t>(bits);
            if (height != noDataHeight) {
                if (height > 0) {
                    ++landCount;
                    landSum += height;
                } else {
                    ++waterCount;
                    waterSum += height;
                }
            }

            ++valuesInGroup;
            if (valuesInGroup == descendantsPerTargetCell)
                finishGroup();
        }
        processedValues += count;
        if (progress) {
            progress(0.95f * static_cast<float>(processedValues)
                     / static_cast<float>(cellCount));
        }
    }

    if (actualHash != expectedHash) {
        error = "Контрольная сумма карты не совпадает с её данными";
        result = {};
        return false;
    }
    if (valuesInGroup != 0 || outputIndex != targetCellCount) {
        error = "Размер карты не соответствует иерархии икосферы";
        result = {};
        return false;
    }

    const auto [targetMinimum, targetMaximum] =
        std::minmax_element(result.signedHeightsMeters.begin(),
                            result.signedHeightsMeters.end());
    result.minimumHeight = *targetMinimum;
    result.maximumHeight = *targetMaximum;
    if (progress)
        progress(1.0f);
    return true;
}

}
