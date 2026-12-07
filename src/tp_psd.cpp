#include "tp_psd.h"

#include "tp_pmt.h"

#include <coproto/Socket/AsioSocket.h>
#include <coproto/coproto.h>
#include <cryptoTools/Common/Defines.h>
#include <cryptoTools/Common/Aligned.h>
#include <libOTe/Base/BaseOT.h>
#include <libOTe/TwoChooseOne/SoftSpokenOT/SoftSpokenShOtExt.h>

#include "Defines.h"

#include <array>
#include <atomic>
#include <exception>
#include <limits>
#include <stdexcept>
#include <thread>
#include <utility>

namespace tp_pmt {
namespace {

std::vector<Element> run_p2_q_ot_for_psd(
    const std::vector<Element>& x2,
    const std::vector<std::uint8_t>& membership,
    const TPPSDOptions& opts,
    TPPSDResult& result
) {
    const std::size_t n = x2.size();
    if (membership.size() != n) {
        throw std::invalid_argument("OT choice vector length does not match |X2|");
    }
    if (n > std::numeric_limits<std::size_t>::max() / 2) {
        throw std::invalid_argument("set size is too large for OT mask vector");
    }

    const std::uint32_t threads_u32 = checked_u32(std::max<std::size_t>(1, opts.tp_pmt.threads), "thread count");
    const std::string endpoint = "localhost:" + std::to_string(opts.ot_port);

    WallTimer stage_timer;
    std::exception_ptr p2_error;
    std::exception_ptr q_error;
    std::atomic<std::uint64_t> p2_wire_bytes{0};
    std::vector<Element> output;

    std::thread p2_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            PRNG prng(sysRandomSeed());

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

            std::vector<Element> masks(2 * n);
            for (std::size_t i = 0; i < n; ++i) {
                masks[2 * i] = random_msgs[i][0] ^ x2[i];
                masks[2 * i + 1] = random_msgs[i][1] ^ ZeroBlock;
            }
            coproto::sync_wait(chl.send(masks));
            coproto::sync_wait(chl.flush());

            p2_wire_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            p2_error = std::current_exception();
        }
    });

    std::thread q_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            PRNG prng(sysRandomSeed());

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

            std::vector<Element> masks;
            coproto::sync_wait(chl.recvResize(masks));
            if (masks.size() != 2 * n) {
                throw std::runtime_error("OT mask payload has the wrong size");
            }

            std::vector<Element> local_output;
            local_output.reserve(n);
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t choice = membership[i] ? 1 : 0;
                const Element value = selected_random_msgs[i] ^ masks[2 * i + choice];
                if (choice == 0) {
                    local_output.push_back(value);
                }
            }
            output = std::move(local_output);

            coproto::sync_wait(chl.flush());
            coproto::sync_wait(chl.close());
        } catch (...) {
            q_error = std::current_exception();
        }
    });

    p2_thread.join();
    q_thread.join();

    if (p2_error) {
        std::rethrow_exception(p2_error);
    }
    if (q_error) {
        std::rethrow_exception(q_error);
    }

    append_stage(result, "3. F_OT P2/Q chosen-message OT", stage_timer.elapsed(), p2_wire_bytes.load());
    return output;
}

}  // namespace

TPPSDResult TP_PSD(
    const std::vector<Element>& x1,
    const std::vector<Element>& x2,
    const TPPSDOptions& opts
) {
    if (x1.size() != x2.size()) {
        throw std::invalid_argument("TP-PSD requires |X1| = |X2| = n");
    }

    TPPSDResult result;
    const WallTimer total_timer;

    TPMTResult pmt = TP_PMT(x1, x2, opts.tp_pmt);
    result.pmt_matches = pmt.matches;
    result.total_bytes += pmt.total_bytes;
    result.stages.insert(result.stages.end(), pmt.stages.begin(), pmt.stages.end());

    result.output = run_p2_q_ot_for_psd(x2, pmt.membership, opts, result);
    result.total_seconds = total_timer.elapsed();
    return result;
}

}  // namespace tp_pmt
