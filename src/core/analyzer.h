#pragma once

#include "model.h"

#include <vector>

namespace plc {

LoadProbeResult ClassifyLoadProbe(const std::vector<LoadSample>& samples, double base_mhz);

void AnalyzeSystem(DiagnosticReport& report);

} // namespace plc
