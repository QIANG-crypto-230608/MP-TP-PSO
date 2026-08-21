#include "test_mp_tp_pmt_2.h"

#include "mp_tp_pmt_2.h"
#include "test_utils.h"

#include <algorithm>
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

std::vector<std::vector<Element>> generate_mp2_test_sets(
    std::size_t party_count,
    std::size_t set_size,
    std::size_t intersection_size,
    std::size_t sigma
) {
    if (party_count < 2) {
        throw std::invalid_argument("MP-TP-PMT-2 test requires at least 2 data-holding parties");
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

        std::mt19937_64 rng(0x4d503254504d5400ULL + static_cast<unsigned long long>(party));
        std::shuffle(sets[party].begin(), sets[party].end(), rng);
    }

    return sets;
}

void print_mp2_result(const TestConfig& cfg, const MPTPMT2Result& result) {
    std::cout << "========== MP-TP-PMT-2 benchmark ==========\n";
    std::cout << "Data-holding parties N : " << cfg.party_count << "\n";
    std::cout << "Set size n             : " << cfg.set_size << "\n";
    std::cout << "Element bit length     : " << cfg.sigma << "\n";
    std::cout << "Target intersection    : " << cfg.intersection_size << "\n";
    std::cout << "Observed matches at Q  : " << result.matches << "\n";
    std::cout << "Membership vector size : " << result.membership.size() << "\n";
    std::cout << "Worker threads         : " << cfg.threads << "\n";
    std::cout << "MP2 pair parallelism   : "
              << (cfg.zenodo_style ? std::string("zenodo/full")
                                    : (cfg.mp2_parallel_pairs == 0 ? std::string("auto") : std::to_string(cfg.mp2_parallel_pairs)))
              << "\n";
    std::cout << "MP2 pair-channel base  : localhost:" << cfg.mp2_base_port << "\n\n";

    std::cout << std::left << std::setw(50) << "Stage"
              << std::right << std::setw(14) << "Time(s)"
              << std::setw(18) << "Comm(MB)" << "\n";
    std::cout << std::string(82, '-') << "\n";
    for (const auto& stage : result.stages) {
        std::cout << std::left << std::setw(50) << stage.name
                  << std::right << std::setw(14) << std::fixed << std::setprecision(6) << stage.seconds
                  << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(stage.bytes)
                  << "\n";
    }
    std::cout << std::string(82, '-') << "\n";
    std::cout << std::left << std::setw(50) << "Total"
              << std::right << std::setw(14) << std::fixed << std::setprecision(6) << result.total_seconds
              << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(result.total_bytes)
              << "\n";
}

}  // namespace

void test_MP_TP_PMT_2(const TestConfig& cfg_in) {
    TestConfig cfg = cfg_in;
    if (!cfg.intersection_explicit) {
        cfg.intersection_size = default_intersection_size(cfg.set_size);
    }

    const WallTimer data_timer;
    std::vector<std::vector<Element>> sets = generate_mp2_test_sets(
        cfg.party_count,
        cfg.set_size,
        cfg.intersection_size,
        cfg.sigma
    );
    std::cout << "Generated MP-TP-PMT-2 test sets in " << std::fixed << std::setprecision(6)
              << data_timer.elapsed() << " seconds.\n";

    MPTPMT2Options opts;
    opts.party_count = cfg.party_count;
    opts.threads = cfg.threads;
    opts.max_parallel_pairs = cfg.zenodo_style ? std::numeric_limits<std::size_t>::max() : cfg.mp2_parallel_pairs;
    opts.base_port = cfg.mp2_base_port;

    MPTPMT2Result result = MP_TP_PMT_2(sets, opts);
    print_mp2_result(cfg, result);

    if (result.membership.size() != cfg.set_size) {
        throw std::runtime_error("MP-TP-PMT-2 membership vector has the wrong size");
    }
    if (result.matches != cfg.intersection_size) {
        throw std::runtime_error("MP-TP-PMT-2 result does not match requested intersection size");
    }

    std::unordered_set<Element, ElementHash> common;
    common.reserve(cfg.intersection_size * 2);
    for (std::size_t i = 0; i < cfg.intersection_size; ++i) {
        common.insert(element_from_index(i));
    }

    const std::vector<Element>& pn_set = sets.back();
    for (std::size_t i = 0; i < cfg.set_size; ++i) {
        const bool expected = common.find(pn_set[i]) != common.end();
        if ((result.membership[i] != 0) != expected) {
            throw std::runtime_error("MP-TP-PMT-2 membership vector contains an incorrect bit");
        }
    }
}

}  // namespace tp_pmt
