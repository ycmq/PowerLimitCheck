#pragma once

#include "model.h"

#include <string>

namespace plc {

std::string FormatTextReport(const DiagnosticReport& report);
std::string FormatJsonReport(const DiagnosticReport& report);

} // namespace plc
