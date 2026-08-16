#include "tp_psymd.h"

#include "tp_pmt.h"

#include "MShuffle.h"
#include "ShareCorrelationGen.h"

#include <coproto/Socket/AsioSocket.h>
#include <coproto/coproto.h>
#include <cryptoTools/Common/Aligned.h>
#include <libOTe/Base/BaseOT.h>
#include <libOTe/TwoChooseOne/SoftSpokenOT/SoftSpokenShOtExt.h>
#include <sodium.h>

#include "Defines.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <future>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace tp_pmt {
namespace {

constexpr std::size_t kQPublicKeyBytes = crypto_box_PUBLICKEYBYTES;
constexpr std::size_t kQSecretKeyBytes = crypto_box_SECRETKEYBYTES;
constexpr std::size_t kSealedBoxOverhead = crypto_box_SEALBYTES;
constexpr std::size_t kShuffleParties = 2;

struct SharedProduct {
    std::vector<Element> owner_share;
    std::vector<Element> other_share;
    double seconds = 0.0;
    std::uint64_t bytes = 0;
};

struct SecureTransferResult {
    std::vector<Byte> plaintext;
    std::uint64_t bytes = 0;
};

struct QKeyPair {
    std::array<Byte, kQPublicKeyBytes> pk{};
    std::array<Byte, kQSecretKeyBytes> sk{};
};

bool packed_bit(const PackedBits& bits, std::size_t index, std::size_t bit_count) {
    if (index >= bit_count || bits.size() != (bit_count + 7) / 8) {
        throw std::out_of_range("invalid packed-bit access");
    }
    return ((bits[index / 8] >> (index % 8)) & 1U) != 0;
}

Element bit_to_block(bool value) {
    return oc::toBlock(0, static_cast<std::uint64_t>(value));
}

bool block_equal(const Element& lhs, const Element& rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(Element)) == 0;
}

std::string stage_detail(const std::string& name) {
    const std::size_t separator = name.find(". ");
    return separator == std::string::npos ? name : name.substr(separator + 2);
}

void append_mqss_stages(
    TPPSymDResult& result,
    const std::string& direction,
    const MqSsPmtResult& mqss
) {
    for (const auto& stage : mqss.stages) {
        append_stage(
            result,
            "1. mq-ssPMT " + direction + " / " + stage_detail(stage.name),
            stage.seconds,
            stage.bytes
        );
    }
}

