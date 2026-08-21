#pragma once

#include "protocol_common.h"

#include <cstdint>

namespace tp_pmt {

// The caller must randomly permute P_N's element-payload records together.
MPTPPSIAggResult MP_TP_PSI_AGG(
    const std::vector<std::vector<Element>>& sets,
    const std::vector<std::uint64_t>& payloads,
    const MPTPPSIAggOptions& opts
);

}  // namespace tp_pmt
