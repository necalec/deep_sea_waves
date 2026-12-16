#pragma once

#include <QString>

#include <string>

namespace localization {

QString backendError(const std::string &utf8Error);
QString backendError(const QString &error);

}
