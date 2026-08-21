#include "test_tp_psymd.h"

#include "test_utils.h"
#include "tp_psymd.h"

#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace tp_pmt {
namespace {

void print_result(const TestConfig& cfg, const TPPSymDResult& result) {
    std::cout << "========== TP-PSymD benchmark ==========\n";
    std::cout << "Data-holding parties    : " << cfg.party_count << "\n";
    std::cout << "Set size n              : " << cfg.set_size << "\n";
    std::cout << "Element bit length      : " << cfg.sigma << "\n";
    std::cout << "Target intersection     : " << cfg.intersection_size << "\n";
    std::cout << "Expected SymD size      : " << 2 * (cfg.set_size - cfg.intersection_size) << "\n";
    std::cout << "Observed output size    : " << result.output.size() << "\n";
    std::cout << "Worker threads          : " << cfg.threads << "\n";
    std::cout << "mq-ssPMT endpoint       : localhost:" << cfg.mqss_pmt_port << "\n";
    std::cout << "OT endpoint             : localhost:" << cfg.ot_port << "\n";
    std::cout << "Shuffle endpoint        : localhost:" << cfg.shuffle_port << "\n";
    std::cout << "Q share endpoints       : localhost:" << cfg.q_share_base_port
              << " and localhost:" << (cfg.q_share_base_port + 1) << "\n";
    std::cout << "P1 triple path          : "
              << (cfg.p1_triple_path.empty() ? "(empty: fake triples)" : cfg.p1_triple_path) << "\n";
    std::cout << "P2 triple path          : "
              << (cfg.p2_triple_path.empty() ? "(empty: fake triples)" : cfg.p2_triple_path) << "\n";
    std::cout << "Reverse sender triples  : "
              << (cfg.reverse_p1_triple_path.empty() ? "(empty: fake triples)" : cfg.reverse_p1_triple_path) << "\n";
    std::cout << "Reverse receiver triples: "
              << (cfg.reverse_p2_triple_path.empty() ? "(empty: fake triples)" : cfg.reverse_p2_triple_path) << "\n\n";

    std::cout << std::left << std::setw(58) << "Stage"
              << std::right << std::setw(14) << "Time(s)"
              << std::setw(18) << "Comm(MB)" << "\n";
    std::cout << std::string(90, '-') << "\n";
    for (const auto& stage : result.stages) {
        std::cout << std::left << std::setw(58) << stage.name
                  << std::right << std::setw(14) << std::fixed << std::setprecision(6) << stage.seconds
                  << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(stage.bytes)
                  << "\n";
    }
    std::cout << std::string(90, '-') << "\n";
    std::cout << std::left << std::setw(58) << "Total"
              << std::right << std::setw(14) << std::fixed << std::setprecision(6) << result.total_seconds
              << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(result.total_bytes)
              << "\n";
}

}  // namespace

void test_TP_PSymD(const TestConfig& cfg) {
    if (cfg.party_count != 2) {
        throw std::invalid_argument("TP-PSymD requires exactly two data-holding parties: use -n 2");
    }

    std::vector<Element> x1;
    std::vector<Element> x2;
    const WallTimer data_timer;
    generate_test_sets(cfg.set_size, cfg.intersection_size, cfg.sigma, &x1, &x2);
    std::cout << "Generated TP-PSymD test sets in " << std::fixed << std::setprecision(6)
              << data_timer.elapsed() << " seconds.\n";

    TPPSymDOptions opts;
    opts.mqss_pmt.threads = cfg.threads;
    opts.mqss_pmt.loopback_tcp = cfg.loopback_tcp;
    opts.mqss_pmt.mqss_pmt_port = cfg.mqss_pmt_port;
    opts.mqss_pmt.p1_triple_path = cfg.p1_triple_path;
    opts.mqss_pmt.p2_triple_path = cfg.p2_triple_path;
    opts.reverse_sender_triple_path = cfg.reverse_p1_triple_path;
    opts.reverse_receiver_triple_path = cfg.reverse_p2_triple_path;
    opts.ot_port = cfg.ot_port;
    opts.shuffle_port = cfg.shuffle_port;
    opts.q_share_base_port = cfg.q_share_base_port;

    TPPSymDResult result = TP_PSymD(x1, x2, opts);
    print_result(cfg, result);

    std::unordered_set<Element, ElementHash> x1_set;
    std::unordered_set<Element, ElementHash> x2_set;
    std::unordered_set<Element, ElementHash> expected;
    std::unordered_set<Element, ElementHash> actual;
    x1_set.reserve(x1.size() * 2);
    x2_set.reserve(x2.size() * 2);
    expected.reserve(2 * (cfg.set_size - cfg.intersection_size) + 1);
    actual.reserve(result.output.size() * 2 + 1);

    for (const auto& value : x1) {
        x1_set.insert(value);
    }
    for (const auto& value : x2) {
        x2_set.insert(value);
    }
    for (const auto& value : x1) {
        if (x2_set.find(value) == x2_set.end()) {
            expected.insert(value);
        }
    }
    for (const auto& value : x2) {
        if (x1_set.find(value) == x1_set.end()) {
            expected.insert(value);
        }
    }
    for (const auto& value : result.output) {
        actual.insert(value);
    }

    if (result.output.size() != expected.size()) {
        throw std::runtime_error("TP-PSymD output size is incorrect");
    }
    if (actual.size() != result.output.size()) {
        throw std::runtime_error("TP-PSymD output contains duplicate elements");
    }
    if (actual != expected) {
        throw std::runtime_error("TP-PSymD output is not the symmetric difference of X1 and X2");
    }
    std::cout << "TP-PSymD correctness check: PASS\n";
}

}  // namespace tp_pmt
