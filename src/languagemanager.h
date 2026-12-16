#pragma once

#include <QObject>
#include <QSettings>
#include <QString>
#include <QTranslator>

class QQmlEngine;

class LanguageManager final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString language READ language NOTIFY languageChanged)

public:
    explicit LanguageManager(QQmlEngine *engine, QObject *parent = nullptr);
    ~LanguageManager() override;

    QString language() const { return language_; }

    Q_INVOKABLE bool setLanguage(const QString &language);

signals:
    void languageChanged();

private:
    bool applyLanguage(const QString &language, bool saveSetting);
    QSettings settings() const;
    static QString normalizedLanguage(const QString &language);

    QQmlEngine *engine_ = nullptr;
    QTranslator englishTranslator_;
    QSettings::Format settingsFormat_ = QSettings::NativeFormat;
    QString language_ = QStringLiteral("ru");
};
