#pragma once

#include <cryptoTools/Common/Defines.h>
#include <cryptoTools/Common/block.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace tp_pmt {

using Byte = unsigned char;
using Element = oc::block;
using PackedBits = std::vector<Byte>;

constexpr std::uint16_t kDefaultMqssPmtPort = 22121;
constexpr std::uint16_t kDefaultOtPort = 22122;
constexpr std::uint16_t kDefaultShufflePort = 22123;
constexpr std::uint16_t kDefaultQShareBasePort = 22124;
constexpr std::uint16_t kDefaultMpBasePort = 23000;
constexpr std::uint16_t kDefaultMp2BasePort = 25000;

struct StageStat {
    std::string name;
    double seconds = 0.0;
    std::uint64_t bytes = 0;
};

struct TPMTOptions {
    std::size_t threads = std::max(1u, std::thread::hardware_concurrency());
    bool loopback_tcp = true;
    std::uint16_t mqss_pmt_port = kDefaultMqssPmtPort;
    std::string p1_triple_path;
    std::string p2_triple_path;
};

struct TPMTResult {
    std::vector<std::uint8_t> membership;
    std::vector<StageStat> stages;
    double total_seconds = 0.0;
    std::uint64_t total_bytes = 0;
    std::size_t matches = 0;
};

struct TPPSDOptions {
    TPMTOptions tp_pmt;
    std::uint16_t ot_port = kDefaultOtPort;
};

struct TPPSDResult {
    std::vector<Element> output;
    std::vector<StageStat> stages;
    double total_seconds = 0.0;
    std::uint64_t total_bytes = 0;
    std::size_t pmt_matches = 0;
};

struct TPPSymDOptions {
    TPMTOptions mqss_pmt;
    std::string reverse_sender_triple_path;
    std::string reverse_receiver_triple_path;
    std::uint16_t ot_port = kDefaultOtPort;
    std::uint16_t shuffle_port = kDefaultShufflePort;
    std::uint16_t q_share_base_port = kDefaultQShareBasePort;
};

struct TPPSymDResult {
    std::vector<Element> output;
    std::vector<StageStat> stages;
    double total_seconds = 0.0;
    std::uint64_t total_bytes = 0;
};

struct MPTPMTOptions {
    std::size_t party_count = 3;
    std::size_t threads = std::max(1u, std::thread::hardware_concurrency());
    std::size_t max_parallel_pairs = 0;
    bool reduced_rounds = false;
    std::uint16_t base_port = kDefaultMpBasePort;
    TPMTOptions tp_pmt;
};

struct MPTPMTResult {
    std::vector<std::uint8_t> membership;
    std::vector<StageStat> stages;
    double total_seconds = 0.0;
    std::uint64_t total_bytes = 0;
    std::size_t matches = 0;
};

struct MPTPMT2Options {
    std::size_t party_count = 3;
    std::size_t threads = std::max(1u, std::thread::hardware_concurrency());
    std::size_t max_parallel_pairs = 0;
    bool use_ole = true;
    bool reduced_rounds = false;
    std::uint16_t base_port = kDefaultMp2BasePort;
};

struct MPTPMT2Result {
    std::vector<std::uint8_t> membership;
    std::vector<StageStat> stages;
    double total_seconds = 0.0;
    std::uint64_t total_bytes = 0;
    std::size_t matches = 0;
};

struct MPTPPSIAggOptions {
    std::string pmt_protocol = "mp2";
    TPMTOptions tp_pmt;
    MPTPMTOptions mp_tp_pmt;
    MPTPMT2Options mp_tp_pmt_2;
    std::uint16_t ot_port = kDefaultOtPort;
};

struct MPTPPSIAggResult {
    std::vector<Element> intersection;
    std::size_t intersection_count = 0;
    std::uint64_t aggregate = 0;
    std::vector<StageStat> stages;
    double total_seconds = 0.0;
    std::uint64_t total_bytes = 0;
};

struct TestConfig {
    std::size_t party_count = 3;
    std::size_t set_size = 1ULL << 16;
    std::size_t intersection_size = 0;
    bool intersection_explicit = false;
    std::size_t threads = std::max(1u, std::thread::hardware_concurrency());
    std::size_t sigma = 128;
    bool loopback_tcp = true;
    std::uint16_t mqss_pmt_port = kDefaultMqssPmtPort;
    std::uint16_t ot_port = kDefaultOtPort;
    std::uint16_t shuffle_port = kDefaultShufflePort;
    std::uint16_t q_share_base_port = kDefaultQShareBasePort;
    std::uint16_t mp_base_port = kDefaultMpBasePort;
    std::size_t mp_parallel_pairs = 0;
    std::uint16_t mp2_base_port = kDefaultMp2BasePort;
    std::size_t mp2_parallel_pairs = 0;
    std::string protocol = "mp2";
    std::string test_name = "mp-psi-agg";
    bool zenodo_style = false;
    std::string p1_triple_path;
    std::string p2_triple_path;
    std::string reverse_p1_triple_path;
    std::string reverse_p2_triple_path;
};

class WallTimer {
public:
    WallTimer() : start_(std::chrono::steady_clock::now()) {}

    double elapsed() const {
        const auto end = std::chrono::steady_clock::now();
        return std::chrono::duration<double>(end - start_).count();
    }

private:
    std::chrono::steady_clock::time_point start_;
};

void append_stage(TPMTResult& result, const std::string& name, double seconds, std::uint64_t bytes);
void append_stage(TPPSDResult& result, const std::string& name, double seconds, std::uint64_t bytes);
void append_stage(TPPSymDResult& result, const std::string& name, double seconds, std::uint64_t bytes);
void append_stage(MPTPMTResult& result, const std::string& name, double seconds, std::uint64_t bytes);
void append_stage(MPTPMT2Result& result, const std::string& name, double seconds, std::uint64_t bytes);
void append_stage(MPTPPSIAggResult& result, const std::string& name, double seconds, std::uint64_t bytes);
std::uint32_t checked_u32(std::size_t value, const std::string& name);
void ensure_sigma_capacity(std::size_t n, std::size_t intersection_size, std::size_t sigma);
double bytes_to_mb(std::uint64_t bytes);

}  // namespace tp_pmt
