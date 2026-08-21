#include "tp_pmt.h"

#include "mqssPMT.h"

#include <sodium.h>

#include <coproto/Socket/AsioSocket.h>
#include <coproto/coproto.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <exception>
#include <future>
#include <limits>
#include <stdexcept>
#include <thread>
#include <utility>

namespace tp_pmt {
namespace {

constexpr std::size_t kQPublicKeyBytes = crypto_box_PUBLICKEYBYTES;
constexpr std::size_t kQSecretKeyBytes = crypto_box_SECRETKEYBYTES;
constexpr std::size_t kSealedBoxOverhead = crypto_box_SEALBYTES;
constexpr std::uint64_t kLengthHeaderBytes = 8;

struct QKeyPair {
    std::array<Byte, kQPublicKeyBytes> pk{};
    std::array<Byte, kQSecretKeyBytes> sk{};
};

struct TransferResult {
    std::vector<Byte> payload;
    std::uint64_t wire_bytes = 0;
};

[[noreturn]] void fail_errno(const std::string& what) {
    throw std::runtime_error(what + ": " + std::strerror(errno));
}

std::size_t packed_size(std::size_t bits) {
    return (bits + 7) / 8;
}

Byte last_byte_mask(std::size_t bits) {
    const std::size_t rem = bits % 8;
    if (rem == 0) {
        return 0xffU;
    }
    return static_cast<Byte>((1U << rem) - 1U);
}

void mask_unused_bits(PackedBits& bits, std::size_t bit_count) {
    if (!bits.empty()) {
        bits.back() &= last_byte_mask(bit_count);
    }
}

bool get_bit(const PackedBits& bits, std::size_t index) {
    return ((bits[index / 8] >> (index % 8)) & 1U) != 0;
}

unsigned popcount_byte(Byte value) {
    return static_cast<unsigned>(__builtin_popcount(static_cast<unsigned>(value)));
}

std::size_t count_ones(const PackedBits& bits, std::size_t bit_count) {
    std::size_t total = 0;
    for (std::size_t i = 0; i < bits.size(); ++i) {
        Byte value = bits[i];
        if (i + 1 == bits.size()) {
            value &= last_byte_mask(bit_count);
        }
        total += popcount_byte(value);
    }
    return total;
}

std::vector<std::uint8_t> unpack_bits(const PackedBits& bits, std::size_t bit_count) {
    std::vector<std::uint8_t> out(bit_count, 0);
    for (std::size_t i = 0; i < bit_count; ++i) {
        out[i] = static_cast<std::uint8_t>(get_bit(bits, i));
    }
    return out;
}

PackedBits bitvector_to_packed_bits(const BitVector& in, std::size_t bit_count) {
    if (in.size() != bit_count) {
        throw std::runtime_error("mq-ssPMT returned a BitVector with the wrong length");
    }

    PackedBits out(packed_size(bit_count), 0);
    if (!out.empty()) {
        std::memcpy(out.data(), in.data(), out.size());
        mask_unused_bits(out, bit_count);
    }
    return out;
}

template <typename Fn>
void parallel_for(std::size_t n, std::size_t requested_threads, Fn fn) {
    if (n == 0) {
        return;
    }

    const std::size_t threads = std::max<std::size_t>(1, std::min<std::size_t>(requested_threads, n));
    const std::size_t block_size = (n + threads - 1) / threads;
    std::vector<std::thread> workers;
    workers.reserve(threads);

    for (std::size_t t = 0; t < threads; ++t) {
        const std::size_t begin = t * block_size;
        const std::size_t end = std::min(n, begin + block_size);
        if (begin >= end) {
            break;
        }
        workers.emplace_back([begin, end, &fn]() {
            for (std::size_t i = begin; i < end; ++i) {
                fn(i);
            }
        });
    }

    for (auto& worker : workers) {
        worker.join();
    }
}

std::array<Byte, 8> encode_u64_be(std::uint64_t value) {
    std::array<Byte, 8> out{};
    for (int i = 7; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = static_cast<Byte>(value & 0xffU);
        value >>= 8U;
    }
    return out;
}

std::uint64_t decode_u64_be(const std::array<Byte, 8>& bytes) {
    std::uint64_t value = 0;
    for (Byte b : bytes) {
        value = (value << 8U) | static_cast<std::uint64_t>(b);
    }
    return value;
}

void send_all(int fd, const void* data, std::size_t len) {
    const auto* ptr = static_cast<const Byte*>(data);
    while (len > 0) {
#ifdef MSG_NOSIGNAL
        const int flags = MSG_NOSIGNAL;
#else
        const int flags = 0;
#endif
        const ssize_t sent = ::send(fd, ptr, len, flags);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            fail_errno("send");
        }
        if (sent == 0) {
            throw std::runtime_error("send returned 0");
        }
        ptr += static_cast<std::size_t>(sent);
        len -= static_cast<std::size_t>(sent);
    }
}

void recv_all(int fd, void* data, std::size_t len) {
    auto* ptr = static_cast<Byte*>(data);
    while (len > 0) {
        const ssize_t got = ::recv(fd, ptr, len, 0);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            fail_errno("recv");
        }
        if (got == 0) {
            throw std::runtime_error("connection closed while receiving");
        }
        ptr += static_cast<std::size_t>(got);
        len -= static_cast<std::size_t>(got);
    }
}

