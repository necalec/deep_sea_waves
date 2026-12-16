#include "sensorfile.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>
#include <type_traits>
#include <vector>

namespace sensors {
namespace {

constexpr std::array<char, 8> fileMagic = {'D', 'S', 'W', 'S', 'N', 'S', '1', '\0'};
constexpr std::uint32_t formatVersion = 1;
constexpr std::uint32_t littleEndianMarker = 0x01020304U;
constexpr std::size_t maximumNameLength = 4096;
constexpr std::uint64_t maximumMareographCount = 1'000'000;
constexpr std::uint64_t maximumPayloadSize = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t fnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t fnvPrime = 1099511628211ULL;

template<typename Value>
void appendValue(std::vector<unsigned char> &bytes, Value value)
{
    static_assert(std::is_integral_v<Value>);
    using Unsigned = std::make_unsigned_t<Value>;
    const Unsigned bits = static_cast<Unsigned>(value);
    for (std::size_t index = 0; index < sizeof(Value); ++index)
        bytes.push_back(static_cast<unsigned char>((bits >> (index * 8U)) & 0xffU));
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
    for (std::size_t index = 0; index < sizeof(Value); ++index)
        bits |= static_cast<Unsigned>(bytes[offset + index]) << (index * 8U);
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

bool isValid(const Mareograph &mareograph, std::string &error)
{
    if (mareograph.name.empty()) {
        error = "Название мареографа не может быть пустым.";
        return false;
    }
    if (mareograph.name.size() > maximumNameLength) {
        error = "Название мареографа слишком длинное.";
        return false;
    }
    if (!std::isfinite(mareograph.latitudeDegrees)
        || mareograph.latitudeDegrees < -90.0
        || mareograph.latitudeDegrees > 90.0
        || !std::isfinite(mareograph.longitudeDegrees)
        || mareograph.longitudeDegrees < -180.0
        || mareograph.longitudeDegrees > 180.0) {
        error = "В файле мареографов обнаружены неверные координаты.";
        return false;
    }
    return true;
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
            error = "Не удалось заменить существующий файл мареографов: "
                    + fileError.message();
            return false;
        }
        std::filesystem::rename(temporary, target, fileError);
        if (fileError) {
            std::error_code restoreError;
            std::filesystem::rename(backup, target, restoreError);
            error = "Не удалось сохранить новый файл мареографов: "
                    + fileError.message();
            return false;
        }
        std::filesystem::remove(backup, fileError);
        return true;
    }

    fileError.clear();
    std::filesystem::rename(temporary, target, fileError);
    if (fileError) {
        error = "Не удалось сохранить файл мареографов: " + fileError.message();
        return false;
    }
    return true;
}

}

bool save(const std::filesystem::path &path,
          const std::vector<Mareograph> &mareographs,
          std::string &error)
{
    error.clear();
    if (path.empty()) {
        error = "Не указан путь к файлу мареографов.";
        return false;
    }
    if (mareographs.size() > maximumMareographCount) {
        error = "В одном файле слишком много мареографов.";
        return false;
    }

    std::vector<unsigned char> payload;
    std::size_t payloadSize = 0;
    for (const Mareograph &mareograph : mareographs) {
        if (!isValid(mareograph, error))
            return false;
        if (payloadSize > maximumPayloadSize - 20U - mareograph.name.size()) {
            error = "Данные мареографов слишком велики.";
            return false;
        }
        payloadSize += 20U + mareograph.name.size();
    }
    payload.reserve(payloadSize);
    for (const Mareograph &mareograph : mareographs) {
        appendDouble(payload, mareograph.latitudeDegrees);
        appendDouble(payload, mareograph.longitudeDegrees);
        appendValue(payload, static_cast<std::uint32_t>(mareograph.name.size()));
        payload.insert(payload.end(), mareograph.name.begin(), mareograph.name.end());
    }

    std::filesystem::path temporary = path;
    temporary += ".tmp";
    std::error_code fileError;
    if (!path.parent_path().empty())
        std::filesystem::create_directories(path.parent_path(), fileError);
    std::filesystem::remove(temporary, fileError);

    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) {
        error = "Не удалось создать файл мареографов.";
        return false;
    }
    output.write(fileMagic.data(), static_cast<std::streamsize>(fileMagic.size()));
    writeValue(output, formatVersion);
    writeValue(output, littleEndianMarker);
    writeValue(output, static_cast<std::uint64_t>(mareographs.size()));
    writeValue(output, static_cast<std::uint64_t>(payload.size()));
    writeValue(output, checksum(payload));
    output.write(reinterpret_cast<const char *>(payload.data()),
                 static_cast<std::streamsize>(payload.size()));
    output.flush();
    output.close();
    if (!output) {
        error = "Ошибка при записи файла мареографов.";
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
          std::vector<Mareograph> &mareographs,
          std::string &error)
{
    error.clear();
    mareographs.clear();
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "Не удалось открыть файл мареографов.";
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
        error = "Заголовок файла мареографов повреждён.";
        return false;
    }
    if (version != formatVersion || endianMarker != littleEndianMarker) {
        error = "Версия файла мареографов не поддерживается.";
        return false;
    }
    if (count > maximumMareographCount || payloadSize > maximumPayloadSize
        || payloadSize > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "В заголовке файла мареографов указаны неверные размеры.";
        return false;
    }

    std::vector<unsigned char> payload(static_cast<std::size_t>(payloadSize));
    input.read(reinterpret_cast<char *>(payload.data()),
               static_cast<std::streamsize>(payload.size()));
    if (!input || input.peek() != std::char_traits<char>::eof()) {
        error = "Размер файла мареографов не совпадает с его заголовком.";
        return false;
    }
    if (checksum(payload) != expectedChecksum) {
        error = "Контрольная сумма файла мареографов не совпадает с данными.";
        return false;
    }

    std::vector<Mareograph> loaded;
    loaded.reserve(static_cast<std::size_t>(count));
    std::size_t offset = 0;
    for (std::uint64_t index = 0; index < count; ++index) {
        Mareograph mareograph;
        std::uint32_t nameLength = 0;
        if (!readDouble(payload, offset, mareograph.latitudeDegrees)
            || !readDouble(payload, offset, mareograph.longitudeDegrees)
            || !readPayloadValue(payload, offset, nameLength)
            || nameLength == 0 || nameLength > maximumNameLength
            || offset > payload.size() || payload.size() - offset < nameLength) {
            error = "Записи в файле мареографов повреждены.";
            return false;
        }
        mareograph.name.assign(
            reinterpret_cast<const char *>(payload.data() + offset), nameLength);
        offset += nameLength;
        if (!isValid(mareograph, error))
            return false;
        loaded.push_back(std::move(mareograph));
    }
    if (offset != payload.size()) {
        error = "После последней записи в файле мареографов найдены лишние данные.";
        return false;
    }
    mareographs = std::move(loaded);
    return true;
}

}
