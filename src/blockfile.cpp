#include "blockfile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>
#include <type_traits>
#include <vector>

namespace sources {
namespace {

constexpr std::array<char, 8> fileMagic =
    {'D', 'S', 'W', 'B', 'L', 'K', '1', '\0'};
constexpr std::uint32_t legacyFormatVersion = 1;
constexpr std::uint32_t versionTwoFormatVersion = 2;
constexpr std::uint32_t formatVersion = 3;
constexpr std::uint32_t littleEndianMarker = 0x01020304U;
constexpr std::uint64_t maximumBlockCount = 1'000'000;
constexpr std::uint32_t maximumIntervalsPerBlock = 4096;
constexpr std::uint64_t maximumPayloadSize = 256ULL * 1024ULL * 1024ULL;
constexpr double maximumSourceDisplacementMeters = 1'000'000.0;
constexpr std::size_t legacyBytesPerBlock =
    8U * sizeof(double) + sizeof(std::uint32_t);
constexpr std::size_t bytesPerBlockPrefix =
    8U * sizeof(double) + sizeof(std::uint32_t);
constexpr std::size_t bytesPerVersionTwoInterval =
    2U * sizeof(std::uint32_t) + sizeof(std::int8_t);
constexpr std::size_t bytesPerVersionThreeInterval =
    bytesPerVersionTwoInterval + sizeof(double);
constexpr std::uint64_t fnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t fnvPrime = 1099511628211ULL;

template<typename Value>
void appendValue(std::vector<unsigned char> &bytes, Value value)
{
    static_assert(std::is_integral_v<Value>);
    using Unsigned = std::make_unsigned_t<Value>;
    const Unsigned bits = static_cast<Unsigned>(value);
    for (std::size_t index = 0; index < sizeof(Value); ++index) {
        bytes.push_back(
            static_cast<unsigned char>((bits >> (index * 8U)) & 0xffU));
    }
}

template<typename Value>
void writeValue(std::ostream &stream, Value value)
{
    std::vector<unsigned char> bytes;
    bytes.reserve(sizeof(Value));
    appendValue(bytes, value);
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

template<typename Value>
bool readPayloadValue(const std::vector<unsigned char> &bytes,
                      std::size_t &offset,
                      Value &value)
{
    static_assert(std::is_integral_v<Value>);
    if (offset > bytes.size() || bytes.size() - offset < sizeof(Value))
        return false;
    using Unsigned = std::make_unsigned_t<Value>;
    Unsigned bits = 0;
    for (std::size_t index = 0; index < sizeof(Value); ++index) {
        bits |= static_cast<Unsigned>(bytes[offset + index])
                << (index * 8U);
    }
    offset += sizeof(Value);
    value = static_cast<Value>(bits);
    return true;
}

void appendDouble(std::vector<unsigned char> &bytes, double value)
{
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    appendValue(bytes, bits);
}

bool readDouble(const std::vector<unsigned char> &bytes,
                std::size_t &offset,
                double &value)
{
    std::uint64_t bits = 0;
    if (!readPayloadValue(bytes, offset, bits))
        return false;
    std::memcpy(&value, &bits, sizeof(value));
    return true;
}

std::uint64_t checksum(const std::vector<unsigned char> &bytes)
{
    std::uint64_t hash = fnvOffset;
    for (const unsigned char byte : bytes) {
        hash ^= byte;
        hash *= fnvPrime;
    }
    return hash;
}

bool validDirection(VerticalDirection direction) noexcept
{
    return direction == VerticalDirection::Rising
           || direction == VerticalDirection::Lowering;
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
            error = "Не удалось заменить существующий файл блоков: "
                    + fileError.message();
            return false;
        }
        std::filesystem::rename(temporary, target, fileError);
        if (fileError) {
            std::error_code restoreError;
            std::filesystem::rename(backup, target, restoreError);
            error = "Не удалось сохранить новый файл блоков: "
                    + fileError.message();
            return false;
        }
        std::filesystem::remove(backup, fileError);
        return true;
    }

    fileError.clear();
    std::filesystem::rename(temporary, target, fileError);
    if (fileError) {
        error = "Не удалось сохранить файл блоков: " + fileError.message();
        return false;
    }
    return true;
}

}