void close_fd(int fd) {
    if (fd >= 0) {
        ::close(fd);
    }
}

int connect_loopback(std::uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        fail_errno("socket");
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        const int saved = errno;
        close_fd(fd);
        errno = saved;
        fail_errno("connect");
    }
    return fd;
}

void send_packet(int fd, const std::vector<Byte>& payload) {
    const auto size_be = encode_u64_be(static_cast<std::uint64_t>(payload.size()));
    send_all(fd, size_be.data(), size_be.size());
    if (!payload.empty()) {
        send_all(fd, payload.data(), payload.size());
    }
}

std::vector<Byte> recv_packet(int fd) {
    std::array<Byte, 8> size_be{};
    recv_all(fd, size_be.data(), size_be.size());
    const std::uint64_t size = decode_u64_be(size_be);
    if (size > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        throw std::runtime_error("incoming packet is too large for this platform");
    }

    std::vector<Byte> payload(static_cast<std::size_t>(size));
    if (!payload.empty()) {
        recv_all(fd, payload.data(), payload.size());
    }
    return payload;
}

TransferResult transfer_bytes_loopback(const std::vector<Byte>& payload) {
    std::promise<std::uint16_t> port_promise;
    std::promise<std::vector<Byte>> payload_promise;
    auto port_future = port_promise.get_future();
    auto payload_future = payload_promise.get_future();

    std::thread server([&port_promise, &payload_promise]() {
        int srv = -1;
        int client = -1;
        bool port_ready = false;
        try {
            srv = ::socket(AF_INET, SOCK_STREAM, 0);
            if (srv < 0) {
                fail_errno("socket");
            }
            int reuse = 1;
            if (::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) != 0) {
                fail_errno("setsockopt");
            }

            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = 0;
            if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
                fail_errno("bind");
            }
            if (::listen(srv, 1) != 0) {
                fail_errno("listen");
            }

            socklen_t addr_len = sizeof(addr);
            if (::getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &addr_len) != 0) {
                fail_errno("getsockname");
            }
            port_ready = true;
            port_promise.set_value(ntohs(addr.sin_port));

            client = ::accept(srv, nullptr, nullptr);
            if (client < 0) {
                fail_errno("accept");
            }
            std::vector<Byte> received = recv_packet(client);
            close_fd(client);
            close_fd(srv);
            payload_promise.set_value(std::move(received));
        } catch (...) {
            close_fd(client);
            close_fd(srv);
            if (!port_ready) {
                port_promise.set_exception(std::current_exception());
            }
            payload_promise.set_exception(std::current_exception());
        }
    });

    const std::uint16_t port = port_future.get();
    const int fd = connect_loopback(port);
    try {
        send_packet(fd, payload);
        ::shutdown(fd, SHUT_WR);
        close_fd(fd);
    } catch (...) {
        close_fd(fd);
        server.join();
        throw;
    }

    try {
        TransferResult result;
        result.payload = payload_future.get();
        result.wire_bytes = kLengthHeaderBytes + static_cast<std::uint64_t>(payload.size());
        server.join();
        return result;
    } catch (...) {
        server.join();
        throw;
    }
}

TransferResult transfer_bytes(const std::vector<Byte>& payload, bool loopback_tcp) {
    if (loopback_tcp) {
        return transfer_bytes_loopback(payload);
    }
    return TransferResult{payload, kLengthHeaderBytes + static_cast<std::uint64_t>(payload.size())};
}

std::vector<Byte> array_to_vector(const Byte* data, std::size_t size) {
    return std::vector<Byte>(data, data + size);
}

std::vector<Element> lowmc_encrypt_indices(std::size_t n, LowMC& cipher, std::size_t threads) {
    std::vector<Element> ct(n);
    parallel_for(n, threads, [&](std::size_t i) {
        mblock tmp = static_cast<std::uint64_t>(i);
        cipher.encrypt(tmp);
        bitsetToBlock(tmp, ct[i]);
    });
    return ct;
}