SharedProduct run_shared_product_ot(
    const std::vector<Element>& owner_elements,
    const std::vector<std::uint8_t>& owner_keep_share,
    const std::vector<std::uint8_t>& other_keep_share,
    const std::string& endpoint,
    std::size_t threads
) {
    const std::size_t n = owner_elements.size();
    if (owner_keep_share.size() != n || other_keep_share.size() != n) {
        throw std::invalid_argument("shared-product OT received inconsistent vector sizes");
    }

    SharedProduct product;
    product.owner_share.resize(n);
    product.other_share.resize(n);

    const std::uint32_t threads_u32 = checked_u32(std::max<std::size_t>(1, threads), "thread count");
    const WallTimer timer;
    std::exception_ptr sender_error;
    std::exception_ptr receiver_error;
    std::atomic<std::uint64_t> wire_bytes{0};

    std::thread sender_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            PRNG prng(sysRandomSeed());

            oc::SoftSpokenShOtSender<> sender;
            sender.init(fieldBits, true, threads_u32);

            const std::size_t num_base_ots = sender.baseOtCount();
            oc::AlignedVector<Element> base_messages(num_base_ots);
            BitVector base_choices(num_base_ots);
            base_choices.randomize(prng);

            oc::DefaultBaseOT base_ot;
            coproto::sync_wait(base_ot.receive(base_choices, base_messages, prng, chl));
            sender.setBaseOts(base_messages, base_choices);

            oc::AlignedVector<std::array<Element, 2>> random_messages(n);
            coproto::sync_wait(sender.send(random_messages, prng, chl));

            std::vector<Element> masks(2 * n);
            for (std::size_t i = 0; i < n; ++i) {
                const Element s = prng.get<Element>();
                const Element message0 = s;
                const Element message1 = s ^ owner_elements[i];
                masks[2 * i] = random_messages[i][0] ^ message0;
                masks[2 * i + 1] = random_messages[i][1] ^ message1;
                product.owner_share[i] = s ^ (owner_keep_share[i] ? owner_elements[i] : ZeroBlock);
            }

            coproto::sync_wait(chl.send(masks));
            coproto::sync_wait(chl.flush());
            wire_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            sender_error = std::current_exception();
        }
    });

    std::thread receiver_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            PRNG prng(sysRandomSeed());

            BitVector choices(n);
            for (std::size_t i = 0; i < n; ++i) {
                choices[i] = other_keep_share[i] != 0;
            }

            oc::SoftSpokenShOtReceiver<> receiver;
            receiver.init(fieldBits, true, threads_u32);

            const std::size_t num_base_ots = receiver.baseOtCount();
            oc::AlignedVector<std::array<Element, 2>> base_messages(num_base_ots);

            oc::DefaultBaseOT base_ot;
            coproto::sync_wait(base_ot.send(base_messages, prng, chl));
            receiver.setBaseOts(base_messages);

            oc::AlignedVector<Element> selected_random_messages(n);
            coproto::sync_wait(receiver.receive(choices, selected_random_messages, prng, chl));

            std::vector<Element> masks;
            coproto::sync_wait(chl.recvResize(masks));
            if (masks.size() != 2 * n) {
                throw std::runtime_error("shared-product OT mask payload has the wrong size");
            }

            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t choice = other_keep_share[i] ? 1 : 0;
                product.other_share[i] = selected_random_messages[i] ^ masks[2 * i + choice];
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

    product.seconds = timer.elapsed();
    product.bytes = wire_bytes.load();
    return product;
}

void recompute_shuffle_delta(ShareCorrelation& correlation) {
    correlation.mdelta.assign(correlation.mNumElements, ZeroBlock);
    for (std::size_t i = 0; i + 1 < correlation.mNumParties; ++i) {
        for (std::size_t j = 0; j < correlation.mNumElements; ++j) {
            correlation.mdelta[j] ^= correlation.ma[i][j];
        }
    }
    for (std::size_t i = 0; i + 1 < correlation.mNumParties; ++i) {
        permute(correlation.mPi[i], correlation.mdelta);
        for (std::size_t j = 0; j < correlation.mNumElements; ++j) {
            correlation.mdelta[j] ^= correlation.maprime[i][j];
        }
    }
    permute(correlation.mPi.back(), correlation.mdelta);
    for (std::size_t i = 0; i + 1 < correlation.mNumParties; ++i) {
        for (std::size_t j = 0; j < correlation.mNumElements; ++j) {
            correlation.mdelta[j] ^= correlation.mb[i][j];
        }
    }
}

std::uint64_t sample_below(PRNG& prng, std::uint64_t bound) {
    if (bound == 0) {
        throw std::invalid_argument("permutation sampling bound must be positive");
    }
    const std::uint64_t rejection_threshold = static_cast<std::uint64_t>(-bound) % bound;
    std::uint64_t value = 0;
    do {
        value = prng.get<std::uint64_t>();
    } while (value < rejection_threshold);
    return value % bound;
}

void replace_with_secure_permutations(ShareCorrelation& correlation) {
    PRNG prng(sysRandomSeed());
    for (auto& permutation : correlation.mPi) {
        std::iota(permutation.begin(), permutation.end(), 0U);
        for (std::size_t i = permutation.size(); i > 1; --i) {
            const std::size_t j = static_cast<std::size_t>(sample_below(prng, i));
            std::swap(permutation[i - 1], permutation[j]);
        }
    }
    recompute_shuffle_delta(correlation);
}

