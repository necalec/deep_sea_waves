#include "waveabsfile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <new>
#include <system_error>
#include <type_traits>
#include <utility>

namespace waveabs {
namespace {

constexpr std::array<char, 8> fileMagic =
    {'D', 'S', 'W', 'E', 'N', 'D', '1', '\0'};
constexpr std::uint32_t littleEndianMarker = 0x01020304U;
constexpr std::uint32_t reservedValue = 0;
constexpr std::uint64_t fnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t fnvPrime = 1099511628211ULL;
constexpr std::size_t headerPrefixSize = 92U;
constexpr std::size_t checksumSize = sizeof(std::uint64_t);
constexpr std::size_t headerSize = headerPrefixSize + checksumSize;
constexpr std::size_t valuesPerBlock = 1U << 20U;

static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559,
              "The .dswend format requires 32-bit IEEE-754 float");
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559,
              "The .dswend format requires 64-bit IEEE-754 double");

template<typename Value>
void encodeValue(unsigned char *bytes, Value value) noexcept
{
    static_assert(std::is_integral_v<Value>);
    using Unsigned = std::make_unsigned_t<Value>;
    const Unsigned bits = static_cast<Unsigned>(value);
    for (std::size_t index = 0; index < sizeof(Value); ++index) {
        bytes[index] = static_cast<unsigned char>(
            (bits >> (index * 8U)) & static_cast<Unsigned>(0xffU));
    }
}

template<typename Value>
void appendValue(std::vector<unsigned char> &bytes, Value value)
{
    const std::size_t offset = bytes.size();
    bytes.resize(offset + sizeof(Value));
    encodeValue(bytes.data() + offset, value);
}

template<typename Value>
void decodeValue(const unsigned char *bytes, Value &value) noexcept
{
    static_assert(std::is_integral_v<Value>);
    using Unsigned = std::make_unsigned_t<Value>;
    Unsigned bits = 0;
    for (std::size_t index = 0; index < sizeof(Value); ++index)
        bits |= static_cast<Unsigned>(bytes[index]) << (index * 8U);
    value = static_cast<Value>(bits);
}

template<typename Value>
bool readValue(const std::vector<unsigned char> &bytes,
               std::size_t &offset,
               Value &value)
{
    static_assert(std::is_integral_v<Value>);
    if (offset > bytes.size() || bytes.size() - offset < sizeof(Value))
        return false;
    decodeValue(bytes.data() + offset, value);
    offset += sizeof(Value);
    return true;
}

std::uint32_t floatBits(float value) noexcept
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