bool validate(const SourceBlock &block, std::string &error)
{
    error.clear();
    for (const GeographicPoint &corner : block.corners) {
        if (!std::isfinite(corner.latitudeDegrees)
            || corner.latitudeDegrees < -90.0
            || corner.latitudeDegrees > 90.0
            || !std::isfinite(corner.longitudeDegrees)
            || corner.longitudeDegrees < -180.0
            || corner.longitudeDegrees > 180.0) {
            error = "В файле блоков обнаружены неверные координаты.";
            return false;
        }
    }
    if (block.intervals.empty()) {
        error = "Для блока не задано ни одного интервала движения.";
        return false;
    }
    if (block.intervals.size() > maximumIntervalsPerBlock) {
        error = "Для одного блока задано слишком много интервалов движения.";
        return false;
    }
    for (const MotionInterval &interval : block.intervals) {
        if (interval.startTimeSeconds > interval.endTimeSeconds) {
            error = "Начало интервала движения находится после его конца.";
            return false;
        }
        if (!validDirection(interval.direction)) {
            error = "В интервале движения указано неизвестное направление.";
            return false;
        }
        if (!std::isfinite(interval.heightMeters)
            || interval.heightMeters <= 0.0
            || interval.heightMeters > maximumSourceDisplacementMeters) {
            error = "Высота движения должна быть больше нуля и не превышать 1 000 000 м.";
            return false;
        }
    }
    for (std::size_t index = 1; index < block.intervals.size(); ++index) {
        const MotionInterval &previous = block.intervals[index - 1U];
        const MotionInterval &current = block.intervals[index];
        if (current.startTimeSeconds <= previous.endTimeSeconds) {
            error = "Интервалы движения блока пересекаются или идут не по времени.";
            return false;
        }
    }
    return true;
}

bool save(const std::filesystem::path &path,
          const std::vector<SourceBlock> &blocks,
          std::string &error)
{
    error.clear();
    if (path.empty()) {
        error = "Не указан путь к файлу блоков.";
        return false;
    }
    if (blocks.size() > maximumBlockCount) {
        error = "В одном файле слишком много блоков.";
        return false;
    }

    std::uint64_t payloadSize = 0;
    for (const SourceBlock &block : blocks) {
        if (!validate(block, error))
            return false;
        const std::uint64_t blockSize =
            bytesPerBlockPrefix
            + static_cast<std::uint64_t>(block.intervals.size())
                  * bytesPerVersionThreeInterval;
        if (blockSize > maximumPayloadSize
            || payloadSize > maximumPayloadSize - blockSize) {
            error = "Данные блоков слишком велики для одного файла.";
            return false;
        }
        payloadSize += blockSize;
    }

    std::vector<unsigned char> payload;
    payload.reserve(static_cast<std::size_t>(payloadSize));
    for (const SourceBlock &block : blocks) {
        for (const GeographicPoint &corner : block.corners) {
            appendDouble(payload, corner.latitudeDegrees);
            appendDouble(payload, corner.longitudeDegrees);
        }
        appendValue(payload,
                    static_cast<std::uint32_t>(block.intervals.size()));
        for (const MotionInterval &interval : block.intervals) {
            appendValue(payload, interval.startTimeSeconds);
            appendValue(payload, interval.endTimeSeconds);
            appendValue(payload,
                        static_cast<std::int8_t>(interval.direction));
            appendDouble(payload, interval.heightMeters);
        }
    }

    std::filesystem::path temporary = path;
    temporary += ".tmp";
    std::error_code fileError;
    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path(), fileError);
    std::filesystem::remove(temporary, fileError);

    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "Не удалось создать файл блоков.";
        return false;
    }
    output.write(fileMagic.data(), static_cast<std::streamsize>(fileMagic.size()));
    writeValue(output, formatVersion);
    writeValue(output, littleEndianMarker);
    writeValue(output, static_cast<std::uint64_t>(blocks.size()));
    writeValue(output, static_cast<std::uint64_t>(payload.size()));
    writeValue(output, checksum(payload));
    output.write(reinterpret_cast<const char *>(payload.data()),
                 static_cast<std::streamsize>(payload.size()));
    output.flush();
    output.close();
    if (!output) {
        error = "Ошибка при записи файла блоков.";
        std::filesystem::remove(temporary, fileError);
        return false;
    }
    if (!replaceFile(temporary, path, error)) {
        std::filesystem::remove(temporary, fileError);
        return false;
    }
    return true;
}

