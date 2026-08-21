#pragma once

#include "protocol_common.h"

namespace tp_pmt {

MPTPMT2Result MP_TP_PMT_2(
    const std::vector<std::vector<Element>>& sets,
    const MPTPMT2Options& opts
);

}  // namespace tp_pmt
