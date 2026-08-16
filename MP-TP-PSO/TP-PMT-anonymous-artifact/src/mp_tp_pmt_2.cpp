#include "mp_tp_pmt_2.h"

#include <coproto/Common/macoro.h>
#include <coproto/Socket/AsioSocket.h>
#include <coproto/coproto.h>
#include <secure-join/Prf/AltModPrf.h>
#include <secure-join/Prf/AltModPrfProto.h>
#include <volePSI/Paxos.h>
#include <volePSI/RsOprf.h>

#include "Defines.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace tp_pmt {
namespace {

using SoOprfKey = secJoin::AltModPrf::KeyType;

struct RsOprfPairResult {
    std::vector<Element> sender_values;
    std::vector<Element> receiver_values;
    std::uint64_t bytes = 0;
};

struct QLinkedOprfResult {
    std::vector<Element> receiver_values;
    std::uint64_t bytes = 0;
};

struct SharedOprfResult {
    std::vector<Element> sender_share;
    std::vector<Element> receiver_share;
    std::uint64_t bytes = 0;
};

struct PeqtResult {
    std::vector<std::uint8_t> membership;
    std::uint64_t bytes = 0;
};

struct OprfPairJob {
    std::size_t sender = 0;
    std::size_t receiver = 0;
};

struct OkvsJobResult {
    std::vector<Element> encoding;
    std::uint64_t bytes = 0;
};

struct BlockHash {
    std::size_t operator()(const Element& value) const noexcept {
        const std::uint64_t lo = value.get<std::uint64_t>(0);
        const std::uint64_t hi = value.get<std::uint64_t>(1);
        std::uint64_t x = lo ^ (hi + 0x9e3779b97f4a7c15ULL + (lo << 6U) + (lo >> 2U));
        x ^= x >> 33U;
        x *= 0xff51afd7ed558ccdULL;
        x ^= x >> 33U;
        x *= 0xc4ceb9fe1a85ec53ULL;
        x ^= x >> 33U;
        return static_cast<std::size_t>(x);
    }
};

std::uint16_t checked_offset_port(std::uint16_t base, std::size_t offset) {
    const std::size_t port = static_cast<std::size_t>(base) + offset;
    if (port == 0 || port > 65535) {
        throw std::invalid_argument("MP-TP-PMT-2 port range exceeds 65535; choose a smaller --mp2-base-port");
    }
    return static_cast<std::uint16_t>(port);
}

std::uint16_t rs_oprf_port(std::uint16_t base, std::size_t party_count, std::size_t sender, std::size_t receiver) {
    return checked_offset_port(base, sender * party_count + receiver);
}

std::uint16_t q_oprf_port(std::uint16_t base, std::size_t party_count, std::size_t party) {
    return checked_offset_port(base, party_count * party_count + party);
}

std::uint16_t q_so_oprf_port(std::uint16_t base, std::size_t party_count, std::size_t party) {
    return checked_offset_port(base, party_count * party_count + (party_count - 1) + party);
}

std::uint16_t okvs_port(std::uint16_t base, std::size_t party_count, std::size_t sender) {
    return checked_offset_port(base, party_count * party_count + 2 * (party_count - 1) + sender);
}

std::uint16_t peqt_port(std::uint16_t base, std::size_t party_count) {
    return checked_offset_port(base, party_count * party_count + 3 * (party_count - 1));
}

std::size_t mp2_parallel_limit(const MPTPMT2Options& opts, std::size_t job_count) {
    if (job_count == 0) {
        return 0;
    }
    if (opts.max_parallel_pairs != 0) {
        return std::min(opts.max_parallel_pairs, job_count);
    }

    const std::size_t hw = std::max<unsigned int>(1, std::thread::hardware_concurrency());
    const std::size_t per_job_workers = std::max<std::size_t>(1, opts.threads);
    return std::max<std::size_t>(1, std::min(job_count, hw / per_job_workers));
}

template <typename Fn>
void run_parallel_jobs(std::size_t job_count, std::size_t max_parallel_jobs, Fn&& fn) {
    if (job_count == 0) {
        return;
    }

    const std::size_t worker_count = std::max<std::size_t>(1, std::min(job_count, max_parallel_jobs));
    std::atomic<std::size_t> next_job{0};
    std::exception_ptr first_error;
    std::mutex error_mutex;
    std::vector<std::thread> workers;
    workers.reserve(worker_count);

    for (std::size_t worker = 0; worker < worker_count; ++worker) {
        workers.emplace_back([&]() {
            while (true) {
                const std::size_t job = next_job.fetch_add(1);
                if (job >= job_count) {
                    break;
                }

                try {
                    fn(job);
                } catch (...) {
                    std::lock_guard<std::mutex> lock(error_mutex);
                    if (!first_error) {
                        first_error = std::current_exception();
                    }
                    break;
                }
            }
        });
    }

    for (auto& worker : workers) {
        worker.join();
    }
    if (first_error) {
        std::rethrow_exception(first_error);
    }
}

oc::u64 so_cor_batch_size(std::size_t n) {
    constexpr oc::u64 kMinBatchSize = 1ull << 10;
    constexpr oc::u64 kMaxBatchSize = 1ull << 26;
    if (n > (kMaxBatchSize >> 9)) {
        return kMaxBatchSize;
    }
    return std::max<oc::u64>(kMinBatchSize, static_cast<oc::u64>(n) << 9);
}

std::vector<Element> make_sender_key_ots(const SoOprfKey& key) {
    std::vector<Element> rk(secJoin::AltModPrf::KeySize);
    auto* key_bits = reinterpret_cast<oc::u8*>(const_cast<SoOprfKey*>(&key));
    for (oc::u64 i = 0; i < secJoin::AltModPrf::KeySize; ++i) {
        rk[i] = oc::block(i, *oc::BitIterator(key_bits, i));
    }
    return rk;
}

std::vector<std::array<Element, 2>> make_receiver_key_ots() {
    std::vector<std::array<Element, 2>> sk(secJoin::AltModPrf::KeySize);
    for (oc::u64 i = 0; i < secJoin::AltModPrf::KeySize; ++i) {
        sk[i][0] = oc::block(i, 0);
        sk[i][1] = oc::block(i, 1);
    }
    return sk;
}

RsOprfPairResult run_rs_oprf_pair(
    const std::vector<Element>& sender_inputs,
    const std::vector<Element>& receiver_inputs,
    const std::string& endpoint,
    std::size_t threads,
    bool reduced_rounds
) {
    const std::size_t n = receiver_inputs.size();
    const oc::u64 thread_count = static_cast<oc::u64>(std::max<std::size_t>(1, threads));
    std::exception_ptr sender_error;
    std::exception_ptr receiver_error;
    std::atomic<std::uint64_t> sender_wire_bytes{0};
    std::vector<Element> sender_values;
    std::vector<Element> receiver_values;

    std::thread sender_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            oc::PRNG prng(oc::sysRandomSeed());

            volePSI::RsOprfSender sender;
            coproto::sync_wait(sender.send(n, prng, chl, thread_count, reduced_rounds));

            sender_values.resize(sender_inputs.size());
            sender.eval(sender_inputs, sender_values, thread_count);

            coproto::sync_wait(chl.flush());
            sender_wire_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            sender_error = std::current_exception();
        }
    });

    std::thread receiver_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            oc::PRNG prng(oc::sysRandomSeed());

            std::vector<Element> receiver_inputs_copy = receiver_inputs;
            receiver_values.resize(n);
            volePSI::RsOprfReceiver receiver;
            coproto::sync_wait(receiver.receive(receiver_inputs_copy, receiver_values, prng, chl, thread_count, reduced_rounds));

            coproto::sync_wait(chl.flush());
            coproto::sync_wait(chl.close());
        } catch (...) {
            receiver_error = std::current_exception();
        }
    });

    sender_thread.join();
    receiver_thread.join();

    if (sender_error) {
        std::rethrow_exception(sender_error);
    }
    if (receiver_error) {
        std::rethrow_exception(receiver_error);
    }

    return RsOprfPairResult{std::move(sender_values), std::move(receiver_values), sender_wire_bytes.load()};
}