bool load(const std::filesystem::path &path,
          std::vector<SourceBlock> &blocks,
          std::string &error)
{
    error.clear();
    blocks.clear();
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "Не удалось открыть файл блоков.";
        return false;
    }

    std::array<char, fileMagic.size()> magic{};
    std::uint32_t version = 0;
    std::uint32_t endianMarker = 0;
    std::uint64_t count = 0;
    std::uint64_t payloadSize = 0;
    std::uint64_t expectedChecksum = 0;
    input.read(magic.data(), static_cast<std::streamsize>(magic.size()));
    if (!input || magic != fileMagic
        || !readValue(input, version)
        || !readValue(input, endianMarker)
        || !readValue(input, count)
        || !readValue(input, payloadSize)
        || !readValue(input, expectedChecksum)) {
        error = "Заголовок файла блоков повреждён.";
        return false;
    }
    if ((version != legacyFormatVersion
         && version != versionTwoFormatVersion
         && version != formatVersion)
        || endianMarker != littleEndianMarker) {
        error = "Версия файла блоков не поддерживается.";
        return false;
    }
    if (count > maximumBlockCount
        || payloadSize > maximumPayloadSize
        || payloadSize
               > static_cast<std::uint64_t>(
                   std::numeric_limits<std::size_t>::max())) {
        error = "В заголовке файла блоков указаны неверные размеры.";
        return false;
    }
    if (version == legacyFormatVersion
        && (count > maximumPayloadSize / legacyBytesPerBlock
            || payloadSize != count * legacyBytesPerBlock)) {
        error = "В заголовке старого файла блоков указаны неверные размеры.";
        return false;
    }
    const std::uint64_t minimumVariableBlockSize =
        bytesPerBlockPrefix
        + (version == versionTwoFormatVersion
               ? bytesPerVersionTwoInterval
               : bytesPerVersionThreeInterval);
    if (version != legacyFormatVersion
        && count > payloadSize / minimumVariableBlockSize) {
        error = "В заголовке файла блоков указаны неверные размеры.";
        return false;
    }

    std::vector<unsigned char> payload(static_cast<std::size_t>(payloadSize));
    input.read(reinterpret_cast<char *>(payload.data()),
               static_cast<std::streamsize>(payload.size()));
    if (!input || input.peek() != std::char_traits<char>::eof()) {
        error = "Размер файла блоков не совпадает с его заголовком.";
        return false;
    }
    if (checksum(payload) != expectedChecksum) {
        error = "Контрольная сумма файла блоков не совпадает с данными.";
        return false;
    }

    std::vector<SourceBlock> loaded;
    loaded.reserve(static_cast<std::size_t>(count));
    std::size_t offset = 0;
    for (std::uint64_t index = 0; index < count; ++index) {
        SourceBlock block;
        block.intervals.clear();
        bool readSucceeded = true;
        for (GeographicPoint &corner : block.corners) {
            readSucceeded =
                readSucceeded
                && readDouble(payload, offset, corner.latitudeDegrees)
                && readDouble(payload, offset, corner.longitudeDegrees);
        }
        if (version == legacyFormatVersion) {
            std::uint32_t startTimeSeconds = 0;
            readSucceeded =
                readSucceeded
                && readPayloadValue(payload, offset, startTimeSeconds);
            block.intervals.push_back({startTimeSeconds,
                                       startTimeSeconds,
                                       VerticalDirection::Rising});
        } else {
            const std::size_t bytesPerStoredInterval =
                version == versionTwoFormatVersion
                    ? bytesPerVersionTwoInterval
                    : bytesPerVersionThreeInterval;
            std::uint32_t intervalCount = 0;
            readSucceeded =
                readSucceeded
                && readPayloadValue(payload, offset, intervalCount);
            if (!readSucceeded
                || intervalCount == 0
                || intervalCount > maximumIntervalsPerBlock
                || offset > payload.size()
                || static_cast<std::size_t>(intervalCount)
                       > (payload.size() - offset)
                             / bytesPerStoredInterval) {
                error = "В файле блоков указан неверный список интервалов.";
                return false;
            }
            block.intervals.reserve(intervalCount);
            for (std::uint32_t intervalIndex = 0;
                 intervalIndex < intervalCount;
                 ++intervalIndex) {
                MotionInterval interval;
                std::int8_t direction = 0;
                readSucceeded =
                    readSucceeded
                    && readPayloadValue(payload,
                                        offset,
                                        interval.startTimeSeconds)
                    && readPayloadValue(payload,
                                        offset,
                                        interval.endTimeSeconds)
                    && readPayloadValue(payload, offset, direction);
                if (version == formatVersion) {
                    readSucceeded =
                        readSucceeded
                        && readDouble(payload,
                                      offset,
                                      interval.heightMeters);
                } else {
                    interval.heightMeters = 1.0;
                }
                interval.direction =
                    static_cast<VerticalDirection>(direction);
                block.intervals.push_back(interval);
            }
        }
        if (!readSucceeded || !validate(block, error)) {
            if (error.empty())
                error = "Записи в файле блоков повреждены.";
            return false;
        }
        loaded.push_back(std::move(block));
    }
    if (offset != payload.size()) {
        error = "После последней записи в файле блоков найдены лишние данные.";
        return false;
    }

    blocks = std::move(loaded);
    return true;
}

}