std::vector<Element> build_sender_okvs(
    std::vector<Element>& sender_set,
    std::vector<Element>& ciphertexts
) {
    Baxos baxos;
    baxos.init(sender_set.size(), binSize, w, ssp, volePSI::PaxosParam::GF128, ZeroBlock);
    std::vector<Element> okvs(baxos.size());
    PRNG prng(sysRandomSeed());
    baxos.solve<Element>(sender_set, ciphertexts, okvs, &prng, 1);
    return okvs;
}

MqSsPmtResult run_concrete_mqssPMT(
    const std::vector<Element>& x1,
    const std::vector<Element>& x2,
    const TPMTOptions& opts,
    TPMTResult& result
) {
    const std::size_t n = x2.size();
    const std::uint32_t n_u32 = checked_u32(n, "set size");
    const std::uint32_t threads_u32 = checked_u32(std::max<std::size_t>(1, opts.threads), "thread count");

    WallTimer stage_timer;
    PRNG prng(sysRandomSeed());
    LowMC p1_cipher(prng.get<u64>());
    LowMC p2_public_cipher(0);
    append_stage(result, "1a. mq-ssPMT LowMC setup", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    std::vector<Element> ciphertexts = lowmc_encrypt_indices(n, p1_cipher, opts.threads);
    append_stage(result, "1b. mq-ssPMT LowMC Enc(0..n-1)", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    std::vector<Element> sender_set = x1;
    std::vector<Element> okvs = build_sender_okvs(sender_set, ciphertexts);
    append_stage(result, "1c. mq-ssPMT Baxos OKVS encode", stage_timer.elapsed(), 0);

    stage_timer = WallTimer();
    BitVector p1_out;
    BitVector p2_out;
    std::exception_ptr p1_error;
    std::exception_ptr p2_error;
    std::atomic<std::uint64_t> p1_wire_bytes{0};
    const std::string endpoint = "localhost:" + std::to_string(opts.mqss_pmt_port);

    std::vector<Element> receiver_set = x2;
    std::thread p1_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, true);
            mqssPMTSend(n_u32, p1_cipher, p1_out, okvs, chl, threads_u32, opts.p1_triple_path);
            coproto::sync_wait(chl.flush());
            p1_wire_bytes.store(static_cast<std::uint64_t>(chl.bytesSent() + chl.bytesReceived()));
            coproto::sync_wait(chl.close());
        } catch (...) {
            p1_error = std::current_exception();
        }
    });

    std::thread p2_thread([&]() {
        try {
            Socket chl = coproto::asioConnect(endpoint, false);
            mqssPMTRecv(receiver_set, p2_public_cipher, p2_out, chl, threads_u32, opts.p2_triple_path);
            coproto::sync_wait(chl.flush());
            coproto::sync_wait(chl.close());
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

    append_stage(result, "1d. concrete mq-ssPMT online", stage_timer.elapsed(), p1_wire_bytes.load());

    MqSsPmtResult shares;
    shares.bit_count = n;
    shares.sender_share = bitvector_to_packed_bits(p1_out, n);
    shares.receiver_share = bitvector_to_packed_bits(p2_out, n);
    return shares;
}

QKeyPair q_keygen() {
    QKeyPair key_pair;
    if (crypto_box_keypair(key_pair.pk.data(), key_pair.sk.data()) != 0) {
        throw std::runtime_error("crypto_box_keypair failed");
    }
    return key_pair;
}

std::vector<Byte> sealed_box_encrypt(const PackedBits& plaintext, const std::array<Byte, kQPublicKeyBytes>& q_pk) {
    std::vector<Byte> ciphertext(plaintext.size() + kSealedBoxOverhead);
    if (crypto_box_seal(ciphertext.data(), plaintext.data(), plaintext.size(), q_pk.data()) != 0) {
        throw std::runtime_error("crypto_box_seal failed");
    }
    return ciphertext;
}

PackedBits sealed_box_decrypt(
    const std::vector<Byte>& ciphertext,
    const std::array<Byte, kQPublicKeyBytes>& q_pk,
    const std::array<Byte, kQSecretKeyBytes>& q_sk
) {
    if (ciphertext.size() < kSealedBoxOverhead) {
        throw std::runtime_error("sealed-box ciphertext is too short");
    }
    PackedBits plaintext(ciphertext.size() - kSealedBoxOverhead);
    if (crypto_box_seal_open(
            plaintext.data(),
            ciphertext.data(),
            ciphertext.size(),
            q_pk.data(),
            q_sk.data()) != 0) {
        throw std::runtime_error("crypto_box_seal_open failed");
    }
    return plaintext;
}

PackedBits private_channel_3pc_reconstruct(
    const PackedBits& p1_share,
    const PackedBits& p2_share,
    std::size_t bit_count,
    const TPMTOptions& opts,
    TPMTResult& result
) {
    WallTimer stage_timer;
    QKeyPair q_keys = q_keygen();

    std::uint64_t stage_bytes = 0;
    const auto q_pk_payload = array_to_vector(q_keys.pk.data(), q_keys.pk.size());
    const TransferResult p1_pk = transfer_bytes(q_pk_payload, opts.loopback_tcp);
    const TransferResult p2_pk = transfer_bytes(q_pk_payload, opts.loopback_tcp);
    stage_bytes += p1_pk.wire_bytes + p2_pk.wire_bytes;
    append_stage(result, "2a. F_3PC Q keygen + pk distribution", stage_timer.elapsed(), stage_bytes);

    if (p1_pk.payload.size() != kQPublicKeyBytes || p2_pk.payload.size() != kQPublicKeyBytes) {
        throw std::runtime_error("invalid Q public key transfer");
    }
    std::array<Byte, kQPublicKeyBytes> p1_view_q_pk{};
    std::array<Byte, kQPublicKeyBytes> p2_view_q_pk{};
    std::copy(p1_pk.payload.begin(), p1_pk.payload.end(), p1_view_q_pk.begin());
    std::copy(p2_pk.payload.begin(), p2_pk.payload.end(), p2_view_q_pk.begin());

    stage_timer = WallTimer();
    const std::vector<Byte> p1_ciphertext = sealed_box_encrypt(p1_share, p1_view_q_pk);
    const std::vector<Byte> p2_ciphertext = sealed_box_encrypt(p2_share, p2_view_q_pk);
    const TransferResult q_from_p1 = transfer_bytes(p1_ciphertext, opts.loopback_tcp);
    const TransferResult q_from_p2 = transfer_bytes(p2_ciphertext, opts.loopback_tcp);
    append_stage(
        result,
        "2b. F_3PC sealed shares P1/P2 -> Q",
        stage_timer.elapsed(),
        q_from_p1.wire_bytes + q_from_p2.wire_bytes
    );

    stage_timer = WallTimer();
    PackedBits q_p1_share = sealed_box_decrypt(q_from_p1.payload, q_keys.pk, q_keys.sk);
    PackedBits q_p2_share = sealed_box_decrypt(q_from_p2.payload, q_keys.pk, q_keys.sk);
    if (q_p1_share.size() != q_p2_share.size() || q_p1_share.size() != packed_size(bit_count)) {
        throw std::runtime_error("decrypted share sizes do not match");
    }

    PackedBits reconstructed(q_p1_share.size(), 0);
    for (std::size_t i = 0; i < reconstructed.size(); ++i) {
        reconstructed[i] = q_p1_share[i] ^ q_p2_share[i];
    }
    mask_unused_bits(reconstructed, bit_count);
    append_stage(result, "2c. F_3PC Q decrypt + XOR reconstruction", stage_timer.elapsed(), 0);
    return reconstructed;
}

}  // namespace

MqSsPmtResult MQ_SS_PMT(
    const std::vector<Element>& sender_set,
    const std::vector<Element>& receiver_set,
    const TPMTOptions& opts
) {
    if (sender_set.size() != receiver_set.size()) {
        throw std::invalid_argument("mq-ssPMT requires equal sender and receiver set sizes");
    }

    TPMTResult accounting;
    MqSsPmtResult shares = run_concrete_mqssPMT(sender_set, receiver_set, opts, accounting);
    shares.stages = std::move(accounting.stages);
    shares.total_bytes = accounting.total_bytes;
    return shares;
}

TPMTResult TP_PMT(
    const std::vector<Element>& x1,
    const std::vector<Element>& x2,
    const TPMTOptions& opts
) {
    if (x1.size() != x2.size()) {
        throw std::invalid_argument("TP-PMT requires |X1| = |X2| = n");
    }

    TPMTResult result;
    const WallTimer total_timer;

    MqSsPmtResult shares = MQ_SS_PMT(x1, x2, opts);
    result.stages.insert(result.stages.end(), shares.stages.begin(), shares.stages.end());
    result.total_bytes += shares.total_bytes;
    PackedBits reconstructed = private_channel_3pc_reconstruct(
        shares.sender_share,
        shares.receiver_share,
        shares.bit_count,
        opts,
        result
    );

    result.matches = count_ones(reconstructed, shares.bit_count);
    result.membership = unpack_bits(reconstructed, shares.bit_count);
    result.total_seconds = total_timer.elapsed();
    return result;
}

}  // namespace tp_pmt
