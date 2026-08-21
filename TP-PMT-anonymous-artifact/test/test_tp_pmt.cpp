#include "test_tp_pmt.h"

#include "test_utils.h"
#include "tp_pmt.h"

#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace tp_pmt {
namespace {

void print_result(const TestConfig& cfg, const TPMTResult& result) {
    std::cout << "========== TP-PMT benchmark ==========\n";
    std::cout << "Set size n             : " << cfg.set_size << "\n";
    std::cout << "Element bit length     : " << cfg.sigma << "\n";
    std::cout << "Target intersection    : " << cfg.intersection_size << "\n";
    std::cout << "Observed matches at Q  : " << result.matches << "\n";
    std::cout << "Membership vector size : " << result.membership.size() << "\n";
    std::cout << "Worker threads         : " << cfg.threads << "\n";
    std::cout << "mq-ssPMT TCP endpoint  : localhost:" << cfg.mqss_pmt_port << "\n";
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

void test_TP_PMT(const TestConfig& cfg) {
    std::vector<Element> x1;
    std::vector<Element> x2;

    const WallTimer data_timer;
    generate_test_sets(cfg.set_size, cfg.intersection_size, cfg.sigma, &x1, &x2);
    std::cout << "Generated test sets in " << std::fixed << std::setprecision(6)
              << data_timer.elapsed() << " seconds.\n";

    TPMTOptions opts;
    opts.threads = cfg.threads;
    opts.loopback_tcp = cfg.loopback_tcp;
    opts.mqss_pmt_port = cfg.mqss_pmt_port;
    opts.p1_triple_path = cfg.p1_triple_path;
    opts.p2_triple_path = cfg.p2_triple_path;

    TPMTResult result = TP_PMT(x1, x2, opts);
    print_result(cfg, result);

    if (result.matches != cfg.intersection_size) {
        throw std::runtime_error("membership result does not match requested intersection size");
    }
}

}  // namespace tp_pmt
