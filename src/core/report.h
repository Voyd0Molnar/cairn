#pragma once

#include "scanner.h"

#include <QByteArray>
#include <QString>

namespace slc {

QString textReport(const ScanResult &r);
QByteArray jsonReport(const ScanResult &r);

} // namespace slc