void install_shuffle_correlation(
    MShuffleParty& party,
    const ShareCorrelation& correlation,
    std::size_t party_index
) {
    party.mPi = correlation.mPi.at(party_index);
    if (party_index != 0) {
        party.ma = correlation.ma.at(party_index - 1);
    }
    if (party_index + 1 != correlation.mNumParties) {
        party.maprime = correlation.maprime.at(party_index);
        party.mb = correlation.mb.at(party_index);
    } else {
        party.mdelta = correlation.mdelta;
    }
}

std::uint64_t run_two_column_shuffle(
    std::vector<Element>& p1_values,
    std::vector<Element>& p2_values,
    std::vector<Element>& p1_keeps,
    std::vector<Element>& p2_keeps,
    ShareCorrelation& value_correlation,
    ShareCorrelation& keep_correlation,
    std::uint16_t port
) {
    const std::size_t rows = p1_values.size();
    if (p2_values.size() != rows || p1_keeps.size() != rows || p2_keeps.size() != rows) {
        throw std::invalid_argument("shuffle columns have inconsistent lengths");
    }

    MShuffleParty p1_value_party(0, kShuffleParties, checked_u32(rows, "shuffle row count"));
    MShuffleParty p2_value_party(1, kShuffleParties, checked_u32(rows, "shuffle row count"));
    MShuffleParty p1_keep_party(0, kShuffleParties, checked_u32(rows, "shuffle row count"));
    MShuffleParty p2_keep_party(1, kShuffleParties, checked_u32(rows, "shuffle row count"));
    install_shuffle_correlation(p1_value_party, value_correlation, 0);
    install_shuffle_correlation(p2_value_party, value_correlation, 1);
    install_shuffle_correlation(p1_keep_party, keep_correlation, 0);
    install_shuffle_correlation(p2_keep_party, keep_correlation, 1);

    const std::string endpoint = "localhost:" + std::to_string(port);
    std::exception_ptr p1_error;
    std::exception_ptr p2_error;
    std::atomic<std::uint64_t> wire_bytes{0};

    std::thread p1_thread([&]() {
        try {
            std::vector<Socket> channels;
            channels.emplace_back(coproto::asioConnect(endpoint, true));
            coproto::sync_wait(p1_value_party.run(channels, p1_values));
            coproto::sync_wait(p1_keep_party.run(channels, p1_keeps));
            coproto::sync_wait(channels[0].flush());
            wire_bytes.store(static_cast<std::uint64_t>(
                channels[0].bytesSent() + channels[0].bytesReceived()));
            coproto::sync_wait(channels[0].close());
        } catch (...) {
            p1_error = std::current_exception();
        }
    });

    std::thread p2_thread([&]() {
        try {
            std::vector<Socket> channels;
            channels.emplace_back(coproto::asioConnect(endpoint, false));
            coproto::sync_wait(p2_value_party.run(channels, p2_values));
            coproto::sync_wait(p2_keep_party.run(channels, p2_keeps));
            coproto::sync_wait(channels[0].flush());
            coproto::sync_wait(channels[0].close());
        } catch (...) {
            p2_error = std::current_exception();
        }
    });

    p1_thread.join();
    p2_thread.join();
    if (p1_error) {
        std::rethrow_exception(p1_error);
    }
    if (p2_error) {
        std::rethrow_exception(p2_error);
    }
    return wire_bytes.load();
}

QKeyPair generate_q_keys() {
    QKeyPair keys;
    if (crypto_box_keypair(keys.pk.data(), keys.sk.data()) != 0) {
        throw std::runtime_error("crypto_box_keypair failed");
    }
    return keys;
}

std::vector<Byte> serialize_share_columns(
    const std::vector<Element>& values,
    const std::vector<Element>& keeps
) {
    if (values.size() != keeps.size()) {
        throw std::invalid_argument("share columns have inconsistent lengths");
    }
    if (values.size() > std::numeric_limits<std::size_t>::max() / (2 * sizeof(Element))) {
        throw std::overflow_error("share payload size overflow");
    }

    std::vector<Byte> payload(2 * values.size() * sizeof(Element));
    const std::size_t column_bytes = values.size() * sizeof(Element);
    if (column_bytes != 0) {
        std::memcpy(payload.data(), values.data(), column_bytes);
        std::memcpy(payload.data() + column_bytes, keeps.data(), column_bytes);
    }
    return payload;
}

