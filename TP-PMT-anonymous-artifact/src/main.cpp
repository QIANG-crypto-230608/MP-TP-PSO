#include "protocol_common.h"
#include "test_mp_tp_psi_agg.h"
#include "test_mp_tp_pmt.h"
#include "test_mp_tp_pmt_2.h"
#include "test_tp_pmt.h"
#include "test_tp_psd.h"
#include "test_tp_psymd.h"

#include <sodium.h>

#include <getopt.h>

#include <cctype>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace tp_pmt {
namespace {

std::size_t parse_size_arg(const std::string& text) {
    if (text.rfind("2^", 0) == 0 || text.rfind("2**", 0) == 0) {
        const std::size_t pos = (text[1] == '^') ? 2 : 3;
        const unsigned long exp = std::stoul(text.substr(pos));
        if (exp >= 63) {
            throw std::invalid_argument("power-of-two argument is too large");
        }
        return static_cast<std::size_t>(1ULL << exp);
    }

    std::size_t consumed = 0;
    unsigned long long value = std::stoull(text, &consumed, 10);
    if (consumed < text.size()) {
        const char suffix = static_cast<char>(std::tolower(static_cast<unsigned char>(text[consumed])));
        if (consumed + 1 != text.size()) {
            throw std::invalid_argument("invalid size suffix: " + text);
        }
        if (suffix == 'k') {
            value *= 1024ULL;
        } else if (suffix == 'm') {
            value *= 1024ULL * 1024ULL;
        } else if (suffix == 'g') {
            value *= 1024ULL * 1024ULL * 1024ULL;
        } else {
            throw std::invalid_argument("invalid size suffix: " + text);
        }
    }
    if (value > static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max())) {
        throw std::invalid_argument("size argument is too large");
    }
    return static_cast<std::size_t>(value);
}

std::uint16_t parse_port_arg(const std::string& text) {
    const std::size_t value = parse_size_arg(text);
    if (value == 0 || value > 65535) {
        throw std::invalid_argument("port must be in 1..65535");
    }
    return static_cast<std::uint16_t>(value);
}

void print_usage(const char* argv0) {
    std::cerr
        << "Usage: " << argv0 << " -n <party_count> -r <set_size> [options]\n\n"
        << "Options:\n"
        << "  -n, --parties <N>        Number of data-holding parties, excluding Q.\n"
        << "  -r, --rows <n>           Set size of each party. Supports 65536, 64K, 2^16.\n"
        << "  -s, --size <n>           Alias of -r/--rows.\n"
        << "  -i, --intersection <n>   Optional test intersection size. Default: max(1, n / 16).\n"
        << "  -t, --threads <n>        Worker threads. Default: hardware concurrency.\n"
        << "      --test <name>        Test to run: tp-pmt, tp-psd, tp-psymd, mp-pmt, mp-pmt2,\n"
        << "                           or mp-psi-agg. Default: mp-psi-agg.\n"
        << "      --protocol <name>    PMT backend for PSI-AGG: mp0, mp1, or mp2. Default: mp2.\n"
        << "      --zenodo             Use Zenodo-style benchmarking: full pair concurrency and -t 1 unless set.\n"
        << "      --sigma <bits>       Element bit length. Default: 128; supported range: 1..128.\n"
        << "      --port <port>        Legacy TP-PMT mq-ssPMT port. Default: 22121.\n"
        << "      --ot-port <port>     Legacy TP-PSD OT port. Default: 22122.\n"
        << "      --shuffle-port <p>   TP-PSymD shuffle port. Default: 22123.\n"
        << "      --q-share-port <p>   TP-PSymD P1->Q base port; P2 uses p+1. Default: 22124.\n"
        << "      --mp-base-port <p>   Legacy MP-TP-PMT channel base. Default: 23000.\n"
        << "      --mp-parallel <n>    Max concurrent MP-TP-PMT pair jobs. Default: 0 (auto).\n"
        << "      --mp2-base-port <p>  First localhost TCP port for MP-TP-PMT-2 channels. Default: 25000.\n"
        << "      --mp2-parallel <n>   Max concurrent MP-TP-PMT-2 pair jobs. Default: 0 (auto).\n"
        << "      --p1-triple <path>   Legacy TP-PMT Boolean triple file.\n"
        << "      --p2-triple <path>   Legacy TP-PMT Boolean triple file.\n"
        << "      --rev-p1-triple <p>  TP-PSymD reverse mq-ssPMT sender triple file.\n"
        << "      --rev-p2-triple <p>  TP-PSymD reverse mq-ssPMT receiver triple file.\n"
        << "      --no-tcp             Legacy TP-PMT 3PC loopback switch.\n"
        << "  -h, --help               Show this help.\n";
}

