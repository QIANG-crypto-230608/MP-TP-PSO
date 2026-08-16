#include "test_mp_tp_ca_sum.h"

#include "mp_tp_ca_sum.h"
#include "test_utils.h"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace tp_pmt {
namespace {

std::size_t default_intersection_size(std::size_t set_size) {
    return std::max<std::size_t>(1, set_size / 16);
}

std::vector<std::vector<Element>> generate_ca_sum_test_sets(
    std::size_t party_count,
    std::size_t set_size,
    std::size_t intersection_size,
    std::size_t sigma
) {
    if (party_count < 2) {
        throw std::invalid_argument("MP-TP-CA-SUM test requires at least 2 data-holding parties");
    }
    if (intersection_size > set_size) {
        throw std::invalid_argument("intersection size must be <= set size");
    }
    ensure_sigma_capacity(party_count * set_size, intersection_size, sigma);

    std::vector<std::vector<Element>> sets(party_count);
    for (auto& set : sets) {
        set.reserve(set_size);
        for (std::size_t i = 0; i < intersection_size; ++i) {
            set.push_back(element_from_index(i));
        }
    }

    std::size_t next_value = intersection_size;
    for (std::size_t party = 0; party < party_count; ++party) {
        while (sets[party].size() < set_size) {
            sets[party].push_back(element_from_index(next_value++));
        }

        std::mt19937_64 rng(0x434153554d000000ULL + static_cast<unsigned long long>(party));
        std::shuffle(sets[party].begin(), sets[party].end(), rng);
    }

    return sets;
}

std::vector<std::uint64_t> generate_payloads(std::size_t n) {
    std::vector<std::uint64_t> payloads(n);
    for (std::size_t i = 0; i < n; ++i) {
        payloads[i] = static_cast<std::uint64_t>(i + 1);
    }
    return payloads;
}

std::uint64_t expected_payload_sum(
    const std::vector<Element>& pn_set,
    const std::vector<std::uint64_t>& payloads,
    std::size_t intersection_size
) {
    std::unordered_set<Element, ElementHash> common;
    common.reserve(intersection_size * 2);
    for (std::size_t i = 0; i < intersection_size; ++i) {
        common.insert(element_from_index(i));
    }

    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < pn_set.size(); ++i) {
        if (common.find(pn_set[i]) != common.end()) {
            sum += payloads[i];
        }
    }
    return sum;
}

std::string canonical_protocol_name(const std::string& protocol) {
    if (protocol == "mp") {
        return "mp1";
    }
    return protocol;
}

void print_ca_sum_result(
    const TestConfig& cfg,
    const MPTPCASumResult& result,
    std::uint64_t expected_sum
) {
    std::cout << "========== MP-TP-CA-SUM benchmark ==========\n";
    std::cout << "PMT backend protocol   : " << canonical_protocol_name(cfg.protocol) << "\n";
    std::cout << "Data-holding parties N : " << cfg.party_count << "\n";
    std::cout << "Set size n             : " << cfg.set_size << "\n";
    std::cout << "Element bit length     : " << cfg.sigma << "\n";
    std::cout << "Target intersection    : " << cfg.intersection_size << "\n";
    std::cout << "Observed count at Q    : " << result.intersection_count << "\n";
    std::cout << "Observed payload sum   : " << result.payload_sum << "\n";
    std::cout << "Expected payload sum   : " << expected_sum << "\n";
    std::cout << "Payload domain         : Z_2^64\n";
    std::cout << "Worker threads         : " << cfg.threads << "\n";
    std::cout << "CA-SUM OT endpoint     : localhost:" << cfg.ot_port << "\n";
    std::cout << "MP pair parallelism    : "
              << (cfg.zenodo_style ? std::string("zenodo/full")
                                    : (cfg.mp_parallel_pairs == 0 ? std::string("auto") : std::to_string(cfg.mp_parallel_pairs)))
              << "\n";
    std::cout << "MP2 pair parallelism   : "
              << (cfg.zenodo_style ? std::string("zenodo/full")
                                    : (cfg.mp2_parallel_pairs == 0 ? std::string("auto") : std::to_string(cfg.mp2_parallel_pairs)))
              << "\n\n";

    std::cout << std::left << std::setw(56) << "Stage"
              << std::right << std::setw(14) << "Time(s)"
              << std::setw(18) << "Comm(MB)" << "\n";
    std::cout << std::string(88, '-') << "\n";
    for (const auto& stage : result.stages) {
        std::cout << std::left << std::setw(56) << stage.name
                  << std::right << std::setw(14) << std::fixed << std::setprecision(6) << stage.seconds
                  << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(stage.bytes)
                  << "\n";
    }
    std::cout << std::string(88, '-') << "\n";
    std::cout << std::left << std::setw(56) << "Total"
              << std::right << std::setw(14) << std::fixed << std::setprecision(6) << result.total_seconds
              << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(result.total_bytes)
              << "\n";
}

}  // namespace