std::vector<Byte> seal_for_q(const std::vector<Byte>& plaintext, const QKeyPair& q_keys) {
    std::vector<Byte> ciphertext(plaintext.size() + kSealedBoxOverhead);
    if (crypto_box_seal(
            ciphertext.data(),
            plaintext.data(),
            static_cast<unsigned long long>(plaintext.size()),
            q_keys.pk.data()) != 0) {
        throw std::runtime_error("crypto_box_seal failed");
    }
    return ciphertext;
}

std::vector<Byte> open_at_q(const std::vector<Byte>& ciphertext, const QKeyPair& q_keys) {
    if (ciphertext.size() < kSealedBoxOverhead) {
        throw std::runtime_error("sealed share payload is too short");
    }
    std::vector<Byte> plaintext(ciphertext.size() - kSealedBoxOverhead);
    if (crypto_box_seal_open(
            plaintext.data(),
            ciphertext.data(),
            static_cast<unsigned long long>(ciphertext.size()),
            q_keys.pk.data(),
            q_keys.sk.data()) != 0) {
        throw std::runtime_error("crypto_box_seal_open failed");
    }
    return plaintext;
}

SecureTransferResult securely_transfer_to_q(
    const std::vector<Byte>& plaintext,
    const QKeyPair& q_keys,
    std::uint16_t port
) {
    const std::string endpoint = "localhost:" + std::to_string(port);
    SecureTransferResult result;
    std::exception_ptr party_error;
    std::exception_ptr q_error;
    std::atomic<std::uint64_t> wire_bytes{0};

    std::thread party_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            std::array<Byte, kQPublicKeyBytes> q_public_key{};
            coproto::sync_wait(chl.recv(q_public_key));

            QKeyPair party_view;
            party_view.pk = q_public_key;
            const std::vector<Byte> ciphertext = seal_for_q(plaintext, party_view);
            coproto::sync_wait(chl.send(ciphertext));
            coproto::sync_wait(chl.flush());
            wire_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            party_error = std::current_exception();
        }
    });

    std::thread q_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            coproto::sync_wait(chl.send(q_keys.pk));
            std::vector<Byte> ciphertext;
            coproto::sync_wait(chl.recvResize(ciphertext));
            result.plaintext = open_at_q(ciphertext, q_keys);
            coproto::sync_wait(chl.flush());
            coproto::sync_wait(chl.close());
        } catch (...) {
            q_error = std::current_exception();
        }
    });

    party_thread.join();
    q_thread.join();
    if (party_error) {
        std::rethrow_exception(party_error);
    }
    if (q_error) {
        std::rethrow_exception(q_error);
    }

    result.bytes = wire_bytes.load();
    return result;
}

void deserialize_share_columns(
    const std::vector<Byte>& payload,
    std::size_t rows,
    std::vector<Element>* values,
    std::vector<Element>* keeps
) {
    if (rows > std::numeric_limits<std::size_t>::max() / (2 * sizeof(Element))) {
        throw std::overflow_error("decrypted shuffled-share payload size overflow");
    }
    const std::size_t column_bytes = rows * sizeof(Element);
    if (payload.size() != 2 * column_bytes) {
        throw std::runtime_error("decrypted shuffled-share payload has the wrong size");
    }
    values->resize(rows);
    keeps->resize(rows);
    if (column_bytes != 0) {
        std::memcpy(values->data(), payload.data(), column_bytes);
        std::memcpy(keeps->data(), payload.data() + column_bytes, column_bytes);
    }
}

}  // namespace

