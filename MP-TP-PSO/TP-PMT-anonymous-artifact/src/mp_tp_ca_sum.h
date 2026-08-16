#pragma once

#include "protocol_common.h"

#include <cstdint>

namespace tp_pmt {

MPTPCASumResult MP_TP_CA_SUM(
    const std::vector<std::vector<Element>>& sets,
    const std::vector<std::uint64_t>& payloads,
    const MPTPCASumOptions& opts
);

}  // namespace tp_pmt