float floatFromBits(std::uint32_t bits) noexcept
{
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::uint64_t doubleBits(double value) noexcept
{
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

double doubleFromBits(std::uint64_t bits) noexcept
{
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void updateChecksum(std::uint64_t &hash,
                    const unsigned char *bytes,
                    std::size_t size) noexcept
{
    for (std::size_t index = 0; index < size; ++index) {
        hash ^= bytes[index];
        hash *= fnvPrime;
    }
}

bool checkedAdd(std::uint64_t &value, std::uint64_t addition) noexcept
{
    if (addition > std::numeric_limits<std::uint64_t>::max() - value)
        return false;
    value += addition;
    return true;
}

bool checkedProduct(std::uint64_t first,
                    std::uint64_t second,
                    std::uint64_t &result) noexcept
{
    if (first != 0 && second > std::numeric_limits<std::uint64_t>::max() / first)
        return false;
    result = first * second;
    return true;
}

class PayloadWriter
{
public:
    PayloadWriter(std::ostream &stream, std::uint64_t hash)
        : stream_(stream), hash_(hash) {}

    bool bytes(const unsigned char *data, std::size_t size)
    {
        if (size == 0)
            return true;
        updateChecksum(hash_, data, size);
        stream_.write(reinterpret_cast<const char *>(data),
                      static_cast<std::streamsize>(size));
        return static_cast<bool>(stream_);
    }

    template<typename Value>
    bool integer(Value value)
    {
        std::array<unsigned char, sizeof(Value)> data{};
        encodeValue(data.data(), value);
        return bytes(data.data(), data.size());
    }

    std::uint64_t hash() const noexcept { return hash_; }

private:
    std::ostream &stream_;
    std::uint64_t hash_;
};

class PayloadReader
{
public:
    PayloadReader(std::istream &stream, std::uint64_t hash)
        : stream_(stream), hash_(hash) {}

    bool bytes(unsigned char *data, std::size_t size)
    {
        if (size == 0)
            return true;
        stream_.read(reinterpret_cast<char *>(data),
                     static_cast<std::streamsize>(size));
        if (!stream_)
            return false;
        updateChecksum(hash_, data, size);
        return true;
    }

    template<typename Value>
    bool integer(Value &value)
    {
        std::array<unsigned char, sizeof(Value)> data{};
        if (!bytes(data.data(), data.size()))
            return false;
        decodeValue(data.data(), value);
        return true;
    }

    std::uint64_t hash() const noexcept { return hash_; }

private:
    std::istream &stream_;
    std::uint64_t hash_;
};

bool meshIdentityValid(const MeshIdentity &mesh, std::string &error)
{
    std::uint64_t expectedCellCount = 0;
    if (!fullSphereCellCount(mesh.subdivision, expectedCellCount)
        || mesh.cellCount != expectedCellCount
        || mesh.cellCount > maximumStoredCellCount) {
        error = "Указаны неверные размеры сетки результата.";
        return false;
    }
    if (mesh.topologyVersion == 0) {
        error = "Не задана версия топологии сетки результата.";
        return false;
    }
    if (mesh.bathymetryFingerprint == 0) {
        error = "Не задан отпечаток батиметрии результата.";
        return false;
    }
    return true;
}

bool validateData(const MaximumHeightData &data,
                  float &maximumHeight,
                  std::uint64_t &mareographBytes,
                  std::uint64_t &snapshotBytes,
                  std::string &error,
                  const ProgressCallback &progress = {})
{
    error.clear();
    maximumHeight = 0.0f;
    mareographBytes = 0;
    snapshotBytes = 0;
    if (!meshIdentityValid(data.mesh, error))
        return false;
    if (data.mesh.cellCount > std::numeric_limits<std::size_t>::max()
        || data.maximumAbsoluteHeightMeters.size()
               != static_cast<std::size_t>(data.mesh.cellCount)) {
        error = "Число высот не соответствует уровню полной икосферы.";
        return false;
    }
    if (!std::isfinite(data.simulationTimeSeconds)
        || data.simulationTimeSeconds < 0.0
        || data.simulationTimeSeconds > maximumStoredSimulationTimeSeconds) {
        error = "Время расчёта должно быть конечным и неотрицательным.";
        return false;
    }
    if (data.mareographs.size() > maximumStoredMareographCount
        || data.snapshots.size() > maximumStoredSnapshotCount) {
        error = "В результате слишком много мареографов или снимков.";
        return false;
    }
    if (!data.snapshots.empty() && data.snapshotIntervalSeconds == 0) {
        error = "Для снимков не задан интервал сохранения.";
        return false;
    }

    const std::size_t maximumCount = data.maximumAbsoluteHeightMeters.size();
    for (std::size_t index = 0; index < maximumCount; ++index) {
        const float value = data.maximumAbsoluteHeightMeters[index];
        if (!std::isfinite(value) || value < 0.0f
            || value > maximumStoredHeightMeters) {
            error = "Карта максимумов содержит некорректную высоту.";
            return false;
        }
        maximumHeight = std::max(maximumHeight, value);
        if (progress && (index & 0xFFFFFU) == 0U)
            progress(0.2f * static_cast<float>(index)
                     / static_cast<float>(std::max<std::size_t>(1, maximumCount)));
    }

    for (const MaximumHeightData::MareographSeries &series : data.mareographs) {
        if (series.name.size() > maximumStoredNameBytes
            || series.timeSeconds.size() != series.heightMeters.size()) {
            error = "Данные мареографа имеют неверный размер.";
            return false;
        }
        if (!std::isfinite(series.latitudeDegrees)
            || !std::isfinite(series.longitudeDegrees)
            || series.latitudeDegrees < -90.0 || series.latitudeDegrees > 90.0
            || series.longitudeDegrees < -180.0 || series.longitudeDegrees > 180.0) {
            error = "Координаты мареографа некорректны.";
            return false;
        }
        std::uint64_t samplesBytes = 0;
        if (!checkedProduct(series.timeSeconds.size(), 12U, samplesBytes)
            || !checkedAdd(mareographBytes, 32U)
            || !checkedAdd(mareographBytes, series.name.size())
            || !checkedAdd(mareographBytes, samplesBytes)) {
            error = "Данные мареографов слишком велики.";
            return false;
        }
        double previousTime = -1.0;
        for (std::size_t index = 0; index < series.timeSeconds.size(); ++index) {
            const double time = series.timeSeconds[index];
            const float height = series.heightMeters[index];
            if (!std::isfinite(time) || time < 0.0
                || time > maximumStoredSimulationTimeSeconds
                || time < previousTime || !std::isfinite(height)
                || std::abs(height) > maximumStoredHeightMeters) {
                error = "Временной ряд мареографа содержит некорректные значения.";
                return false;
            }
            previousTime = time;
        }
    }

    double previousSnapshotTime = -1.0;
    for (const MaximumHeightData::WaveSnapshot &snapshot : data.snapshots) {
        const std::uint32_t maximumShift = static_cast<std::uint32_t>(
            std::max(0, data.mesh.subdivision) * 2);
        const bool validCellLevelShift =
            snapshot.cellLevelShift <= maximumShift
            && (snapshot.cellLevelShift % 2U) == 0U;
        const std::uint64_t snapshotCellCount = validCellLevelShift
            ? data.mesh.cellCount >> snapshot.cellLevelShift
            : 0U;
        if (snapshot.cellIndices.size() != snapshot.heightMeters.size()
            || !std::isfinite(snapshot.simulationTimeSeconds)
            || snapshot.simulationTimeSeconds < 0.0
            || snapshot.simulationTimeSeconds > data.simulationTimeSeconds + 1.0e-6
            || snapshot.simulationTimeSeconds <= previousSnapshotTime
            || !validCellLevelShift || snapshotCellCount == 0U) {
            error = "Снимки волн имеют неверное время или размер.";
            return false;
        }
        previousSnapshotTime = snapshot.simulationTimeSeconds;
        std::uint64_t entryBytes = 0;
        if (!checkedProduct(snapshot.cellIndices.size(), 8U, entryBytes)
            || !checkedAdd(snapshotBytes, 24U)
            || !checkedAdd(snapshotBytes, entryBytes)) {
            error = "Снимки волн слишком велики.";
            return false;
        }
        std::uint32_t previousCell = 0;
        bool hasPrevious = false;
        for (std::size_t index = 0; index < snapshot.cellIndices.size(); ++index) {
            const std::uint32_t cell = snapshot.cellIndices[index];
            const float height = snapshot.heightMeters[index];
            if (cell >= snapshotCellCount
                || (hasPrevious && cell <= previousCell)
                || !std::isfinite(height) || height == 0.0f
                || std::abs(height) > maximumStoredHeightMeters) {
                error = "Снимок волн содержит некорректную ячейку или высоту.";
                return false;
            }
            previousCell = cell;
            hasPrevious = true;
        }
    }
    if (progress)
        progress(0.2f);
    return true;
}

std::vector<unsigned char> makeHeaderPrefix(const MaximumHeightData &data,
                                            float maximumHeight,
                                            std::uint64_t maximumBytes,
                                            std::uint64_t mareographBytes,
                                            std::uint64_t snapshotBytes)
{
    std::vector<unsigned char> prefix(fileMagic.begin(), fileMagic.end());
    prefix.reserve(headerPrefixSize);
    appendValue(prefix, currentFormatVersion);
    appendValue(prefix, littleEndianMarker);
    appendValue(prefix, static_cast<std::uint32_t>(data.mesh.subdivision));
    appendValue(prefix, data.mesh.topologyVersion);
    appendValue(prefix, data.mesh.bathymetryFingerprint);
    appendValue(prefix, data.mesh.cellCount);
    appendValue(prefix, doubleBits(data.simulationTimeSeconds));
    appendValue(prefix, floatBits(maximumHeight));
    appendValue(prefix, data.snapshotIntervalSeconds);
    appendValue(prefix, static_cast<std::uint32_t>(data.mareographs.size()));
    appendValue(prefix, static_cast<std::uint32_t>(data.snapshots.size()));
    appendValue(prefix, reservedValue);
    appendValue(prefix, maximumBytes);
    appendValue(prefix, mareographBytes);
    appendValue(prefix, snapshotBytes);
    return prefix;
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
            error = "Не удалось заменить существующий файл результата: " + fileError.message();
            return false;
        }
        std::filesystem::rename(temporary, target, fileError);
        if (fileError) {
            std::error_code ignored;
            std::filesystem::rename(backup, target, ignored);
            error = "Не удалось сохранить новый файл результата: " + fileError.message();
            return false;
        }
        std::filesystem::remove(backup, fileError);
        return true;
    }
    fileError.clear();
    std::filesystem::rename(temporary, target, fileError);
    if (fileError) {
        error = "Не удалось сохранить файл результата: " + fileError.message();
        return false;
    }
    return true;
}

void removeTemporaryFileNoThrow(const std::filesystem::path &target) noexcept
{
    try {
        std::filesystem::path temporary = target;
        temporary += ".tmp";
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    } catch (...) {}
}

template<typename Value>
bool readHeaderValue(const std::vector<unsigned char> &header,
                     std::size_t &offset,
                     Value &value,
                     std::string &error)
{
    if (readValue(header, offset, value))
        return true;
    error = "Заголовок файла результата повреждён.";
    return false;
}

}

