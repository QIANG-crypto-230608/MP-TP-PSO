#pragma once

#include "protocol_common.h"

namespace tp_pmt {

struct MqSsPmtResult {
    PackedBits sender_share;
    PackedBits receiver_share;
    std::size_t bit_count = 0;
    std::vector<StageStat> stages;
    std::uint64_t total_bytes = 0;
};

MqSsPmtResult MQ_SS_PMT(
    const std::vector<Element>& sender_set,
    const std::vector<Element>& receiver_set,
    const TPMTOptions& opts
);

TPMTResult TP_PMT(
    const std::vector<Element>& x1,
    const std::vector<Element>& x2,
    const TPMTOptions& opts
);

}  // namespace tp_pmt
