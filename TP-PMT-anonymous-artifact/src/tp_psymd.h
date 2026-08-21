#pragma once

#include "protocol_common.h"

namespace tp_pmt {

TPPSymDResult TP_PSymD(
    const std::vector<Element>& x1,
    const std::vector<Element>& x2,
    const TPPSymDOptions& opts
);

}  // namespace tp_pmt