SharedOprfResult run_shared_altmod_oprf(
    const SoOprfKey& key,
    const std::vector<Element>& receiver_inputs,
    const std::string& endpoint,
    std::size_t threads,
    bool use_ole,
    bool reveal_sender_share_to_receiver
) {
    const std::size_t n = receiver_inputs.size();
    const oc::u64 thread_count = static_cast<oc::u64>(std::max<std::size_t>(1, threads));
    std::exception_ptr sender_error;
    std::exception_ptr receiver_error;
    std::atomic<std::uint64_t> sender_wire_bytes{0};
    std::vector<Element> sender_share;
    std::vector<Element> receiver_share;

    std::thread sender_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            oc::PRNG prng(oc::sysRandomSeed());

            secJoin::AltModWPrfSender sender;
            sender.mUseMod2F4Ot = !use_ole;

            secJoin::CorGenerator ole;
            ole.init(chl.fork(), prng, 0, thread_count, so_cor_batch_size(n), 0);

            sender_share.resize(n);
            std::vector<Element> rk = make_sender_key_ots(key);
            sender.init(
                n,
                ole,
                secJoin::AltModPrfKeyMode::SenderOnly,
                secJoin::AltModPrfInputMode::ReceiverOnly,
                key,
                rk
            );

            auto result = coproto::sync_wait(coproto::when_all_ready(
                ole.start(),
                sender.evaluate({}, sender_share, chl, prng)
            ));
            std::get<0>(result).result();
            std::get<1>(result).result();

            if (reveal_sender_share_to_receiver) {
                coproto::sync_wait(chl.send(sender_share));
            }

            coproto::sync_wait(chl.flush());
            sender_wire_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            sender_error = std::current_exception();
        }
    });

    std::thread receiver_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            oc::PRNG prng(oc::sysRandomSeed());

            secJoin::AltModWPrfReceiver receiver;
            receiver.mUseMod2F4Ot = !use_ole;

            secJoin::CorGenerator ole;
            ole.init(chl.fork(), prng, 1, thread_count, so_cor_batch_size(n), 0);

            std::vector<Element> input_copy = receiver_inputs;
            receiver_share.resize(n);
            std::vector<std::array<Element, 2>> sk = make_receiver_key_ots();
            receiver.init(
                n,
                ole,
                secJoin::AltModPrfKeyMode::SenderOnly,
                secJoin::AltModPrfInputMode::ReceiverOnly,
                {},
                sk
            );

            auto result = coproto::sync_wait(coproto::when_all_ready(
                ole.start(),
                receiver.evaluate(input_copy, receiver_share, chl, prng)
            ));
            std::get<0>(result).result();
            std::get<1>(result).result();

            if (reveal_sender_share_to_receiver) {
                std::vector<Element> revealed_sender_share;
                coproto::sync_wait(chl.recvResize(revealed_sender_share));
                if (revealed_sender_share.size() != n) {
                    throw std::runtime_error("revealed OPRF sender share has the wrong size");
                }
                for (std::size_t i = 0; i < n; ++i) {
                    receiver_share[i] = receiver_share[i] ^ revealed_sender_share[i];
                }
            }

            coproto::sync_wait(chl.flush());
            coproto::sync_wait(chl.close());
        } catch (...) {
            receiver_error = std::current_exception();
        }
    });

    sender_thread.join();
    receiver_thread.join();

    if (sender_error) {
        std::rethrow_exception(sender_error);
    }
    if (receiver_error) {
        std::rethrow_exception(receiver_error);
    }

    return SharedOprfResult{std::move(sender_share), std::move(receiver_share), sender_wire_bytes.load()};
}

