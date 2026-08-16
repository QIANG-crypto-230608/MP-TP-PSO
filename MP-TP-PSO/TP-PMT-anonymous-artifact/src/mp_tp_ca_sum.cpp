#include "mp_tp_ca_sum.h"

#include "mp_tp_pmt.h"
#include "mp_tp_pmt_2.h"
#include "tp_pmt.h"

#include <coproto/Socket/AsioSocket.h>
#include <coproto/coproto.h>
#include <cryptoTools/Common/Aligned.h>
#include <libOTe/Base/BaseOT.h>
#include <libOTe/TwoChooseOne/SoftSpokenOT/SoftSpokenShOtExt.h>

#include "Defines.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <limits>
#include <stdexcept>
#include <thread>

namespace tp_pmt {
namespace {

Element payload_to_block(std::uint64_t value) {
    Element out = ZeroBlock;
    std::memcpy(&out, &value, sizeof(value));
    return out;
}

std::uint64_t block_to_payload(const Element& value) {
    std::uint64_t out = 0;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

std::size_t count_membership(const std::vector<std::uint8_t>& membership) {
    std::size_t total = 0;
    for (std::uint8_t bit : membership) {
        total += bit != 0;
    }
    return total;
}

std::vector<std::uint64_t> sample_zero_sum_masks(std::size_t n) {
    if (n == 0) {
        throw std::invalid_argument("CA-SUM requires a non-empty payload vector");
    }

    std::vector<std::uint64_t> masks(n, 0);
    oc::PRNG prng(oc::sysRandomSeed());
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        masks[i] = prng.get<std::uint64_t>();
        sum += masks[i];
    }
    masks[n - 1] = static_cast<std::uint64_t>(0) - sum;
    return masks;
}

void append_prefixed_stages(
    MPTPCASumResult& result,
    const std::string& prefix,
    const std::vector<StageStat>& stages
) {
    for (const auto& stage : stages) {
        append_stage(result, prefix + stage.name, stage.seconds, stage.bytes);
    }
}

std::vector<std::uint8_t> run_selected_pmt(
    const std::vector<std::vector<Element>>& sets,
    const MPTPCASumOptions& opts,
    MPTPCASumResult& result
) {
    const std::size_t party_count = sets.size();
    if (opts.pmt_protocol == "mp0") {
        if (party_count != 2) {
            throw std::invalid_argument("CA-SUM protocol mp0 requires exactly 2 data-holding parties");
        }

        TPMTResult pmt = TP_PMT(sets[0], sets[1], opts.tp_pmt);
        result.intersection_count = pmt.matches;
        append_prefixed_stages(result, "1. MP-TP-PMT(mp0) / ", pmt.stages);
        return std::move(pmt.membership);
    }

    if (opts.pmt_protocol == "mp1" || opts.pmt_protocol == "mp") {
        MPTPMTOptions pmt_opts = opts.mp_tp_pmt;
        pmt_opts.party_count = party_count;
        MPTPMTResult pmt = MP_TP_PMT(sets, pmt_opts);
        result.intersection_count = pmt.matches;
        append_prefixed_stages(result, "1. MP-TP-PMT(mp1) / ", pmt.stages);
        return std::move(pmt.membership);
    }

    if (opts.pmt_protocol == "mp2") {
        MPTPMT2Options pmt_opts = opts.mp_tp_pmt_2;
        pmt_opts.party_count = party_count;
        MPTPMT2Result pmt = MP_TP_PMT_2(sets, pmt_opts);
        result.intersection_count = pmt.matches;
        append_prefixed_stages(result, "1. MP-TP-PMT(mp2) / ", pmt.stages);
        return std::move(pmt.membership);
    }

    throw std::invalid_argument("CA-SUM pmt_protocol must be mp0, mp1, or mp2");
}

std::uint64_t run_pn_q_ot_for_ca_sum(
    const std::vector<std::uint64_t>& masks,
    const std::vector<std::uint64_t>& payloads,
    const std::vector<std::uint8_t>& membership,
    const MPTPCASumOptions& opts,
    MPTPCASumResult& result
) {
    const std::size_t n = payloads.size();
    if (masks.size() != n || membership.size() != n) {
        throw std::invalid_argument("CA-SUM OT inputs must have length n");
    }
    if (n > std::numeric_limits<std::size_t>::max() / 2) {
        throw std::invalid_argument("set size is too large for CA-SUM OT mask vector");
    }

    const std::uint32_t threads_u32 = checked_u32(std::max<std::size_t>(1, opts.tp_pmt.threads), "thread count");
    const std::string endpoint = "localhost:" + std::to_string(opts.ot_port);

    WallTimer stage_timer;
    std::exception_ptr pn_error;
    std::exception_ptr q_error;
    std::atomic<std::uint64_t> pn_wire_bytes{0};
    std::uint64_t output_sum = 0;

    std::thread pn_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            oc::PRNG prng(oc::sysRandomSeed());

            oc::SoftSpokenShOtSender<> sender;
            sender.init(fieldBits, true, threads_u32);

            const std::size_t num_base_ots = sender.baseOtCount();
            oc::AlignedVector<Element> base_msgs(num_base_ots);
            BitVector base_choices;
            base_choices.resize(num_base_ots);
            base_choices.randomize(prng);

            oc::DefaultBaseOT base;
            coproto::sync_wait(base.receive(base_choices, base_msgs, prng, chl));
            sender.setBaseOts(base_msgs, base_choices);

            oc::AlignedVector<std::array<Element, 2>> random_msgs(n);
            coproto::sync_wait(sender.send(random_msgs, prng, chl));

            std::vector<Element> ot_masks(2 * n);
            for (std::size_t i = 0; i < n; ++i) {
                ot_masks[2 * i] = random_msgs[i][0] ^ payload_to_block(masks[i]);
                ot_masks[2 * i + 1] = random_msgs[i][1] ^ payload_to_block(masks[i] + payloads[i]);
            }
            coproto::sync_wait(chl.send(ot_masks));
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

            BitVector choices;
            choices.resize(n, 0);
            for (std::size_t i = 0; i < n; ++i) {
                choices[i] = membership[i] != 0;
            }

            oc::SoftSpokenShOtReceiver<> receiver;
            receiver.init(fieldBits, true, threads_u32);

            const std::size_t num_base_ots = receiver.baseOtCount();
            oc::AlignedVector<std::array<Element, 2>> base_msgs(num_base_ots);

            oc::DefaultBaseOT base;
            coproto::sync_wait(base.send(base_msgs, prng, chl));
            receiver.setBaseOts(base_msgs);

            oc::AlignedVector<Element> selected_random_msgs(n);
            coproto::sync_wait(receiver.receive(choices, selected_random_msgs, prng, chl));

            std::vector<Element> ot_masks;
            coproto::sync_wait(chl.recvResize(ot_masks));
            if (ot_masks.size() != 2 * n) {
                throw std::runtime_error("CA-SUM OT mask payload has the wrong size");
            }

            std::uint64_t local_sum = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t choice = membership[i] ? 1 : 0;
                const Element value = selected_random_msgs[i] ^ ot_masks[2 * i + choice];
                local_sum += block_to_payload(value);
            }
            output_sum = local_sum;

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

