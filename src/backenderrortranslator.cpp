#include "backenderrortranslator.h"

#include <QLocale>

#include <array>

namespace localization {
namespace {

struct ErrorTranslation
{
    const char *russian;
    const char *english;
};

const std::array exactTranslations = {
    ErrorTranslation{"В заголовке старого файла блоков указаны неверные размеры.",
                     "The legacy source block file header contains invalid sizes."},
    ErrorTranslation{"В заголовке файла блоков указаны неверные размеры.",
                     "The source block file header contains invalid sizes."},
    ErrorTranslation{"В интервале движения указано неизвестное направление.",
                     "The motion interval contains an unknown direction."},
    ErrorTranslation{"В одном файле слишком много блоков.",
                     "The file contains too many source blocks."},
    ErrorTranslation{"В файле блоков обнаружены неверные координаты.",
                     "The source block file contains invalid coordinates."},
    ErrorTranslation{"В файле блоков указан неверный список интервалов.",
                     "The source block file contains an invalid interval list."},
    ErrorTranslation{"Версия файла блоков не поддерживается.",
                     "This source block file version is not supported."},
    ErrorTranslation{"Высота движения должна быть больше нуля и не превышать 1 000 000 м.",
                     "Displacement must be greater than zero and no more than 1,000,000 m."},
    ErrorTranslation{"Данные блоков слишком велики для одного файла.",
                     "The source block data is too large for one file."},
    ErrorTranslation{"Для блока не задано ни одного интервала движения.",
                     "The source block has no motion intervals."},
    ErrorTranslation{"Для одного блока задано слишком много интервалов движения.",
                     "The source block has too many motion intervals."},
    ErrorTranslation{"Заголовок файла блоков повреждён.",
                     "The source block file header is corrupted."},
    ErrorTranslation{"Записи в файле блоков повреждены.",
                     "The source block file records are corrupted."},
    ErrorTranslation{"Интервалы движения блока пересекаются или идут не по времени.",
                     "The source block motion intervals overlap or are out of order."},
    ErrorTranslation{"Контрольная сумма файла блоков не совпадает с данными.",
                     "The source block file checksum does not match its data."},
    ErrorTranslation{"Начало интервала движения находится после его конца.",
                     "The motion interval starts after it ends."},
    ErrorTranslation{"Не удалось открыть файл блоков.",
                     "Could not open the source block file."},
    ErrorTranslation{"Не удалось создать файл блоков.",
                     "Could not create the source block file."},
    ErrorTranslation{"Не указан путь к файлу блоков.",
                     "No source block file path was specified."},
    ErrorTranslation{"Ошибка при записи файла блоков.",
                     "An error occurred while writing the source block file."},
    ErrorTranslation{"После последней записи в файле блоков найдены лишние данные.",
                     "Extra data was found after the last source block record."},
    ErrorTranslation{"Размер файла блоков не совпадает с его заголовком.",
                     "The source block file size does not match its header."},

    ErrorTranslation{"В заголовке файла мареографов указаны неверные размеры.",
                     "The tide gauge file header contains invalid sizes."},
    ErrorTranslation{"В одном файле слишком много мареографов.",
                     "The file contains too many tide gauges."},
    ErrorTranslation{"В файле мареографов обнаружены неверные координаты.",
                     "The tide gauge file contains invalid coordinates."},
    ErrorTranslation{"Версия файла мареографов не поддерживается.",
                     "This tide gauge file version is not supported."},
    ErrorTranslation{"Данные мареографов слишком велики.",
                     "The tide gauge data is too large."},
    ErrorTranslation{"Заголовок файла мареографов повреждён.",
                     "The tide gauge file header is corrupted."},
    ErrorTranslation{"Записи в файле мареографов повреждены.",
                     "The tide gauge file records are corrupted."},
    ErrorTranslation{"Контрольная сумма файла мареографов не совпадает с данными.",
                     "The tide gauge file checksum does not match its data."},
    ErrorTranslation{"Название мареографа не может быть пустым.",
                     "The tide gauge name cannot be empty."},
    ErrorTranslation{"Название мареографа слишком длинное.",
                     "The tide gauge name is too long."},
    ErrorTranslation{"Не удалось открыть файл мареографов.",
                     "Could not open the tide gauge file."},
    ErrorTranslation{"Не удалось создать файл мареографов.",
                     "Could not create the tide gauge file."},
    ErrorTranslation{"Не указан путь к файлу мареографов.",
                     "No tide gauge file path was specified."},
    ErrorTranslation{"Ошибка при записи файла мареографов.",
                     "An error occurred while writing the tide gauge file."},
    ErrorTranslation{"После последней записи в файле мареографов найдены лишние данные.",
                     "Extra data was found after the last tide gauge record."},
    ErrorTranslation{"Размер файла мареографов не совпадает с его заголовком.",
                     "The tide gauge file size does not match its header."},

    ErrorTranslation{"В заголовке карты указаны неверные размеры",
                     "The terrain map header contains invalid sizes."},
    ErrorTranslation{"Версия файла карты не поддерживается",
                     "This terrain map file version is not supported."},
    ErrorTranslation{"Заголовок файла карты повреждён",
                     "The terrain map file header is corrupted."},
    ErrorTranslation{"Контрольная сумма карты не совпадает с её данными",
                     "The terrain map checksum does not match its data."},
    ErrorTranslation{"Не удалось завершить запись файла карты",
                     "Could not finish writing the terrain map file."},
    ErrorTranslation{"Не удалось открыть файл карты",
                     "Could not open the terrain map file."},
    ErrorTranslation{"Не удалось создать файл карты",
                     "Could not create the terrain map file."},
    ErrorTranslation{"Не указан путь к карте или карта не содержит данных",
                     "No terrain map path was specified, or the map contains no data."},
    ErrorTranslation{"Описание источника карты слишком длинное",
                     "The terrain map source description is too long."},
    ErrorTranslation{"Ошибка при записи высот в файл карты",
                     "An error occurred while writing elevations to the terrain map file."},
    ErrorTranslation{"Размер карты не соответствует иерархии икосферы",
                     "The terrain map size does not match the icosphere hierarchy."},
    ErrorTranslation{"Разница уровней карты слишком велика",
                     "The difference between terrain map levels is too large."},
    ErrorTranslation{"Указаны неверные размеры целевой карты",
                     "The target terrain map dimensions are invalid."},
    ErrorTranslation{"Файл карты закончился внутри описания источника",
                     "The terrain map file ended inside its source description."},
    ErrorTranslation{"Файл карты закончился раньше, чем были прочитаны все ячейки",
                     "The terrain map file ended before all cells were read."},
    ErrorTranslation{"Файл карты создан для более грубого уровня икосферы",
                     "The terrain map file was created for a coarser icosphere level."},
    ErrorTranslation{"Файл карты создан для другого уровня икосферы",
                     "The terrain map file was created for a different icosphere level."},

    ErrorTranslation{"Библиотека netcdf.dll не содержит необходимых функций.",
                     "The netcdf.dll library does not provide the required functions."},
    ErrorTranslation{"В NetCDF не найден двумерный слой высот elevation.",
                     "No two-dimensional elevation layer was found in the NetCDF file."},
    ErrorTranslation{"Выбранный NetCDF не покрывает всю планету.",
                     "The selected NetCDF file does not cover the entire planet."},
    ErrorTranslation{"Ожидался слой с порядком измерений latitude, longitude.",
                     "Expected a layer with latitude, longitude dimension order."},
    ErrorTranslation{"Слой высот NetCDF имеет слишком маленький размер.",
                     "The NetCDF elevation layer is too small."},

    ErrorTranslation{"В результате слишком много мареографов или снимков.",
                     "The result contains too many tide gauges or snapshots."},
    ErrorTranslation{"Версия или размеры файла результата не поддерживаются.",
                     "The simulation result file version or dimensions are not supported."},
    ErrorTranslation{"Временной ряд мареографа содержит некорректные значения.",
                     "The tide gauge time series contains invalid values."},
    ErrorTranslation{"Время расчёта должно быть конечным и неотрицательным.",
                     "The simulation time must be finite and non-negative."},
    ErrorTranslation{"Данные мареографа имеют неверный размер.",
                     "The tide gauge data has an invalid size."},
    ErrorTranslation{"Для снимков не задан интервал сохранения.",
                     "No save interval was specified for snapshots."},
    ErrorTranslation{"Заголовок снимка волны повреждён.",
                     "The wave snapshot header is corrupted."},
    ErrorTranslation{"Заголовок файла результата повреждён.",
                     "The simulation result file header is corrupted."},
    ErrorTranslation{"Запись мареографа повреждена.",
                     "A tide gauge record is corrupted."},
    ErrorTranslation{"Имя мареографа повреждено.",
                     "A tide gauge name is corrupted."},
    ErrorTranslation{"Карта максимумов слишком велика.",
                     "The maximum-height map is too large."},
    ErrorTranslation{"Карта максимумов содержит некорректную высоту.",
                     "The maximum-height map contains an invalid height."},
    ErrorTranslation{"Контрольная сумма файла результата не совпадает с данными.",
                     "The simulation result file checksum does not match its data."},
    ErrorTranslation{"Контрольная сумма файла результата повреждена.",
                     "The simulation result file checksum is corrupted."},
    ErrorTranslation{"Координаты мареографа некорректны.",
                     "The tide gauge coordinates are invalid."},
    ErrorTranslation{"Максимальная высота снимка не совпадает с его данными.",
                     "The snapshot maximum height does not match its data."},
    ErrorTranslation{"Метаданные результата не совпадают с его содержимым.",
                     "The simulation result metadata does not match its contents."},
    ErrorTranslation{"Не задан отпечаток батиметрии результата.",
                     "The simulation result has no bathymetry fingerprint."},
    ErrorTranslation{"Не задана версия топологии сетки результата.",
                     "The simulation result has no grid topology version."},
    ErrorTranslation{"Не удалось завершить запись файла результата.",
                     "Could not finish writing the simulation result file."},
    ErrorTranslation{"Не удалось загрузить результат.",
                     "Could not load the simulation result."},
    ErrorTranslation{"Не удалось открыть файл результата.",
                     "Could not open the simulation result file."},
    ErrorTranslation{"Не удалось проверить результат.",
                     "Could not validate the simulation result."},
    ErrorTranslation{"Не удалось создать файл результата.",
                     "Could not create the simulation result file."},
    ErrorTranslation{"Не удалось сохранить результат.",
                     "Could not save the simulation result."},
    ErrorTranslation{"Не удалось сформировать заголовок файла результата.",
                     "Could not create the simulation result file header."},
    ErrorTranslation{"Не указан путь к файлу результата.",
                     "No simulation result file path was specified."},
    ErrorTranslation{"Недостаточно памяти для загрузки результата.",
                     "There is not enough memory to load the simulation result."},
    ErrorTranslation{"Недостаточно памяти для проверки результата.",
                     "There is not enough memory to validate the simulation result."},
    ErrorTranslation{"Недостаточно памяти для сохранения результата.",
                     "There is not enough memory to save the simulation result."},
    ErrorTranslation{"Ошибка при записи карты максимальных высот.",
                     "An error occurred while writing the maximum-height map."},
    ErrorTranslation{"Ошибка при записи мареографов.",
                     "An error occurred while writing the tide gauges."},
    ErrorTranslation{"Ошибка при записи показаний мареографа.",
                     "An error occurred while writing tide gauge readings."},
    ErrorTranslation{"Ошибка при записи снимка волны.",
                     "An error occurred while writing a wave snapshot."},
    ErrorTranslation{"Ошибка при записи ячеек снимка волны.",
                     "An error occurred while writing wave snapshot cells."},
    ErrorTranslation{"Показания мареографа повреждены.",
                     "The tide gauge readings are corrupted."},
    ErrorTranslation{"Размер записи мареографа некорректен.",
                     "A tide gauge record has an invalid size."},
    ErrorTranslation{"Размер карты максимумов не соответствует сетке.",
                     "The maximum-height map size does not match the grid."},
    ErrorTranslation{"Размер секции мареографов не совпадает с заголовком.",
                     "The tide gauge section size does not match the header."},
    ErrorTranslation{"Размер секции снимков не совпадает с заголовком.",
                     "The snapshot section size does not match the header."},
    ErrorTranslation{"Размер секций файла результата некорректен.",
                     "The simulation result file section sizes are invalid."},
    ErrorTranslation{"Размер снимка волны некорректен.",
                     "A wave snapshot has an invalid size."},
    ErrorTranslation{"Размер файла результата не совпадает с заголовком.",
                     "The simulation result file size does not match the header."},
    ErrorTranslation{"Снимки волн имеют неверное время или размер.",
                     "The wave snapshots have an invalid time or size."},
    ErrorTranslation{"Снимки волн слишком велики.",
                     "The wave snapshots are too large."},
    ErrorTranslation{"Снимок волн содержит некорректную ячейку или высоту.",
                     "A wave snapshot contains an invalid cell or height."},
    ErrorTranslation{"Указаны неверные размеры сетки результата.",
                     "The simulation result grid dimensions are invalid."},
    ErrorTranslation{"Файл закончился внутри карты максимальных высот.",
                     "The file ended inside the maximum-height map."},
    ErrorTranslation{"Файл не является результатом .dswend поддерживаемой версии.",
                     "The file is not a supported .dswend simulation result."},
    ErrorTranslation{"Файл результата создан для другой сетки или батиметрии.",
                     "The simulation result file was created for a different grid or bathymetry."},
    ErrorTranslation{"Число высот не соответствует уровню полной икосферы.",
                     "The number of heights does not match the full icosphere level."},
    ErrorTranslation{"Ячейки снимка волны повреждены.",
                     "The wave snapshot cells are corrupted."},

    ErrorTranslation{"Не удалось подготовить файл результата.",
                     "Could not prepare the simulation result file."},
    ErrorTranslation{"Недостаточно памяти для завершения сохранения.",
                     "There is not enough memory to finish saving."},
    ErrorTranslation{"Не удалось завершить сохранение результата.",
                     "Could not finish saving the simulation result."},
    ErrorTranslation{"Недостаточно памяти для открытия результата.",
                     "There is not enough memory to open the simulation result."},
    ErrorTranslation{"Недостаточно памяти для завершения открытия.",
                     "There is not enough memory to finish opening the result."},
    ErrorTranslation{"Не удалось завершить открытие результата.",
                     "Could not finish opening the simulation result."},
    ErrorTranslation{"получены несовместимые данные",
                     "incompatible data was returned"},
    ErrorTranslation{"Не удалось выделить графические привязки поля волн.",
                     "Could not allocate wave-field graphics bindings."},
    ErrorTranslation{"Не удалось создать графические привязки поля волн.",
                     "Could not create wave-field graphics bindings."},
    ErrorTranslation{"Не удалось выделить графический конвейер поля волн.",
                     "Could not allocate the wave-field graphics pipeline."},
    ErrorTranslation{"Не удалось создать графический конвейер поля волн.",
                     "Could not create the wave-field graphics pipeline."},
};

const std::array prefixTranslations = {
    ErrorTranslation{"Не удалось заменить существующий файл блоков: ",
                     "Could not replace the existing source block file: "},
    ErrorTranslation{"Не удалось сохранить новый файл блоков: ",
                     "Could not save the new source block file: "},
    ErrorTranslation{"Не удалось сохранить файл блоков: ",
                     "Could not save the source block file: "},
    ErrorTranslation{"Не удалось заменить существующий файл мареографов: ",
                     "Could not replace the existing tide gauge file: "},
    ErrorTranslation{"Не удалось сохранить новый файл мареографов: ",
                     "Could not save the new tide gauge file: "},
    ErrorTranslation{"Не удалось сохранить файл мареографов: ",
                     "Could not save the tide gauge file: "},
    ErrorTranslation{"Не удалось заменить существующий файл карты: ",
                     "Could not replace the existing terrain map file: "},
    ErrorTranslation{"Не удалось сохранить новый файл карты: ",
                     "Could not save the new terrain map file: "},
    ErrorTranslation{"Не удалось сохранить файл карты: ",
                     "Could not save the terrain map file: "},
    ErrorTranslation{"Не найдена библиотека netcdf.dll. Она должна находиться рядом с программой.",
                     "The netcdf.dll library was not found. It must be located next to the application."},
    ErrorTranslation{"Не удалось прочитать строку NetCDF: ",
                     "Could not read a NetCDF row: "},
    ErrorTranslation{"Не удалось открыть NetCDF: ",
                     "Could not open the NetCDF file: "},
    ErrorTranslation{"Не удалось заменить существующий файл результата: ",
                     "Could not replace the existing simulation result file: "},
    ErrorTranslation{"Не удалось сохранить новый файл результата: ",
                     "Could not save the new simulation result file: "},
    ErrorTranslation{"Не удалось сохранить файл результата: ",
                     "Could not save the simulation result file: "},
    ErrorTranslation{"Не удалось создать каталог для результата: ",
                     "Could not create the simulation result directory: "},
};

bool containsCyrillic(const QString &text)
{
    for (const QChar character : text) {
        const ushort code = character.unicode();
        if (code >= 0x0400 && code <= 0x04ff)
            return true;
    }
    return false;
}

QString translateNetCdfError(const QString &source)
{
    const QString missingPrefix =
        QStringLiteral("В NetCDF отсутствует координатная переменная ");
    if (source.startsWith(missingPrefix) && source.endsWith(QLatin1Char('.'))) {
        return QStringLiteral("NetCDF is missing the %1 coordinate variable.")
            .arg(source.sliced(missingPrefix.size(),
                               source.size() - missingPrefix.size() - 1));
    }

    const QString rangePrefix = QStringLiteral("Координаты ");
    const QString rangeSuffix = QStringLiteral(" имеют неверный диапазон.");
    if (source.startsWith(rangePrefix) && source.endsWith(rangeSuffix)) {
        return QStringLiteral("The %1 coordinates have an invalid range.")
            .arg(source.sliced(rangePrefix.size(),
                               source.size() - rangePrefix.size()
                                   - rangeSuffix.size()));
    }

    const QString readPrefix =
        QStringLiteral("Не удалось прочитать координаты ");
    if (source.startsWith(readPrefix)) {
        const qsizetype separator = source.indexOf(QStringLiteral(": "),
                                                    readPrefix.size());
        if (separator >= 0) {
            return QStringLiteral("Could not read the %1 coordinates: %2")
                .arg(source.sliced(readPrefix.size(),
                                   separator - readPrefix.size()),
                     source.sliced(separator + 2));
        }
    }
    return {};
}

}

QString backendError(const std::string &utf8Error)
{
    return backendError(QString::fromUtf8(utf8Error));
}

QString backendError(const QString &error)
{
    if (error.isEmpty()
        || QLocale().language() != QLocale::English) {
        return error;
    }

    for (const ErrorTranslation &entry : exactTranslations) {
        if (error == QString::fromUtf8(entry.russian))
            return QString::fromUtf8(entry.english);
    }

    const QString netCdfTranslation = translateNetCdfError(error);
    if (!netCdfTranslation.isEmpty())
        return netCdfTranslation;

    for (const ErrorTranslation &entry : prefixTranslations) {
        const QString prefix = QString::fromUtf8(entry.russian);
        if (error.startsWith(prefix)) {
            return QString::fromUtf8(entry.english)
                   + error.sliced(prefix.size());
        }
    }

    return containsCyrillic(error)
               ? QStringLiteral("An internal error occurred.")
               : error;
}

}
