#include "protocol_common.h"

#include <limits>
#include <stdexcept>

namespace tp_pmt {

void append_stage(TPMTResult& result, const std::string& name, double seconds, std::uint64_t bytes) {
    result.stages.push_back(StageStat{name, seconds, bytes});
    result.total_bytes += bytes;
}

void append_stage(TPPSDResult& result, const std::string& name, double seconds, std::uint64_t bytes) {
    result.stages.push_back(StageStat{name, seconds, bytes});
    result.total_bytes += bytes;
}

void append_stage(TPPSymDResult& result, const std::string& name, double seconds, std::uint64_t bytes) {
    result.stages.push_back(StageStat{name, seconds, bytes});
    result.total_bytes += bytes;
}

void append_stage(MPTPMTResult& result, const std::string& name, double seconds, std::uint64_t bytes) {
    result.stages.push_back(StageStat{name, seconds, bytes});
    result.total_bytes += bytes;
}

void append_stage(MPTPMT2Result& result, const std::string& name, double seconds, std::uint64_t bytes) {
    result.stages.push_back(StageStat{name, seconds, bytes});
    result.total_bytes += bytes;
}

void append_stage(MPTPPSIAggResult& result, const std::string& name, double seconds, std::uint64_t bytes) {
    result.stages.push_back(StageStat{name, seconds, bytes});
    result.total_bytes += bytes;
}

std::uint32_t checked_u32(std::size_t value, const std::string& name) {
    if (value > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        throw std::invalid_argument(name + " exceeds uint32_t range required by MPSU mqssPMT");
    }
    return static_cast<std::uint32_t>(value);
}

void ensure_sigma_capacity(std::size_t n, std::size_t intersection_size, std::size_t sigma) {
    if (sigma == 0 || sigma > 128) {
        throw std::invalid_argument("this benchmark supports 1 <= sigma <= 128");
    }
    if (n > std::numeric_limits<std::size_t>::max() / 2) {
        throw std::invalid_argument("set size is too large for this benchmark");
    }

    using Wide = unsigned __int128;
    const Wide distinct_values = static_cast<Wide>(2) * static_cast<Wide>(n)
                               - static_cast<Wide>(intersection_size);
    if (sigma < 128) {
        const Wide capacity = static_cast<Wide>(1) << sigma;
        if (distinct_values > capacity) {
            throw std::invalid_argument("sigma is too small for distinct test elements");
        }
    }
}

double bytes_to_mb(std::uint64_t bytes) {
    return static_cast<double>(bytes) / 1024.0 / 1024.0;
}

}  // namespace tp_pmt
