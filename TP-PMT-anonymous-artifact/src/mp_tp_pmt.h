#pragma once

#include "protocol_common.h"

namespace tp_pmt {

MPTPMTResult MP_TP_PMT(
    const std::vector<std::vector<Element>>& sets,
    const MPTPMTOptions& opts
);

}  // namespace tp_pmt