QLinkedOprfResult run_q_to_party_oprf(
    const SoOprfKey& key,
    const std::vector<Element>& receiver_inputs,
    const std::string& endpoint,
    std::size_t threads,
    bool use_ole
) {
    SharedOprfResult shared = run_shared_altmod_oprf(
        key,
        receiver_inputs,
        endpoint,
        threads,
        use_ole,
        true
    );
    return QLinkedOprfResult{std::move(shared.receiver_share), shared.bytes};
}

SharedOprfResult run_q_to_pn_so_oprf(
    const SoOprfKey& key,
    const std::vector<Element>& pn_inputs,
    const std::string& endpoint,
    std::size_t threads,
    bool use_ole
) {
    return run_shared_altmod_oprf(
        key,
        pn_inputs,
        endpoint,
        threads,
        use_ole,
        false
    );
}

std::vector<Element> paxos_encode(
    const std::vector<Element>& keys,
    const std::vector<Element>& values,
    std::size_t threads
) {
    if (keys.size() != values.size()) {
        throw std::invalid_argument("OKVS encode requires the same number of keys and values");
    }

    Baxos paxos;
    paxos.init(keys.size(), binSize, w, ssp, volePSI::PaxosParam::GF128, ZeroBlock);
    std::vector<Element> key_copy = keys;
    std::vector<Element> value_copy = values;
    std::vector<Element> encoding(paxos.size());
    oc::PRNG prng(oc::sysRandomSeed());
    paxos.solve<Element>(key_copy, value_copy, encoding, &prng, checked_u32(std::max<std::size_t>(1, threads), "thread count"));
    return encoding;
}