void test_MP_TP_CA_SUM(const TestConfig& cfg_in) {
    TestConfig cfg = cfg_in;
    if (!cfg.intersection_explicit) {
        cfg.intersection_size = default_intersection_size(cfg.set_size);
    }
    if (cfg.protocol == "mp0" && cfg.party_count != 2) {
        throw std::invalid_argument("--protocol mp0 is only valid when -n 2");
    }

    const WallTimer data_timer;
    std::vector<std::vector<Element>> sets = generate_ca_sum_test_sets(
        cfg.party_count,
        cfg.set_size,
        cfg.intersection_size,
        cfg.sigma
    );
    std::vector<std::uint64_t> payloads = generate_payloads(cfg.set_size);
    const std::uint64_t expected_sum = expected_payload_sum(sets.back(), payloads, cfg.intersection_size);
    std::cout << "Generated MP-TP-CA-SUM test inputs in " << std::fixed << std::setprecision(6)
              << data_timer.elapsed() << " seconds.\n";

    MPTPCASumOptions opts;
    opts.pmt_protocol = cfg.protocol;
    opts.ot_port = cfg.ot_port;

    opts.tp_pmt.threads = cfg.threads;
    opts.tp_pmt.loopback_tcp = cfg.loopback_tcp;
    opts.tp_pmt.mqss_pmt_port = cfg.mqss_pmt_port;
    opts.tp_pmt.p1_triple_path = cfg.p1_triple_path;
    opts.tp_pmt.p2_triple_path = cfg.p2_triple_path;

    opts.mp_tp_pmt.party_count = cfg.party_count;
    opts.mp_tp_pmt.threads = cfg.threads;
    opts.mp_tp_pmt.max_parallel_pairs = cfg.zenodo_style ? std::numeric_limits<std::size_t>::max() : cfg.mp_parallel_pairs;
    opts.mp_tp_pmt.base_port = cfg.mp_base_port;
    opts.mp_tp_pmt.tp_pmt = opts.tp_pmt;

    opts.mp_tp_pmt_2.party_count = cfg.party_count;
    opts.mp_tp_pmt_2.threads = cfg.threads;
    opts.mp_tp_pmt_2.max_parallel_pairs = cfg.zenodo_style ? std::numeric_limits<std::size_t>::max() : cfg.mp2_parallel_pairs;
    opts.mp_tp_pmt_2.base_port = cfg.mp2_base_port;

    MPTPCASumResult result = MP_TP_CA_SUM(sets, payloads, opts);
    print_ca_sum_result(cfg, result, expected_sum);

    if (result.intersection_count != cfg.intersection_size) {
        throw std::runtime_error("MP-TP-CA-SUM intersection count does not match requested intersection size");
    }
    if (result.payload_sum != expected_sum) {
        throw std::runtime_error("MP-TP-CA-SUM payload sum is incorrect");
    }
}

}  // namespace tp_pmt
