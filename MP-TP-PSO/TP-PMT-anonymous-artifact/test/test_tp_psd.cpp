#include "test_tp_psd.h"

#include "test_utils.h"
#include "tp_psd.h"

#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace tp_pmt {
namespace {

void print_psd_result(const TestConfig& cfg, const TPPSDResult& result) {
    std::cout << "========== TP-PSD benchmark ==========\n";
    std::cout << "Set size n             : " << cfg.set_size << "\n";
    std::cout << "Element bit length     : " << cfg.sigma << "\n";
    std::cout << "Target intersection    : " << cfg.intersection_size << "\n";
    std::cout << "TP-PMT matches at Q    : " << result.pmt_matches << "\n";
    std::cout << "PSD output size        : " << result.output.size() << "\n";
    std::cout << "Worker threads         : " << cfg.threads << "\n";
    std::cout << "mq-ssPMT TCP endpoint  : localhost:" << cfg.mqss_pmt_port << "\n";
    std::cout << "OT TCP endpoint        : localhost:" << cfg.ot_port << "\n";
    std::cout << "3PC loopback transfer  : " << (cfg.loopback_tcp ? "enabled" : "disabled") << "\n";
    std::cout << "P1 triple path         : " << (cfg.p1_triple_path.empty() ? "(empty: fake triples)" : cfg.p1_triple_path) << "\n";
    std::cout << "P2 triple path         : " << (cfg.p2_triple_path.empty() ? "(empty: fake triples)" : cfg.p2_triple_path) << "\n\n";

    std::cout << std::left << std::setw(46) << "Stage"
              << std::right << std::setw(14) << "Time(s)"
              << std::setw(18) << "Comm(MB)" << "\n";
    std::cout << std::string(78, '-') << "\n";
    for (const auto& stage : result.stages) {
        std::cout << std::left << std::setw(46) << stage.name
                  << std::right << std::setw(14) << std::fixed << std::setprecision(6) << stage.seconds
                  << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(stage.bytes)
                  << "\n";
    }
    std::cout << std::string(78, '-') << "\n";
    std::cout << std::left << std::setw(46) << "Total"
              << std::right << std::setw(14) << std::fixed << std::setprecision(6) << result.total_seconds
              << std::setw(18) << std::fixed << std::setprecision(6) << bytes_to_mb(result.total_bytes)
              << "\n";
}

}  // namespace

void test_TPPSD(const TestConfig& cfg) {
    std::vector<Element> x1;
    std::vector<Element> x2;

    const WallTimer data_timer;
    generate_test_sets(cfg.set_size, cfg.intersection_size, cfg.sigma, &x1, &x2);
    std::cout << "Generated test sets in " << std::fixed << std::setprecision(6)
              << data_timer.elapsed() << " seconds.\n";

    TPPSDOptions opts;
    opts.tp_pmt.threads = cfg.threads;
    opts.tp_pmt.loopback_tcp = cfg.loopback_tcp;
    opts.tp_pmt.mqss_pmt_port = cfg.mqss_pmt_port;
    opts.tp_pmt.p1_triple_path = cfg.p1_triple_path;
    opts.tp_pmt.p2_triple_path = cfg.p2_triple_path;
    opts.ot_port = cfg.ot_port;

    TPPSDResult result = TP_PSD(x1, x2, opts);
    print_psd_result(cfg, result);

    const std::size_t expected_size = cfg.set_size - cfg.intersection_size;
    if (result.pmt_matches != cfg.intersection_size) {
        throw std::runtime_error("TP-PMT result does not match requested intersection size");
    }
    if (result.output.size() != expected_size) {
        throw std::runtime_error("TP-PSD output size is incorrect");
    }

    std::unordered_set<Element, ElementHash> x1_set;
    std::unordered_set<Element, ElementHash> x2_set;
    x1_set.reserve(x1.size() * 2);
    x2_set.reserve(x2.size() * 2);
    for (const auto& value : x1) {
        x1_set.insert(value);
    }
    for (const auto& value : x2) {
        x2_set.insert(value);
    }
    for (const auto& value : result.output) {
        if (x2_set.find(value) == x2_set.end()) {
            throw std::runtime_error("TP-PSD output contains an element outside X2");
        }
        if (x1_set.find(value) != x1_set.end()) {
            throw std::runtime_error("TP-PSD output contains an intersecting element");
        }
    }
}

}  // namespace tp_pmt