std::vector<Element> paxos_decode(
    const std::vector<Element>& encoding,
    const std::vector<Element>& keys,
    std::size_t threads
) {
    Baxos paxos;
    paxos.init(keys.size(), binSize, w, ssp, volePSI::PaxosParam::GF128, ZeroBlock);
    if (encoding.size() != paxos.size()) {
        throw std::runtime_error("OKVS encoding has the wrong size");
    }

    std::vector<Element> key_copy = keys;
    std::vector<Element> encoding_copy = encoding;
    std::vector<Element> values(keys.size());
    paxos.decode<Element>(key_copy, values, encoding_copy, checked_u32(std::max<std::size_t>(1, threads), "thread count"));
    return values;
}

std::vector<Element> transfer_okvs_to_pn(
    const std::vector<Element>& encoding,
    const std::string& endpoint,
    std::uint64_t* wire_bytes
) {
    std::exception_ptr sender_error;
    std::exception_ptr receiver_error;
    std::atomic<std::uint64_t> sender_bytes{0};
    std::vector<Element> received;

    std::thread sender_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            coproto::sync_wait(chl.send(encoding));
            coproto::sync_wait(chl.flush());
            sender_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            sender_error = std::current_exception();
        }
    });

    std::thread receiver_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            coproto::sync_wait(chl.recvResize(received));
            coproto::sync_wait(chl.flush());
            coproto::sync_wait(chl.close());
        } catch (...) {
            receiver_error = std::current_exception();
        }
    });

    sender_thread.join();
    receiver_thread.join();

    if (sender_error) {
        std::rethrow_exception(sender_error);
    }
    if (receiver_error) {
        std::rethrow_exception(receiver_error);
    }

    *wire_bytes += sender_bytes.load();
    return received;
}

void xor_into(std::vector<Element>& dst, const std::vector<Element>& src) {
    if (dst.size() != src.size()) {
        throw std::runtime_error("cannot XOR vectors with different sizes");
    }
    for (std::size_t i = 0; i < dst.size(); ++i) {
        dst[i] = dst[i] ^ src[i];
    }
}

