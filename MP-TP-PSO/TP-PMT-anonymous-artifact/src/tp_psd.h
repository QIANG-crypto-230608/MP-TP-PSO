#pragma once

#include "protocol_common.h"

namespace tp_pmt {

TPPSDResult TP_PSD(
    const std::vector<Element>& x1,
    const std::vector<Element>& x2,
    const TPPSDOptions& opts
);

}  // namespace tp_pmt