    append_stage(result, "3. F_OT P_N/Q masked payload transfer", stage_timer.elapsed(), pn_wire_bytes.load());
    return output_sum;
}

void validate_inputs(
    const std::vector<std::vector<Element>>& sets,
    const std::vector<std::uint64_t>& payloads
) {
    if (sets.size() < 2) {
        throw std::invalid_argument("CA-SUM requires at least 2 data-holding parties");
    }
    if (sets.empty() || sets[0].empty()) {
        throw std::invalid_argument("CA-SUM requires non-empty equal-size sets");
    }

    const std::size_t n = sets[0].size();
    checked_u32(n, "set size");
    for (const auto& set : sets) {
        if (set.size() != n) {
            throw std::invalid_argument("CA-SUM requires all parties to use the same set size");
        }
    }
    if (payloads.size() != n) {
        throw std::invalid_argument("CA-SUM requires one payload for each element of P_N");
    }
}

}  // namespace

MPTPCASumResult MP_TP_CA_SUM(
    const std::vector<std::vector<Element>>& sets,
    const std::vector<std::uint64_t>& payloads,
    const MPTPCASumOptions& opts
) {
    validate_inputs(sets, payloads);

    MPTPCASumResult result;
    const WallTimer total_timer;

    std::vector<std::uint8_t> membership = run_selected_pmt(sets, opts, result);
    if (membership.size() != payloads.size()) {
        throw std::runtime_error("CA-SUM PMT membership vector has the wrong size");
    }
    result.intersection_count = count_membership(membership);

    WallTimer stage_timer;
    std::vector<std::uint64_t> masks = sample_zero_sum_masks(payloads.size());
    append_stage(result, "2. P_N zero-sum mask generation", stage_timer.elapsed(), 0);

    result.payload_sum = run_pn_q_ot_for_ca_sum(masks, payloads, membership, opts, result);
    result.total_seconds = total_timer.elapsed();
    return result;
}

}  // namespace tp_pmt