PeqtResult run_peqt(
    const std::vector<Element>& pn_values,
    const std::vector<Element>& q_values,
    const std::string& endpoint,
    std::size_t threads,
    bool reduced_rounds
) {
    if (pn_values.size() != q_values.size()) {
        throw std::invalid_argument("PEQT requires equal input lengths");
    }

    const std::size_t n = pn_values.size();
    const oc::u64 thread_count = static_cast<oc::u64>(std::max<std::size_t>(1, threads));
    std::exception_ptr pn_error;
    std::exception_ptr q_error;
    std::atomic<std::uint64_t> pn_wire_bytes{0};
    std::vector<std::uint8_t> membership;

    std::thread pn_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            oc::PRNG prng(oc::sysRandomSeed());

            volePSI::RsOprfSender sender;
            coproto::sync_wait(sender.send(n, prng, chl, thread_count, reduced_rounds));

            std::vector<Element> pn_prf(n);
            sender.eval(pn_values, pn_prf, thread_count);
            coproto::sync_wait(chl.send(pn_prf));
            coproto::sync_wait(chl.flush());
            pn_wire_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            pn_error = std::current_exception();
        }
    });

    std::thread q_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            oc::PRNG prng(oc::sysRandomSeed());

            std::vector<Element> q_input_copy = q_values;
            std::vector<Element> q_prf(n);
            volePSI::RsOprfReceiver receiver;
            coproto::sync_wait(receiver.receive(q_input_copy, q_prf, prng, chl, thread_count, reduced_rounds));

            std::vector<Element> pn_prf;
            coproto::sync_wait(chl.recvResize(pn_prf));
            if (pn_prf.size() != n) {
                throw std::runtime_error("PEQT sender PRF vector has the wrong size");
            }

            std::unordered_set<Element, BlockHash> pn_prf_set;
            pn_prf_set.reserve(n * 2);
            for (const auto& value : pn_prf) {
                pn_prf_set.insert(value);
            }

            membership.assign(n, 0);
            for (std::size_t i = 0; i < n; ++i) {
                membership[i] = static_cast<std::uint8_t>(pn_prf_set.find(q_prf[i]) != pn_prf_set.end());
            }

            coproto::sync_wait(chl.flush());
            coproto::sync_wait(chl.close());
        } catch (...) {
            q_error = std::current_exception();
        }
    });

    pn_thread.join();
    q_thread.join();

    if (pn_error) {
        std::rethrow_exception(pn_error);
    }
    if (q_error) {
        std::rethrow_exception(q_error);
    }

    return PeqtResult{std::move(membership), pn_wire_bytes.load()};
}

std::size_t count_matches(const std::vector<std::uint8_t>& membership) {
    std::size_t total = 0;
    for (std::uint8_t bit : membership) {
        total += bit != 0;
    }
    return total;
}

void validate_inputs(const std::vector<std::vector<Element>>& sets, const MPTPMT2Options& opts) {
    if (opts.party_count < 2) {
        throw std::invalid_argument("MP-TP-PMT-2 requires at least 2 data-holding parties");
    }
    if (sets.size() != opts.party_count) {
        throw std::invalid_argument("MP-TP-PMT-2 input set count does not match party_count");
    }
    if (sets.empty() || sets[0].empty()) {
        throw std::invalid_argument("MP-TP-PMT-2 requires non-empty equal-size sets");
    }

    const std::size_t n = sets[0].size();
    checked_u32(n, "set size");
    checked_u32(opts.threads, "thread count");
    for (const auto& set : sets) {
        if (set.size() != n) {
            throw std::invalid_argument("MP-TP-PMT-2 requires all parties to use the same set size");
        }
    }

    checked_offset_port(opts.base_port, opts.party_count * opts.party_count + 3 * (opts.party_count - 1));
}

}  // namespace

