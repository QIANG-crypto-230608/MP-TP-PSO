#include "mp_tp_pmt.h"

#include "tp_pmt.h"

#include <coproto/Socket/AsioSocket.h>
#include <coproto/coproto.h>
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
#include <utility>

namespace tp_pmt {
namespace {

struct RsOprfPairResult {
    std::vector<Element> sender_values;
    std::vector<Element> receiver_values;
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

std::uint16_t checked_offset_port(std::uint16_t base, std::size_t offset) {
    const std::size_t port = static_cast<std::size_t>(base) + offset;
    if (port == 0 || port > 65535) {
        throw std::invalid_argument("MP-TP-PMT port range exceeds 65535; choose a smaller --mp-base-port");
    }
    return static_cast<std::uint16_t>(port);
}

std::uint16_t oprf_port(std::uint16_t base, std::size_t party_count, std::size_t sender, std::size_t receiver) {
    return checked_offset_port(base, sender * party_count + receiver);
}

std::uint16_t okvs_port(std::uint16_t base, std::size_t party_count, std::size_t sender) {
    return checked_offset_port(base, party_count * party_count + sender);
}

std::size_t mp_parallel_limit(const MPTPMTOptions& opts, std::size_t job_count) {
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
            coproto::sync_wait(sender.send(
                n,
                prng,
                chl,
                thread_count,
                reduced_rounds
            ));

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
            coproto::sync_wait(receiver.receive(
                receiver_inputs_copy,
                receiver_values,
                prng,
                chl,
                thread_count,
                reduced_rounds
            ));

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

std::vector<Element> transfer_okvs_to_aggregator(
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

void validate_inputs(const std::vector<std::vector<Element>>& sets, const MPTPMTOptions& opts) {
    if (opts.party_count < 2) {
        throw std::invalid_argument("MP-TP-PMT requires at least 2 data-holding parties");
    }
    if (sets.size() != opts.party_count) {
        throw std::invalid_argument("MP-TP-PMT input set count does not match party_count");
    }
    if (sets.empty() || sets[0].empty()) {
        throw std::invalid_argument("MP-TP-PMT requires non-empty equal-size sets");
    }
    const std::size_t n = sets[0].size();
    checked_u32(n, "set size");
    checked_u32(opts.threads, "thread count");
    for (const auto& set : sets) {
        if (set.size() != n) {
            throw std::invalid_argument("MP-TP-PMT requires all parties to use the same set size");
        }
    }

    checked_offset_port(opts.base_port, opts.party_count * opts.party_count + opts.party_count);
    if (opts.tp_pmt.mqss_pmt_port >= opts.base_port &&
        opts.tp_pmt.mqss_pmt_port <= checked_offset_port(opts.base_port, opts.party_count * opts.party_count + opts.party_count)) {
        throw std::invalid_argument("TP-PMT --port overlaps with MP-TP-PMT pair-channel port range");
    }
}

}  // namespace

MPTPMTResult MP_TP_PMT(
    const std::vector<std::vector<Element>>& sets,
    const MPTPMTOptions& opts
) {
    validate_inputs(sets, opts);

    const std::size_t party_count = opts.party_count;
    const std::size_t n = sets[0].size();
    MPTPMTResult result;
    const WallTimer total_timer;

    WallTimer stage_timer;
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
            if (receiver == sender) {
                continue;
            }
            pair_jobs.push_back(OprfPairJob{sender, receiver});
        }
    }

    std::vector<RsOprfPairResult> pair_results(pair_jobs.size());
    const std::size_t oprf_parallel = mp_parallel_limit(opts, pair_jobs.size());
    run_parallel_jobs(pair_jobs.size(), oprf_parallel, [&](std::size_t job_idx) {
        const OprfPairJob& job = pair_jobs[job_idx];
        const std::uint16_t port = oprf_port(opts.base_port, party_count, job.sender, job.receiver);
        const std::string endpoint = "localhost:" + std::to_string(port);
        pair_results[job_idx] = run_rs_oprf_pair(
            sets[job.sender],
            sets[job.receiver],
            endpoint,
            opts.threads,
            opts.reduced_rounds
        );
    });

    std::uint64_t oprf_bytes = 0;
    for (std::size_t job_idx = 0; job_idx < pair_jobs.size(); ++job_idx) {
        const OprfPairJob& job = pair_jobs[job_idx];
        RsOprfPairResult& oprf = pair_results[job_idx];
        oprf_bytes += oprf.bytes;
        sender_self_prf[job.sender][job.receiver] = std::move(oprf.sender_values);
        received_prf[job.receiver][job.sender] = std::move(oprf.receiver_values);
    }
    append_stage(result, "1. RsOprf on all pair channels (parallel)", stage_timer.elapsed(), oprf_bytes);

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
            c[party][row] = value;
        }
    }

    const std::size_t last_party = party_count - 1;
    for (std::size_t row = 0; row < n; ++row) {
        Element value = ZeroBlock;
        for (std::size_t sender = 0; sender + 1 < party_count; ++sender) {
            value = value ^ received_prf[last_party][sender][row];
        }
        c[last_party][row] = value;
    }
    append_stage(result, "2. c-vector construction", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    const std::size_t okvs_job_count = party_count >= 2 ? party_count - 2 : 0;
    std::vector<OkvsJobResult> okvs_results(okvs_job_count);
    const std::size_t okvs_parallel = mp_parallel_limit(opts, okvs_job_count);
    run_parallel_jobs(okvs_job_count, okvs_parallel, [&](std::size_t sender) {
        std::uint64_t job_bytes = 0;
        std::vector<Element> encoding = paxos_encode(sets[sender], c[sender], opts.threads);
        const std::uint16_t port = okvs_port(opts.base_port, party_count, sender);
        const std::string endpoint = "localhost:" + std::to_string(port);
        okvs_results[sender].encoding = transfer_okvs_to_aggregator(encoding, endpoint, &job_bytes);
        okvs_results[sender].bytes = job_bytes;
    });

    std::uint64_t okvs_bytes = 0;
    std::vector<Element> okvs_sum;
    for (std::size_t sender = 0; sender < okvs_job_count; ++sender) {
        okvs_bytes += okvs_results[sender].bytes;
        if (okvs_sum.empty()) {
            okvs_sum = std::move(okvs_results[sender].encoding);
        } else {
            xor_into(okvs_sum, okvs_results[sender].encoding);
        }
    }
    append_stage(result, "3. Paxos OKVS encode + transfer (parallel)", stage_timer.elapsed(), okvs_bytes);

    stage_timer = WallTimer();
    const std::size_t aggregator = party_count - 2;
    std::vector<Element> w_values(n);
    if (okvs_sum.empty()) {
        w_values = c[aggregator];
    } else {
        std::vector<Element> decoded = paxos_decode(okvs_sum, sets[aggregator], opts.threads);
        for (std::size_t row = 0; row < n; ++row) {
            w_values[row] = c[aggregator][row] ^ decoded[row];
        }
    }
    append_stage(result, "4. P_{N-1} OKVS decode + w", stage_timer.elapsed(), 0);

    TPMTResult pmt = TP_PMT(w_values, c[last_party], opts.tp_pmt);
    result.matches = pmt.matches;
    result.membership = std::move(pmt.membership);
    for (auto stage : pmt.stages) {
        stage.name = "5. TP-PMT / " + stage.name;
        result.stages.push_back(stage);
        result.total_bytes += stage.bytes;
    }

    result.total_seconds = total_timer.elapsed();
    return result;
}

}  // namespace tp_pmt
