#include "languagemanager.h"

#include <QCoreApplication>
#include <QLocale>
#include <QQmlEngine>
#include <QSettings>

LanguageManager::LanguageManager(QQmlEngine *engine, QObject *parent)
    : QObject(parent)
    , engine_(engine)
    , settingsFormat_(QSettings::defaultFormat())
{
    QSettings applicationSettings = settings();
    const QString savedLanguage = applicationSettings.value(
        QStringLiteral("interfaceLanguage"), QStringLiteral("ru")).toString();
    applyLanguage(savedLanguage, false);
}

LanguageManager::~LanguageManager()
{
    QCoreApplication::removeTranslator(&englishTranslator_);
}

bool LanguageManager::setLanguage(const QString &language)
{
    return applyLanguage(language, true);
}

bool LanguageManager::applyLanguage(const QString &language,
                                    bool saveSetting)
{
    const QString normalized = normalizedLanguage(language);
    if (normalized == language_) {
        if (saveSetting) {
            QSettings applicationSettings = settings();
            applicationSettings.setValue(QStringLiteral("interfaceLanguage"),
                                         normalized);
        }
        return true;
    }

    QCoreApplication::removeTranslator(&englishTranslator_);
    if (normalized == QStringLiteral("en")) {
        if (!englishTranslator_.load(
                QStringLiteral(":/i18n/deep_sea_waves_en.qm"))) {
            return false;
        }
        QCoreApplication::installTranslator(&englishTranslator_);
        QLocale::setDefault(QLocale(QLocale::English,
                                    QLocale::UnitedStates));
    } else {
        QLocale::setDefault(QLocale(QLocale::Russian,
                                    QLocale::Russia));
    }

    language_ = normalized;
    if (saveSetting) {
        QSettings applicationSettings = settings();
        applicationSettings.setValue(QStringLiteral("interfaceLanguage"),
                                     language_);
    }
    emit languageChanged();
    if (engine_)
        engine_->retranslate();
    return true;
}

QSettings LanguageManager::settings() const
{
    return QSettings(settingsFormat_,
                     QSettings::UserScope,
                     QStringLiteral("DeepSeaWaves"),
                     QStringLiteral("DeepSeaWaves"));
}

QString LanguageManager::normalizedLanguage(const QString &language)
{
    return language.trimmed().startsWith(QStringLiteral("en"),
                                         Qt::CaseInsensitive)
               ? QStringLiteral("en")
               : QStringLiteral("ru");
}