MPTPMT2Result MP_TP_PMT_2(
    const std::vector<std::vector<Element>>& sets,
    const MPTPMT2Options& opts
) {
    validate_inputs(sets, opts);

    const std::size_t party_count = opts.party_count;
    const std::size_t n = sets[0].size();
    const std::size_t last_party = party_count - 1;
    MPTPMT2Result result;
    const WallTimer total_timer;

    WallTimer stage_timer;
    oc::PRNG key_prng(oc::sysRandomSeed());
    std::vector<SoOprfKey> q_keys(party_count - 1);
    for (auto& key : q_keys) {
        key = key_prng.get<SoOprfKey>();
    }
    append_stage(result, "1. Q linked OPRF key generation", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    std::vector<std::uint64_t> q_oprf_job_bytes(party_count - 1, 0);
    std::vector<std::vector<Element>> q_to_party_values(party_count - 1);
    const std::size_t q_oprf_parallel = mp2_parallel_limit(opts, party_count - 1);
    run_parallel_jobs(party_count - 1, q_oprf_parallel, [&](std::size_t party) {
        const std::string endpoint = "localhost:" + std::to_string(q_oprf_port(opts.base_port, party_count, party));
        QLinkedOprfResult oprf = run_q_to_party_oprf(
            q_keys[party],
            sets[party],
            endpoint,
            opts.threads,
            opts.use_ole
        );
        q_oprf_job_bytes[party] = oprf.bytes;
        q_to_party_values[party] = std::move(oprf.receiver_values);
    });
    std::uint64_t q_oprf_bytes = 0;
    for (std::uint64_t bytes : q_oprf_job_bytes) {
        q_oprf_bytes += bytes;
    }
    append_stage(result, "2. Q->P_i linked OPRF (parallel)", stage_timer.elapsed(), q_oprf_bytes);

    stage_timer = WallTimer();
    std::vector<std::uint64_t> q_so_oprf_job_bytes(party_count - 1, 0);
    std::vector<std::vector<Element>> q_shares(party_count - 1);
    std::vector<std::vector<Element>> pn_q_shares(party_count - 1);
    const std::size_t q_so_oprf_parallel = mp2_parallel_limit(opts, party_count - 1);
    run_parallel_jobs(party_count - 1, q_so_oprf_parallel, [&](std::size_t party) {
        const std::string endpoint = "localhost:" + std::to_string(q_so_oprf_port(opts.base_port, party_count, party));
        SharedOprfResult shared = run_q_to_pn_so_oprf(
            q_keys[party],
            sets[last_party],
            endpoint,
            opts.threads,
            opts.use_ole
        );
        q_so_oprf_job_bytes[party] = shared.bytes;
        q_shares[party] = std::move(shared.sender_share);
        pn_q_shares[party] = std::move(shared.receiver_share);
    });
    std::uint64_t q_so_oprf_bytes = 0;
    for (std::uint64_t bytes : q_so_oprf_job_bytes) {
        q_so_oprf_bytes += bytes;
    }
    append_stage(result, "3. Q/P_N linked so-OPRF (parallel)", stage_timer.elapsed(), q_so_oprf_bytes);

    stage_timer = WallTimer();
    std::vector<std::vector<std::vector<Element>>> sender_self_prf(
        party_count - 1,
        std::vector<std::vector<Element>>(party_count)
    );
    std::vector<std::vector<std::vector<Element>>> received_prf(
        party_count,
        std::vector<std::vector<Element>>(party_count - 1)
    );
    std::vector<OprfPairJob> pair_jobs;
    pair_jobs.reserve((party_count - 1) * (party_count - 1));
    for (std::size_t sender = 0; sender + 1 < party_count; ++sender) {
        for (std::size_t receiver = 0; receiver < party_count; ++receiver) {
            if (sender == receiver) {
                continue;
            }
            pair_jobs.push_back(OprfPairJob{sender, receiver});
        }
    }

    std::vector<RsOprfPairResult> pair_results(pair_jobs.size());
    const std::size_t pair_oprf_parallel = mp2_parallel_limit(opts, pair_jobs.size());
    run_parallel_jobs(pair_jobs.size(), pair_oprf_parallel, [&](std::size_t job_idx) {
        const OprfPairJob& job = pair_jobs[job_idx];
        const std::string endpoint = "localhost:" + std::to_string(rs_oprf_port(opts.base_port, party_count, job.sender, job.receiver));
        pair_results[job_idx] = run_rs_oprf_pair(
            sets[job.sender],
            sets[job.receiver],
            endpoint,
            opts.threads,
            opts.reduced_rounds
        );
    });

    std::uint64_t pair_oprf_bytes = 0;
    for (std::size_t job_idx = 0; job_idx < pair_jobs.size(); ++job_idx) {
        const OprfPairJob& job = pair_jobs[job_idx];
        RsOprfPairResult& oprf = pair_results[job_idx];
        pair_oprf_bytes += oprf.bytes;
        sender_self_prf[job.sender][job.receiver] = std::move(oprf.sender_values);
        received_prf[job.receiver][job.sender] = std::move(oprf.receiver_values);
    }
    append_stage(result, "4. P_i->P_j RsOprf channels (parallel)", stage_timer.elapsed(), pair_oprf_bytes);

    stage_timer = WallTimer();
    std::vector<std::vector<Element>> c(party_count, std::vector<Element>(n, ZeroBlock));
    for (std::size_t party = 0; party + 1 < party_count; ++party) {
        for (std::size_t row = 0; row < n; ++row) {
            Element value = ZeroBlock;
            for (std::size_t receiver = 0; receiver < party_count; ++receiver) {
                if (receiver != party) {
                    value = value ^ sender_self_prf[party][receiver][row];
                }
            }
            for (std::size_t sender = 0; sender + 1 < party_count; ++sender) {
                if (sender != party) {
                    value = value ^ received_prf[party][sender][row];
                }
            }
            value = value ^ q_to_party_values[party][row];
            c[party][row] = value;
        }
    }

    for (std::size_t row = 0; row < n; ++row) {
        Element value = ZeroBlock;
        for (std::size_t sender = 0; sender + 1 < party_count; ++sender) {
            value = value ^ received_prf[last_party][sender][row];
        }
        c[last_party][row] = value;
    }
    append_stage(result, "5. c-vector construction", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    std::vector<OkvsJobResult> okvs_results(party_count - 1);
    const std::size_t okvs_parallel = mp2_parallel_limit(opts, party_count - 1);
    run_parallel_jobs(party_count - 1, okvs_parallel, [&](std::size_t sender) {
        std::uint64_t job_bytes = 0;
        std::vector<Element> encoding = paxos_encode(sets[sender], c[sender], opts.threads);
        const std::string endpoint = "localhost:" + std::to_string(okvs_port(opts.base_port, party_count, sender));
        okvs_results[sender].encoding = transfer_okvs_to_pn(encoding, endpoint, &job_bytes);
        okvs_results[sender].bytes = job_bytes;
    });

    std::uint64_t okvs_bytes = 0;
    std::vector<Element> okvs_sum;
    for (std::size_t sender = 0; sender + 1 < party_count; ++sender) {
        okvs_bytes += okvs_results[sender].bytes;
        if (okvs_sum.empty()) {
            okvs_sum = std::move(okvs_results[sender].encoding);
        } else {
            xor_into(okvs_sum, okvs_results[sender].encoding);
        }
    }
    append_stage(result, "6. Paxos OKVS encode + P_i->P_N (parallel)", stage_timer.elapsed(), okvs_bytes);

    stage_timer = WallTimer();
    std::vector<Element> decoded = paxos_decode(okvs_sum, sets[last_party], opts.threads);
    std::vector<Element> w_values(n, ZeroBlock);
    for (std::size_t row = 0; row < n; ++row) {
        Element z_tilde_sum = ZeroBlock;
        for (std::size_t party = 0; party + 1 < party_count; ++party) {
            z_tilde_sum = z_tilde_sum ^ pn_q_shares[party][row];
        }
        w_values[row] = c[last_party][row] ^ decoded[row] ^ z_tilde_sum;
    }
    append_stage(result, "7. P_N OKVS decode + w", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    std::vector<Element> q_w_values(n, ZeroBlock);
    for (std::size_t row = 0; row < n; ++row) {
        Element z_sum = ZeroBlock;
        for (std::size_t party = 0; party + 1 < party_count; ++party) {
            z_sum = z_sum ^ q_shares[party][row];
        }
        q_w_values[row] = z_sum;
    }
    append_stage(result, "8. Q computes w-tilde", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    const std::string peqt_endpoint = "localhost:" + std::to_string(peqt_port(opts.base_port, party_count));
    PeqtResult peqt = run_peqt(
        w_values,
        q_w_values,
        peqt_endpoint,
        opts.threads,
        opts.reduced_rounds
    );
    result.membership = std::move(peqt.membership);
    result.matches = count_matches(result.membership);
    append_stage(result, "9. PEQT P_N/Q", stage_timer.elapsed(), peqt.bytes);

    result.total_seconds = total_timer.elapsed();
    return result;
}

}  // namespace tp_pmt