TPPSymDResult TP_PSymD(
    const std::vector<Element>& x1,
    const std::vector<Element>& x2,
    const TPPSymDOptions& opts
) {
    if (x1.size() != x2.size()) {
        throw std::invalid_argument("TP-PSymD requires |X1| = |X2| = n");
    }
    if (x1.empty()) {
        throw std::invalid_argument("TP-PSymD requires a non-empty set");
    }
    if (x1.size() > std::numeric_limits<std::size_t>::max() / 2) {
        throw std::invalid_argument("TP-PSymD set size is too large");
    }
    if (opts.q_share_base_port == std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("Q share base port must leave room for two channels");
    }

    const std::array<std::uint16_t, 5> ports{
        opts.mqss_pmt.mqss_pmt_port,
        opts.ot_port,
        opts.shuffle_port,
        opts.q_share_base_port,
        static_cast<std::uint16_t>(opts.q_share_base_port + 1)
    };
    for (std::size_t i = 0; i < ports.size(); ++i) {
        for (std::size_t j = i + 1; j < ports.size(); ++j) {
            if (ports[i] == ports[j]) {
                throw std::invalid_argument("TP-PSymD requires distinct mq-ssPMT, OT, shuffle, and Q ports");
            }
        }
    }

    const std::array<std::string, 4> triple_paths{
        opts.mqss_pmt.p1_triple_path,
        opts.mqss_pmt.p2_triple_path,
        opts.reverse_sender_triple_path,
        opts.reverse_receiver_triple_path
    };
    const bool has_any_triple_path = std::any_of(
        triple_paths.begin(), triple_paths.end(), [](const std::string& path) { return !path.empty(); });
    const bool has_all_triple_paths = std::all_of(
        triple_paths.begin(), triple_paths.end(), [](const std::string& path) { return !path.empty(); });
    if (has_any_triple_path && !has_all_triple_paths) {
        throw std::invalid_argument(
            "TP-PSymD requires either four distinct triple files or no triple files (functional fake-triple mode)");
    }
    if (has_all_triple_paths) {
        for (std::size_t i = 0; i < triple_paths.size(); ++i) {
            for (std::size_t j = i + 1; j < triple_paths.size(); ++j) {
                if (triple_paths[i] == triple_paths[j]) {
                    throw std::invalid_argument("TP-PSymD must not reuse a Beaver triple file");
                }
            }
        }
    }

    const std::size_t n = x1.size();
    const std::size_t rows = 2 * n;
    TPPSymDResult result;
    const WallTimer total_timer;

    MqSsPmtResult x2_in_x1 = MQ_SS_PMT(x1, x2, opts.mqss_pmt);
    append_mqss_stages(result, "X1 -> X2", x2_in_x1);

    TPMTOptions reverse_mqss = opts.mqss_pmt;
    reverse_mqss.p1_triple_path = opts.reverse_sender_triple_path;
    reverse_mqss.p2_triple_path = opts.reverse_receiver_triple_path;

    MqSsPmtResult x1_in_x2 = MQ_SS_PMT(x2, x1, reverse_mqss);
    append_mqss_stages(result, "X2 -> X1", x1_in_x2);

    std::vector<std::uint8_t> p1_keep_x1(n);
    std::vector<std::uint8_t> p2_keep_x1(n);
    std::vector<std::uint8_t> p1_keep_x2(n);
    std::vector<std::uint8_t> p2_keep_x2(n);
    for (std::size_t i = 0; i < n; ++i) {
        p1_keep_x2[i] = static_cast<std::uint8_t>(
            packed_bit(x2_in_x1.sender_share, i, n) ^ true);
        p2_keep_x2[i] = static_cast<std::uint8_t>(
            packed_bit(x2_in_x1.receiver_share, i, n));

        p1_keep_x1[i] = static_cast<std::uint8_t>(
            packed_bit(x1_in_x2.receiver_share, i, n) ^ true);
        p2_keep_x1[i] = static_cast<std::uint8_t>(
            packed_bit(x1_in_x2.sender_share, i, n));
    }

    const std::string ot_endpoint = "localhost:" + std::to_string(opts.ot_port);
    SharedProduct x1_product = run_shared_product_ot(
        x1, p1_keep_x1, p2_keep_x1, ot_endpoint, opts.mqss_pmt.threads);
    append_stage(result, "2a. F_OT shared selection for X1", x1_product.seconds, x1_product.bytes);

    SharedProduct x2_product = run_shared_product_ot(
        x2, p2_keep_x2, p1_keep_x2, ot_endpoint, opts.mqss_pmt.threads);
    append_stage(result, "2b. F_OT shared selection for X2", x2_product.seconds, x2_product.bytes);

    std::vector<Element> p1_values(rows);
    std::vector<Element> p2_values(rows);
    std::vector<Element> p1_keeps(rows);
    std::vector<Element> p2_keeps(rows);
    for (std::size_t i = 0; i < n; ++i) {
        p1_values[i] = x1_product.owner_share[i];
        p2_values[i] = x1_product.other_share[i];
        p1_keeps[i] = bit_to_block(p1_keep_x1[i] != 0);
        p2_keeps[i] = bit_to_block(p2_keep_x1[i] != 0);

        p1_values[n + i] = x2_product.other_share[i];
        p2_values[n + i] = x2_product.owner_share[i];
        p1_keeps[n + i] = bit_to_block(p1_keep_x2[i] != 0);
        p2_keeps[n + i] = bit_to_block(p2_keep_x2[i] != 0);
    }

    WallTimer stage_timer;
    ShareCorrelation value_correlation(kShuffleParties, checked_u32(rows, "shuffle row count"));
    ShareCorrelation keep_correlation(kShuffleParties, checked_u32(rows, "shuffle row count"));
    value_correlation.generate();
    keep_correlation.generate();
    replace_with_secure_permutations(value_correlation);
    // Preserve row binding without reusing a one-time mask across the two columns.
    keep_correlation.mPi = value_correlation.mPi;
    recompute_shuffle_delta(keep_correlation);
    append_stage(result, "3a. F_shuffle correlated randomness (offline)", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    const std::uint64_t shuffle_bytes = run_two_column_shuffle(
        p1_values,
        p2_values,
        p1_keeps,
        p2_keeps,
        value_correlation,
        keep_correlation,
        opts.shuffle_port);
    append_stage(result, "3b. F_shuffle online (value + keep columns)", stage_timer.elapsed(), shuffle_bytes);

    stage_timer = WallTimer();
    const QKeyPair q_keys = generate_q_keys();
    const std::vector<Byte> p1_payload = serialize_share_columns(p1_values, p1_keeps);
    const std::vector<Byte> p2_payload = serialize_share_columns(p2_values, p2_keeps);

    auto p1_future = std::async(std::launch::async, [&]() {
        return securely_transfer_to_q(p1_payload, q_keys, opts.q_share_base_port);
    });
    auto p2_future = std::async(std::launch::async, [&]() {
        return securely_transfer_to_q(
            p2_payload,
            q_keys,
            static_cast<std::uint16_t>(opts.q_share_base_port + 1));
    });
    SecureTransferResult p1_at_q = p1_future.get();
    SecureTransferResult p2_at_q = p2_future.get();
    append_stage(
        result,
        "4a. sealed shuffled shares P1/P2 -> Q",
        stage_timer.elapsed(),
        p1_at_q.bytes + p2_at_q.bytes);

    stage_timer = WallTimer();
    std::vector<Element> q_p1_values;
    std::vector<Element> q_p1_keeps;
    std::vector<Element> q_p2_values;
    std::vector<Element> q_p2_keeps;
    deserialize_share_columns(p1_at_q.plaintext, rows, &q_p1_values, &q_p1_keeps);
    deserialize_share_columns(p2_at_q.plaintext, rows, &q_p2_values, &q_p2_keeps);

    result.output.reserve(rows);
    const Element one = bit_to_block(true);
    for (std::size_t i = 0; i < rows; ++i) {
        const Element keep = q_p1_keeps[i] ^ q_p2_keeps[i];
        if (block_equal(keep, one)) {
            result.output.push_back(q_p1_values[i] ^ q_p2_values[i]);
        } else if (!block_equal(keep, ZeroBlock)) {
            throw std::runtime_error("Q reconstructed a non-bit keep value after shuffle");
        }
    }
    append_stage(result, "4b. Q reconstruction and filtering", stage_timer.elapsed(), 0);

    result.total_seconds = total_timer.elapsed();
    return result;
}

}  // namespace tp_pmt
