#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QDebug>
#include <QPainterPath>
#include <QRegion>
#include <QSettings>
#include <QTimer>

#include "icosphereitem.h"
#include "languagemanager.h"

namespace {

void updateWindowMask(QQuickWindow *window)
{
    if (!window || window->width() <= 0 || window->height() <= 0)
        return;

    if (window->visibility() == QWindow::Maximized
        || window->visibility() == QWindow::FullScreen) {
        window->setMask(QRegion());
        return;
    }

    constexpr qreal cornerRadius = 14.0;
    QPainterPath roundedWindow;
    roundedWindow.addRoundedRect(QRectF(0.0,
                                        0.0,
                                        window->width(),
                                        window->height()),
                                 cornerRadius,
                                 cornerRadius);
    window->setMask(QRegion(roundedWindow.toFillPolygon().toPolygon()));
}

}

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    app.setApplicationVersion(QStringLiteral(QT_STRINGIFY(DSW_VERSION)));
    app.setWindowIcon(QIcon(QStringLiteral(
        ":/deep_sea_waves/assets/deep_sea_waves_icon.png")));

    const QString isolatedSettingsPath = qEnvironmentVariable("DSW_SETTINGS_PATH");
    if (!isolatedSettingsPath.isEmpty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,
                           QSettings::UserScope,
                           isolatedSettingsPath);
        QSettings::setPath(QSettings::IniFormat,
                           QSettings::SystemScope,
                           isolatedSettingsPath);
    }

    QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    qmlRegisterType<IcosphereItem>("DeepSea", 1, 0, "IcosphereView");

    QQmlApplicationEngine engine;
    LanguageManager languageManager(&engine);
    engine.rootContext()->setContextProperty(QStringLiteral("languageManager"),
                                             &languageManager);
    const QUrl url(QStringLiteral("qrc:/deep_sea_waves/qml/main.qml"));
    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreated,
        &app,
        [url](QObject *obj, const QUrl &objUrl) {
            if (!obj && url == objUrl)
                QCoreApplication::exit(-1);
            auto *window = qobject_cast<QQuickWindow *>(obj);
            if (!window)
                return;
            const auto refreshWindowMask = [window]() { updateWindowMask(window); };
            QObject::connect(window,
                             &QQuickWindow::widthChanged,
                             window,
                             refreshWindowMask);
            QObject::connect(window,
                             &QQuickWindow::heightChanged,
                             window,
                             refreshWindowMask);
            QObject::connect(window,
                             &QQuickWindow::visibilityChanged,
                             window,
                             refreshWindowMask);
            QTimer::singleShot(0, window, refreshWindowMask);
            QObject::connect(window,
                             &QQuickWindow::sceneGraphInitialized,
                             window,
                             [window]() {
                                 const auto api = window->rendererInterface()->graphicsApi();
                                 qInfo().noquote()
                                     << "Deep Sea Waves graphics backend:"
                                     << (api == QSGRendererInterface::Vulkan
                                             ? "Vulkan (Qt QRhi)"
                                             : "unexpected non-Vulkan backend");
                             },
                             Qt::DirectConnection);
            QTimer::singleShot(1000, window, [window]() {
                const auto api = window->rendererInterface()->graphicsApi();
                qInfo().noquote()
                    << "Deep Sea Waves active graphics backend:"
                    << (api == QSGRendererInterface::Vulkan
                            ? "Vulkan (Qt QRhi)"
                            : "unexpected non-Vulkan backend");
            });
        },
        Qt::QueuedConnection);
    engine.load(url);

    bool autoCloseConfigured = false;
    const int autoCloseMilliseconds = qEnvironmentVariableIntValue(
        "DSW_AUTOCLOSE_MS", &autoCloseConfigured);
    if (autoCloseConfigured && autoCloseMilliseconds > 0)
        QTimer::singleShot(autoCloseMilliseconds, &app, &QCoreApplication::quit);

    return app.exec();
}