TestConfig parse_args(int argc, char** argv) {
    TestConfig cfg;
    bool have_n = false;
    bool have_r = false;
    bool have_t = false;

    static option long_options[] = {
        {"parties", required_argument, nullptr, 'n'},
        {"rows", required_argument, nullptr, 'r'},
        {"size", required_argument, nullptr, 's'},
        {"intersection", required_argument, nullptr, 'i'},
        {"threads", required_argument, nullptr, 't'},
        {"protocol", required_argument, nullptr, 1009},
        {"sigma", required_argument, nullptr, 1000},
        {"port", required_argument, nullptr, 1001},
        {"ot-port", required_argument, nullptr, 1002},
        {"mp-base-port", required_argument, nullptr, 1003},
        {"mp2-base-port", required_argument, nullptr, 1004},
        {"p1-triple", required_argument, nullptr, 1005},
        {"p2-triple", required_argument, nullptr, 1006},
        {"no-tcp", no_argument, nullptr, 1007},
        {"mp2-parallel", required_argument, nullptr, 1008},
        {"mp-parallel", required_argument, nullptr, 1010},
        {"zenodo", no_argument, nullptr, 1011},
        {"test", required_argument, nullptr, 1012},
        {"shuffle-port", required_argument, nullptr, 1013},
        {"q-share-port", required_argument, nullptr, 1014},
        {"rev-p1-triple", required_argument, nullptr, 1015},
        {"rev-p2-triple", required_argument, nullptr, 1016},
        {"help", no_argument, nullptr, 'h'},
        {nullptr, 0, nullptr, 0}
    };

    while (true) {
        int option_index = 0;
        const int c = getopt_long(argc, argv, "n:r:s:i:t:h", long_options, &option_index);
        if (c == -1) {
            break;
        }

        switch (c) {
            case 'n':
                cfg.party_count = parse_size_arg(optarg);
                have_n = true;
                break;
            case 'r':
            case 's':
                cfg.set_size = parse_size_arg(optarg);
                have_r = true;
                break;
            case 'i':
                cfg.intersection_size = parse_size_arg(optarg);
                cfg.intersection_explicit = true;
                break;
            case 't':
                cfg.threads = parse_size_arg(optarg);
                if (cfg.threads == 0) {
                    throw std::invalid_argument("threads must be > 0");
                }
                have_t = true;
                break;
            case 1000:
                cfg.sigma = parse_size_arg(optarg);
                break;
            case 1001:
                cfg.mqss_pmt_port = parse_port_arg(optarg);
                break;
            case 1002:
                cfg.ot_port = parse_port_arg(optarg);
                break;
            case 1003:
                cfg.mp_base_port = parse_port_arg(optarg);
                break;
            case 1004:
                cfg.mp2_base_port = parse_port_arg(optarg);
                break;
            case 1005:
                cfg.p1_triple_path = optarg;
                break;
            case 1006:
                cfg.p2_triple_path = optarg;
                break;
            case 1007:
                cfg.loopback_tcp = false;
                break;
            case 1008:
                cfg.mp2_parallel_pairs = parse_size_arg(optarg);
                break;
            case 1009:
                cfg.protocol = optarg;
                if (cfg.protocol != "mp0" && cfg.protocol != "mp1" && cfg.protocol != "mp" && cfg.protocol != "mp2") {
                    throw std::invalid_argument("--protocol must be mp0, mp1, or mp2");
                }
                break;
            case 1010:
                cfg.mp_parallel_pairs = parse_size_arg(optarg);
                break;
            case 1011:
                cfg.zenodo_style = true;
                break;
            case 1012:
                cfg.test_name = optarg;
                if (cfg.test_name != "tp-pmt" &&
                    cfg.test_name != "tp-psd" &&
                    cfg.test_name != "tp-psymd" &&
                    cfg.test_name != "mp-pmt" &&
                    cfg.test_name != "mp-pmt2" &&
                    cfg.test_name != "mp-psi-agg") {
                    throw std::invalid_argument(
                        "--test must be tp-pmt, tp-psd, tp-psymd, mp-pmt, mp-pmt2, or mp-psi-agg");
                }
                break;
            case 1013:
                cfg.shuffle_port = parse_port_arg(optarg);
                break;
            case 1014:
                cfg.q_share_base_port = parse_port_arg(optarg);
                if (cfg.q_share_base_port == 65535) {
                    throw std::invalid_argument("--q-share-port must be <= 65534");
                }
                break;
            case 1015:
                cfg.reverse_p1_triple_path = optarg;
                break;
            case 1016:
                cfg.reverse_p2_triple_path = optarg;
                break;
            case 'h':
                print_usage(argv[0]);
                std::exit(0);
            default:
                print_usage(argv[0]);
                std::exit(2);
        }
    }

    if (!have_n || !have_r) {
        print_usage(argv[0]);
        throw std::invalid_argument("missing required -n or -r argument");
    }
    if (cfg.party_count < 2) {
        throw std::invalid_argument("party count must be >= 2");
    }
    if (cfg.intersection_size > cfg.set_size) {
        throw std::invalid_argument("intersection size must be <= set size");
    }
    if (cfg.zenodo_style && !have_t) {
        cfg.threads = 1;
    }
    ensure_sigma_capacity(cfg.set_size, cfg.intersection_size, cfg.sigma);
    checked_u32(cfg.set_size, "set size");
    checked_u32(cfg.threads, "thread count");
    if (cfg.ot_port == cfg.mqss_pmt_port) {
        throw std::invalid_argument("--ot-port must be different from --port");
    }
    if (cfg.shuffle_port == cfg.mqss_pmt_port || cfg.shuffle_port == cfg.ot_port) {
        throw std::invalid_argument("--shuffle-port must differ from --port and --ot-port");
    }
    if (cfg.q_share_base_port == cfg.mqss_pmt_port ||
        cfg.q_share_base_port == cfg.ot_port ||
        cfg.q_share_base_port == cfg.shuffle_port ||
        cfg.q_share_base_port + 1 == cfg.mqss_pmt_port ||
        cfg.q_share_base_port + 1 == cfg.ot_port ||
        cfg.q_share_base_port + 1 == cfg.shuffle_port) {
        throw std::invalid_argument("TP-PSymD Q share ports must differ from mq-ssPMT, OT, and shuffle ports");
    }
    if (cfg.mp_base_port == cfg.mqss_pmt_port || cfg.mp_base_port == cfg.ot_port) {
        throw std::invalid_argument("--mp-base-port must be different from --port and --ot-port");
    }
    if (cfg.mp2_base_port == cfg.mqss_pmt_port || cfg.mp2_base_port == cfg.ot_port) {
        throw std::invalid_argument("--mp2-base-port must be different from --port and --ot-port");
    }
    return cfg;
}

void run_selected_test(const TestConfig& cfg) {
    if (cfg.test_name == "tp-pmt") {
        test_TP_PMT(cfg);
    } else if (cfg.test_name == "tp-psd") {
        test_TPPSD(cfg);
    } else if (cfg.test_name == "tp-psymd") {
        test_TP_PSymD(cfg);
    } else if (cfg.test_name == "mp-pmt") {
        test_MP_TP_PMT(cfg);
    } else if (cfg.test_name == "mp-pmt2") {
        test_MP_TP_PMT_2(cfg);
    } else if (cfg.test_name == "mp-psi-agg") {
        test_MP_TP_PSI_AGG(cfg);
    } else {
        throw std::invalid_argument("unknown test selection: " + cfg.test_name);
    }
}

}  // namespace
}  // namespace tp_pmt

int main(int argc, char** argv) {
    try {
        if (sodium_init() < 0) {
            throw std::runtime_error("sodium_init failed");
        }

        const tp_pmt::TestConfig cfg = tp_pmt::parse_args(argc, argv);
        tp_pmt::run_selected_test(cfg);
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }
}