void BathymetryFingerprintBuilder::appendSignedHeight(
    std::int16_t signedHeightMeters) noexcept
{
    const std::uint16_t bits = static_cast<std::uint16_t>(signedHeightMeters);
    const std::array<unsigned char, 2> bytes = {
        static_cast<unsigned char>(bits & 0xffU),
        static_cast<unsigned char>((bits >> 8U) & 0xffU),
    };
    updateChecksum(hash_, bytes.data(), bytes.size());
    ++cellCount_;
}

std::uint64_t computeBathymetryFingerprint(
    const std::vector<std::int16_t> &signedHeightsMeters) noexcept
{
    BathymetryFingerprintBuilder builder;
    for (const std::int16_t height : signedHeightsMeters)
        builder.appendSignedHeight(height);
    return builder.value();
}

bool fullSphereCellCount(int subdivision, std::uint64_t &cellCount) noexcept
{
    cellCount = 0;
    if (subdivision < 0 || subdivision > maximumSupportedSubdivision)
        return false;
    std::uint64_t count = 20;
    for (int level = 0; level < subdivision; ++level) {
        if (count > maximumStoredCellCount / 4U)
            return false;
        count *= 4U;
    }
    if (count > maximumStoredCellCount)
        return false;
    cellCount = count;
    return true;
}

bool validate(const MaximumHeightData &data, std::string &error)
{
    try {
        float maximum = 0.0f;
        std::uint64_t mareographBytes = 0, snapshotBytes = 0;
        return validateData(data, maximum, mareographBytes, snapshotBytes, error);
    } catch (const std::bad_alloc &) {
        error = "Недостаточно памяти для проверки результата.";
    } catch (const std::exception &exception) {
        error = exception.what();
    } catch (...) {
        error = "Не удалось проверить результат.";
    }
    return false;
}

static bool saveImpl(const std::filesystem::path &path,
                     const MaximumHeightData &data,
                     std::string &error,
                     const ProgressCallback &progress)
{
    if (path.empty()) {
        error = "Не указан путь к файлу результата.";
        return false;
    }
    float maximumHeight = 0.0f;
    std::uint64_t mareographBytes = 0, snapshotBytes = 0;
    if (!validateData(data, maximumHeight, mareographBytes, snapshotBytes,
                      error, progress))
        return false;
    std::uint64_t maximumBytes = 0;
    if (!checkedProduct(data.mesh.cellCount, 4U, maximumBytes)) {
        error = "Карта максимумов слишком велика.";
        return false;
    }
    const std::vector<unsigned char> header = makeHeaderPrefix(
        data, maximumHeight, maximumBytes, mareographBytes, snapshotBytes);
    if (header.size() != headerPrefixSize) {
        error = "Не удалось сформировать заголовок файла результата.";
        return false;
    }

    std::filesystem::path temporary = path;
    temporary += ".tmp";
    std::error_code fileError;
    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path(), fileError);
    if (fileError) {
        error = "Не удалось создать каталог для результата: " + fileError.message();
        return false;
    }
    std::filesystem::remove(temporary, fileError);
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "Не удалось создать файл результата.";
        return false;
    }
    output.write(reinterpret_cast<const char *>(header.data()),
                 static_cast<std::streamsize>(header.size()));
    const std::array<unsigned char, checksumSize> placeholder{};
    output.write(reinterpret_cast<const char *>(placeholder.data()),
                 static_cast<std::streamsize>(placeholder.size()));
    std::uint64_t initialHash = fnvOffset;
    updateChecksum(initialHash, header.data(), header.size());
    PayloadWriter writer(output, initialHash);

    std::vector<unsigned char> block;
    const std::size_t maximumCount = data.maximumAbsoluteHeightMeters.size();
    for (std::size_t offset = 0; offset < maximumCount; offset += valuesPerBlock) {
        const std::size_t count = std::min(valuesPerBlock, maximumCount - offset);
        block.clear();
        block.reserve(count * 4U);
        for (std::size_t index = 0; index < count; ++index)
            appendValue(block, floatBits(data.maximumAbsoluteHeightMeters[offset + index]));
        if (!writer.bytes(block.data(), block.size())) {
            error = "Ошибка при записи карты максимальных высот.";
            return false;
        }
        if (progress)
            progress(0.2f + 0.45f * static_cast<float>(offset + count)
                                  / static_cast<float>(std::max<std::size_t>(1, maximumCount)));
    }

    for (const MaximumHeightData::MareographSeries &series : data.mareographs) {
        if (!writer.integer(static_cast<std::uint32_t>(series.name.size()))
            || !writer.integer(reservedValue)
            || !writer.integer(static_cast<std::uint64_t>(series.timeSeconds.size()))
            || !writer.integer(doubleBits(series.latitudeDegrees))
            || !writer.integer(doubleBits(series.longitudeDegrees))
            || !writer.bytes(reinterpret_cast<const unsigned char *>(series.name.data()),
                             series.name.size())) {
            error = "Ошибка при записи мареографов.";
            return false;
        }
        for (std::size_t index = 0; index < series.timeSeconds.size(); ++index) {
            if (!writer.integer(doubleBits(series.timeSeconds[index]))
                || !writer.integer(floatBits(series.heightMeters[index]))) {
                error = "Ошибка при записи показаний мареографа.";
                return false;
            }
        }
    }

    for (const MaximumHeightData::WaveSnapshot &snapshot : data.snapshots) {
        float snapshotMaximum = 0.0f;
        for (const float value : snapshot.heightMeters)
            snapshotMaximum = std::max(snapshotMaximum, std::abs(value));
        if (!writer.integer(doubleBits(snapshot.simulationTimeSeconds))
            || !writer.integer(floatBits(snapshotMaximum))
            || !writer.integer(snapshot.cellLevelShift)
            || !writer.integer(static_cast<std::uint64_t>(snapshot.cellIndices.size()))) {
            error = "Ошибка при записи снимка волны.";
            return false;
        }
        for (std::size_t index = 0; index < snapshot.cellIndices.size(); ++index) {
            if (!writer.integer(snapshot.cellIndices[index])
                || !writer.integer(floatBits(snapshot.heightMeters[index]))) {
                error = "Ошибка при записи ячеек снимка волны.";
                return false;
            }
        }
    }

    output.seekp(static_cast<std::streamoff>(headerPrefixSize), std::ios::beg);
    std::vector<unsigned char> checksum;
    appendValue(checksum, writer.hash());
    output.write(reinterpret_cast<const char *>(checksum.data()),
                 static_cast<std::streamsize>(checksum.size()));
    output.flush();
    output.close();
    if (!output) {
        error = "Не удалось завершить запись файла результата.";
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

bool save(const std::filesystem::path &path,
          const MaximumHeightData &data,
          std::string &error,
          const ProgressCallback &progress)
{
    try {
        return saveImpl(path, data, error, progress);
    } catch (const std::bad_alloc &) {
        removeTemporaryFileNoThrow(path);
        error = "Недостаточно памяти для сохранения результата.";
    } catch (const std::exception &exception) {
        removeTemporaryFileNoThrow(path);
        error = exception.what();
    } catch (...) {
        removeTemporaryFileNoThrow(path);
        error = "Не удалось сохранить результат.";
    }
    return false;
}

static bool loadImpl(const std::filesystem::path &path,
                     const MeshIdentity *expectedMesh,
                     MaximumHeightData &result,
                     std::string &error,
                     const ProgressCallback &progress)
{
    result = {};
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "Не удалось открыть файл результата.";
        return false;
    }
    std::vector<unsigned char> header(headerPrefixSize);
    input.read(reinterpret_cast<char *>(header.data()),
               static_cast<std::streamsize>(header.size()));
    std::array<unsigned char, checksumSize> checksumBytes{};
    input.read(reinterpret_cast<char *>(checksumBytes.data()),
               static_cast<std::streamsize>(checksumBytes.size()));
    if (!input) {
        error = "Заголовок файла результата повреждён.";
        return false;
    }
    std::size_t checksumOffset = 0;
    std::vector<unsigned char> checksumVector(checksumBytes.begin(), checksumBytes.end());
    std::uint64_t expectedChecksum = 0;
    if (!readValue(checksumVector, checksumOffset, expectedChecksum)) {
        error = "Контрольная сумма файла результата повреждена.";
        return false;
    }

    std::size_t offset = 0;
    std::array<char, 8> magic{};
    std::memcpy(magic.data(), header.data(), magic.size());
    offset += magic.size();
    std::uint32_t formatVersion = 0, endian = 0, subdivision = 0;
    std::uint32_t topology = 0, maximumBits = 0, interval = 0;
    std::uint32_t mareographCount = 0, snapshotCount = 0, reserved = 0;
    std::uint64_t fingerprint = 0, cellCount = 0, simulationBits = 0;
    std::uint64_t maximumBytes = 0, mareographBytes = 0, snapshotBytes = 0;
    if (magic != fileMagic
        || !readHeaderValue(header, offset, formatVersion, error)
        || !readHeaderValue(header, offset, endian, error)
        || !readHeaderValue(header, offset, subdivision, error)
        || !readHeaderValue(header, offset, topology, error)
        || !readHeaderValue(header, offset, fingerprint, error)
        || !readHeaderValue(header, offset, cellCount, error)
        || !readHeaderValue(header, offset, simulationBits, error)
        || !readHeaderValue(header, offset, maximumBits, error)
        || !readHeaderValue(header, offset, interval, error)
        || !readHeaderValue(header, offset, mareographCount, error)
        || !readHeaderValue(header, offset, snapshotCount, error)
        || !readHeaderValue(header, offset, reserved, error)
        || !readHeaderValue(header, offset, maximumBytes, error)
        || !readHeaderValue(header, offset, mareographBytes, error)
        || !readHeaderValue(header, offset, snapshotBytes, error)
        || offset != header.size()) {
        if (error.empty())
            error = "Файл не является результатом .dswend поддерживаемой версии.";
        return false;
    }
    if (formatVersion != currentFormatVersion || endian != littleEndianMarker
        || reserved != reservedValue || mareographCount > maximumStoredMareographCount
        || snapshotCount > maximumStoredSnapshotCount) {
        error = "Версия или размеры файла результата не поддерживаются.";
        return false;
    }
    MaximumHeightData loaded;
    loaded.mesh = {static_cast<int>(subdivision), cellCount, topology, fingerprint};
    if (!meshIdentityValid(loaded.mesh, error))
        return false;
    if (expectedMesh
        && (loaded.mesh.subdivision != expectedMesh->subdivision
            || loaded.mesh.cellCount != expectedMesh->cellCount
            || loaded.mesh.topologyVersion != expectedMesh->topologyVersion
            || loaded.mesh.bathymetryFingerprint != expectedMesh->bathymetryFingerprint)) {
        error = "Файл результата создан для другой сетки или батиметрии.";
        return false;
    }
    if (cellCount > std::numeric_limits<std::uint64_t>::max() / 4U
        || maximumBytes != cellCount * 4U) {
        error = "Размер карты максимумов не соответствует сетке.";
        return false;
    }
    std::uint64_t payloadBytes = maximumBytes;
    if (!checkedAdd(payloadBytes, mareographBytes)
        || !checkedAdd(payloadBytes, snapshotBytes)
        || payloadBytes > std::numeric_limits<std::uint64_t>::max() - headerSize) {
        error = "Размер секций файла результата некорректен.";
        return false;
    }
    std::error_code fileError;
    const std::uintmax_t actualSize = std::filesystem::file_size(path, fileError);
    if (fileError || actualSize != headerSize + payloadBytes) {
        error = "Размер файла результата не совпадает с заголовком.";
        return false;
    }
    loaded.simulationTimeSeconds = doubleFromBits(simulationBits);
    loaded.snapshotIntervalSeconds = interval;
    const float storedMaximum = floatFromBits(maximumBits);
    std::uint64_t initialHash = fnvOffset;
    updateChecksum(initialHash, header.data(), header.size());
    PayloadReader reader(input, initialHash);

    loaded.maximumAbsoluteHeightMeters.resize(static_cast<std::size_t>(cellCount));
    std::vector<unsigned char> block(valuesPerBlock * 4U);
    float actualMaximum = 0.0f;
    for (std::size_t valueOffset = 0;
         valueOffset < loaded.maximumAbsoluteHeightMeters.size();
         valueOffset += valuesPerBlock) {
        const std::size_t count = std::min(valuesPerBlock,
            loaded.maximumAbsoluteHeightMeters.size() - valueOffset);
        const std::size_t byteCount = count * 4U;
        if (!reader.bytes(block.data(), byteCount)) {
            error = "Файл закончился внутри карты максимальных высот.";
            return false;
        }
        std::size_t blockOffset = 0;
        for (std::size_t index = 0; index < count; ++index) {
            std::uint32_t bits = 0;
            readValue(block, blockOffset, bits);
            const float value = floatFromBits(bits);
            loaded.maximumAbsoluteHeightMeters[valueOffset + index] = value;
            actualMaximum = std::max(actualMaximum, value);
        }
        if (progress)
            progress(0.65f * static_cast<float>(valueOffset + count)
                                  / static_cast<float>(std::max<std::size_t>(1, loaded.maximumAbsoluteHeightMeters.size())));
    }

    loaded.mareographs.reserve(mareographCount);
    std::uint64_t readMareographBytes = 0;
    for (std::uint32_t seriesIndex = 0; seriesIndex < mareographCount; ++seriesIndex) {
        std::uint32_t nameSize = 0, recordReserved = 0;
        std::uint64_t sampleCount = 0, latitudeBits = 0, longitudeBits = 0;
        if (!reader.integer(nameSize) || !reader.integer(recordReserved)
            || !reader.integer(sampleCount) || !reader.integer(latitudeBits)
            || !reader.integer(longitudeBits) || recordReserved != reservedValue
            || nameSize > maximumStoredNameBytes
            || sampleCount > std::numeric_limits<std::size_t>::max()) {
            error = "Запись мареографа повреждена.";
            return false;
        }
        std::uint64_t recordBytes = 32U, samplesBytes = 0;
        if (!checkedProduct(sampleCount, 12U, samplesBytes)
            || !checkedAdd(recordBytes, nameSize)
            || !checkedAdd(recordBytes, samplesBytes)
            || !checkedAdd(readMareographBytes, recordBytes)
            || readMareographBytes > mareographBytes) {
            error = "Размер записи мареографа некорректен.";
            return false;
        }
        MaximumHeightData::MareographSeries series;
        series.name.resize(nameSize);
        if (!reader.bytes(reinterpret_cast<unsigned char *>(series.name.data()), nameSize)) {
            error = "Имя мареографа повреждено.";
            return false;
        }
        series.latitudeDegrees = doubleFromBits(latitudeBits);
        series.longitudeDegrees = doubleFromBits(longitudeBits);
        series.timeSeconds.resize(static_cast<std::size_t>(sampleCount));
        series.heightMeters.resize(static_cast<std::size_t>(sampleCount));
        for (std::size_t sample = 0; sample < sampleCount; ++sample) {
            std::uint64_t timeBits = 0;
            std::uint32_t heightBits = 0;
            if (!reader.integer(timeBits) || !reader.integer(heightBits)) {
                error = "Показания мареографа повреждены.";
                return false;
            }
            series.timeSeconds[sample] = doubleFromBits(timeBits);
            series.heightMeters[sample] = floatFromBits(heightBits);
        }
        loaded.mareographs.push_back(std::move(series));
    }
    if (readMareographBytes != mareographBytes) {
        error = "Размер секции мареографов не совпадает с заголовком.";
        return false;
    }

    loaded.snapshots.reserve(snapshotCount);
    std::uint64_t readSnapshotBytes = 0;
    for (std::uint32_t snapshotIndex = 0; snapshotIndex < snapshotCount; ++snapshotIndex) {
        std::uint64_t timeBits = 0, entryCount = 0;
        std::uint32_t snapshotMaximumBits = 0, cellLevelShift = 0;
        if (!reader.integer(timeBits) || !reader.integer(snapshotMaximumBits)
            || !reader.integer(cellLevelShift) || !reader.integer(entryCount)
            || entryCount > std::numeric_limits<std::size_t>::max()) {
            error = "Заголовок снимка волны повреждён.";
            return false;
        }
        std::uint64_t recordBytes = 24U, entriesBytes = 0;
        if (!checkedProduct(entryCount, 8U, entriesBytes)
            || !checkedAdd(recordBytes, entriesBytes)
            || !checkedAdd(readSnapshotBytes, recordBytes)
            || readSnapshotBytes > snapshotBytes) {
            error = "Размер снимка волны некорректен.";
            return false;
        }
        MaximumHeightData::WaveSnapshot snapshot;
        snapshot.simulationTimeSeconds = doubleFromBits(timeBits);
        snapshot.maximumAbsoluteHeightMeters = floatFromBits(snapshotMaximumBits);
        snapshot.cellLevelShift = cellLevelShift;
        snapshot.cellIndices.resize(static_cast<std::size_t>(entryCount));
        snapshot.heightMeters.resize(static_cast<std::size_t>(entryCount));
        float actualSnapshotMaximum = 0.0f;
        for (std::size_t entry = 0; entry < entryCount; ++entry) {
            std::uint32_t heightBits = 0;
            if (!reader.integer(snapshot.cellIndices[entry])
                || !reader.integer(heightBits)) {
                error = "Ячейки снимка волны повреждены.";
                return false;
            }
            snapshot.heightMeters[entry] = floatFromBits(heightBits);
            actualSnapshotMaximum = std::max(
                actualSnapshotMaximum, std::abs(snapshot.heightMeters[entry]));
        }
        if (actualSnapshotMaximum != snapshot.maximumAbsoluteHeightMeters) {
            error = "Максимальная высота снимка не совпадает с его данными.";
            return false;
        }
        loaded.snapshots.push_back(std::move(snapshot));
    }
    if (readSnapshotBytes != snapshotBytes || reader.hash() != expectedChecksum) {
        error = readSnapshotBytes != snapshotBytes
            ? "Размер секции снимков не совпадает с заголовком."
            : "Контрольная сумма файла результата не совпадает с данными.";
        return false;
    }

    float checkedMaximum = 0.0f;
    std::uint64_t checkedMareographBytes = 0, checkedSnapshotBytes = 0;
    if (!validateData(loaded, checkedMaximum, checkedMareographBytes,
                      checkedSnapshotBytes, error))
        return false;
    if (storedMaximum != actualMaximum || checkedMaximum != actualMaximum
        || checkedMareographBytes != mareographBytes
        || checkedSnapshotBytes != snapshotBytes) {
        error = "Метаданные результата не совпадают с его содержимым.";
        return false;
    }
    loaded.maximumHeightMeters = actualMaximum;
    result = std::move(loaded);
    if (progress)
        progress(1.0f);
    return true;
}

bool load(const std::filesystem::path &path,
          MaximumHeightData &result,
          std::string &error,
          const ProgressCallback &progress)
{
    try {
        return loadImpl(path, nullptr, result, error, progress);
    } catch (const std::bad_alloc &) {
        result = {};
        error = "Недостаточно памяти для загрузки результата.";
    } catch (const std::exception &exception) {
        result = {};
        error = exception.what();
    } catch (...) {
        result = {};
        error = "Не удалось загрузить результат.";
    }
    return false;
}

bool loadForMesh(const std::filesystem::path &path,
                 const MeshIdentity &expectedMesh,
                 MaximumHeightData &result,
                 std::string &error,
                 const ProgressCallback &progress)
{
    try {
        result = {};
        if (!meshIdentityValid(expectedMesh, error))
            return false;
        return loadImpl(path, &expectedMesh, result, error, progress);
    } catch (const std::bad_alloc &) {
        result = {};
        error = "Недостаточно памяти для загрузки результата.";
    } catch (const std::exception &exception) {
        result = {};
        error = exception.what();
    } catch (...) {
        result = {};
        error = "Не удалось загрузить результат.";
    }
    return false;
}

}
