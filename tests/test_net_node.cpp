// net::Node over loopback: two nodes in one process, each on its own simulated clock, the
// network's loss, latency and jitter simulated by the senders.

#include "net/node.h"
#include "test_framework.h"

#include <cmath>
#include <string>

using namespace gt3r;
using namespace gt3r::net;

namespace {

double g_t = 0; // ms; both nodes' clocks run from it

constexpr u32 kMagic = 0x54534554; // "TEST"

NodeConfig config(double skew = 0, double loss = 0, double latency = 0, double jitter = 0, u32 seed = 1) {
    NodeConfig c;
    c.magic = kMagic;
    c.protocol = 3;
    c.secret = "lobby-1234";
    c.clock = [skew] { return g_t + skew; };
    c.sim_loss = loss;
    c.sim_latency_ms = latency;
    c.sim_jitter_ms = jitter;
    c.sim_seed = seed;
    return c;
}

Address loopback(const Node& n) {
    Address a;
    resolve("127.0.0.1", n.local_port(), a);
    return a;
}

void run(Node& a, Node& b, double ms) {
    for (double end = g_t + ms; g_t < end; g_t += 1) {
        a.update();
        b.update();
    }
}

struct Pair {
    Node host, guest;
    LinkId at_host = 0, at_guest = 0;
    std::vector<NetEvent> host_events, guest_events;

    bool open(const NodeConfig& h, const NodeConfig& g, u32 token = 7) {
        if (!host.open(0, h) || !guest.open(0, g)) return false;
        host.set_accepting(true);
        at_guest = guest.connect({loopback(host)}, token);
        for (int i = 0; i < 5000 && (!at_host || !guest.info(at_guest) || !guest.info(at_guest)->open); ++i) {
            run(host, guest, 1);
            drain();
        }
        return at_host != 0 && guest.info(at_guest) && guest.info(at_guest)->open;
    }
    void drain() {
        while (auto e = host.next_event()) {
            if (e->kind == NetEvent::Kind::Connected) at_host = e->link;
            host_events.push_back(std::move(*e));
        }
        while (auto e = guest.next_event()) guest_events.push_back(std::move(*e));
    }
    void step(double ms) {
        run(host, guest, ms);
        drain();
    }
};

Bytes number_bytes(int i) {
    std::string s = "message " + std::to_string(i);
    return Bytes(s.begin(), s.end());
}

int reliable_in_order(const std::vector<NetEvent>& events, int count) {
    int next = 0;
    for (const NetEvent& e : events) {
        if (e.kind != NetEvent::Kind::Message || e.channel != Channel::Reliable) continue;
        if (e.data != number_bytes(next)) return -1;
        ++next;
    }
    return next == count ? count : -2 - next;
}

} // namespace

TEST(net_node_connects_with_token) {
    Pair p;
    CHECK(p.open(config(), config(), 42));
    bool got = false;
    for (auto& e : p.host_events)
        if (e.kind == NetEvent::Kind::Connected) got = e.token == 42;
    CHECK(got);
    bool guest_got = false;
    for (auto& e : p.guest_events)
        if (e.kind == NetEvent::Kind::Connected) guest_got = e.link == p.at_guest;
    CHECK(guest_got);
}

TEST(net_node_reliable_in_order_through_loss) {
    // A quarter of every datagram lost each way, 40 ms with 20 ms of jitter (so they reorder).
    Pair p;
    CHECK(p.open(config(0, 0.25, 40, 20, 3), config(0, 0.25, 40, 20, 4)));
    constexpr int kCount = 300;
    for (int i = 0; i < kCount; ++i) {
        p.guest.send(p.at_guest, Channel::Reliable, number_bytes(i));
        p.host.send(p.at_host, Channel::Reliable, number_bytes(i));
        if (i % 10 == 0) p.step(5);
    }
    p.step(8000);
    CHECK(reliable_in_order(p.host_events, kCount) == kCount);
    CHECK(reliable_in_order(p.guest_events, kCount) == kCount);
    CHECK(p.guest.info(p.at_guest)->reliable_waiting == 0);
    CHECK(p.host.info(p.at_host)->loss > 0.1);
}

TEST(net_node_unreliable_arrives) {
    Pair p;
    CHECK(p.open(config(), config()));
    for (int i = 0; i < 100; ++i) {
        p.guest.send(p.at_guest, Channel::Unreliable, number_bytes(i));
        p.step(1);
    }
    p.step(10);
    int got = 0;
    for (auto& e : p.host_events) got += e.kind == NetEvent::Kind::Message && e.channel == Channel::Unreliable;
    CHECK(got == 100);
    // Too long for one datagram: refused.
    CHECK(!p.guest.send(p.at_guest, Channel::Unreliable, Bytes(kMaxMessage + 1)));
    CHECK(p.guest.send(p.at_guest, Channel::Reliable, Bytes(kMaxMessage, 0xAB)));
    p.step(20);
    CHECK(p.host_events.back().data.size() == kMaxMessage);
}

TEST(net_node_session_clock) {
    // The guest's clock runs 12345.6 ms ahead of the host's, 30 ms each way: its session time
    // comes to the host's.
    {
        Pair p;
        CHECK(p.open(config(0, 0, 30), config(12345.6, 0, 30)));
        p.guest.sync_clock_to(p.at_guest);
        CHECK(!p.guest.clock_locked());
        p.step(1000);
        CHECK(p.guest.clock_locked());
        double err = p.guest.session_ms() - p.host.session_ms();
        std::printf("  session clock, a steady link: off by %.2f ms (least rtt %.1f)\n", err,
                    p.guest.info(p.at_guest)->rtt_min_ms);
        CHECK(std::abs(err) < 1.5);
        CHECK(std::abs(p.guest.info(p.at_guest)->rtt_min_ms - 60) < 3);
    }
    // With up to 10 ms of jitter each way and 5% lost, the sample with the least round trip is
    // the most symmetric one: within a few ms. It never goes back, and keeps step.
    Pair p;
    CHECK(p.open(config(0, 0.05, 30, 10, 5), config(12345.6, 0.05, 30, 10, 6)));
    p.guest.sync_clock_to(p.at_guest);
    p.step(3000);
    double err = p.guest.session_ms() - p.host.session_ms();
    std::printf("  session clock, 10 ms of jitter: off by %.2f ms after 3 s (rtt %.1f ms, least %.1f)\n", err,
                p.guest.info(p.at_guest)->rtt_ms, p.guest.info(p.at_guest)->rtt_min_ms);
    CHECK(std::abs(err) < 6);
    double last = p.guest.session_ms(), worst = 0;
    for (int i = 0; i < 20000; i += 10) {
        p.step(10);
        double s = p.guest.session_ms();
        CHECK(s >= last);
        last = s;
        worst = std::max(worst, std::abs(s - p.host.session_ms()));
    }
    std::printf("  session clock, 10 ms of jitter: at most %.2f ms off over the next 20 s\n", worst);
    CHECK(worst < 6);
    // The link gone, it keeps its offset.
    p.host.close();
    p.step(12000);
    CHECK(std::abs(p.guest.session_ms() - g_t) < 6);
}

TEST(net_node_refuses_another_protocol) {
    Pair p;
    NodeConfig older = config();
    older.protocol = 2;
    CHECK(!p.open(config(), older));
    bool refused = false;
    for (auto& e : p.guest_events)
        if (e.kind == NetEvent::Kind::Refused) refused = e.protocol == 3 && e.reason == "protocol";
    CHECK(refused);
    CHECK(p.at_host == 0);
}

TEST(net_node_wrong_secret_never_connects) {
    Pair p;
    NodeConfig other = config();
    other.secret = "another lobby";
    other.connect_ms = 2000;
    CHECK(!p.open(config(), other));
    p.step(100);
    bool failed = false;
    for (auto& e : p.guest_events)
        if (e.kind == NetEvent::Kind::Lost) failed = e.reason == "couldn't connect";
    CHECK(failed);
    CHECK(p.at_host == 0);
}

TEST(net_node_ignores_garbage) {
    Pair p;
    CHECK(p.open(config(), config()));
    UdpSocket s;
    CHECK(s.open(0));
    std::mt19937 rng(9);
    Address host = loopback(p.host);
    for (int i = 0; i < 2000; ++i) {
        Bytes b(rng() % 80);
        for (auto& v : b) v = u8(rng());
        if (i % 2 && b.size() >= 11) { // ours by its magic, its link id real: only the MAC stops it
            std::memcpy(b.data(), &kMagic, 4);
            b[4] = 3, b[5] = 0;
            b[6] = u8(1 + rng() % 6);
            std::memcpy(b.data() + 7, &p.at_host, 4);
        }
        s.send_to(host, b);
    }
    size_t before = p.host_events.size();
    p.step(50);
    for (size_t i = before; i < p.host_events.size(); ++i) CHECK(p.host_events[i].kind != NetEvent::Kind::Lost);
    CHECK(p.host.info(p.at_host)->open);
}

TEST(net_node_bye_and_timeout) {
    {
        Pair p;
        CHECK(p.open(config(), config()));
        p.guest.disconnect(p.at_guest);
        p.step(20);
        CHECK(!p.host_events.empty() && p.host_events.back().kind == NetEvent::Kind::Lost &&
              p.host_events.back().reason == "left");
        CHECK(!p.host.info(p.at_host));
    }
    {
        Pair p;
        NodeConfig h = config();
        h.timeout_ms = 3000;
        CHECK(p.open(h, config()));
        // The guest stops: nothing more from it.
        for (int i = 0; i < 3500; ++i, g_t += 1) p.host.update();
        p.drain();
        CHECK(!p.host_events.empty() && p.host_events.back().kind == NetEvent::Kind::Lost &&
              p.host_events.back().reason == "timed out");
    }
}

TEST(net_node_hmac) {
    // RFC 4231 test case 2.
    std::string key = "Jefe", data = "what do ya want for nothing?";
    auto mac = hmac_sha256({reinterpret_cast<const u8*>(key.data()), key.size()},
                           {reinterpret_cast<const u8*>(data.data()), data.size()});
    const u8 want[8] = {0x5b, 0xdc, 0xc1, 0x46, 0xbf, 0x60, 0x75, 0x4e};
    CHECK(std::memcmp(mac.data(), want, 8) == 0);
}

TEST(net_node_public_address_by_stun) {
    // A STUN server on loopback answering a Binding request with the address it came from (XOR-MAPPED-ADDRESS),
    // after a datagram of garbage and an answer to another transaction.
    UdpSocket server;
    CHECK(server.open(0));
    Address at;
    resolve("127.0.0.1", server.local_port(), at);
    Node n;
    CHECK(n.open(0, config()));
    n.ask_public_address(at);
    CHECK(!n.public_address());
    bool answered = false;
    for (int i = 0; i < 2000 && !n.public_address(); ++i, g_t += 1) {
        n.update();
        Address from;
        u8 buf[512];
        const size_t got = server.recv_from(from, buf, sizeof buf);
        if (got != 20 || answered) continue;
        CHECK(buf[0] == 0 && buf[1] == 1 && buf[4] == 0x21 && buf[5] == 0x12 && buf[6] == 0xA4 && buf[7] == 0x42);
        u8 v4[16];
        from.ip16(v4);
        const u16 port = from.port();
        const auto reply = [&](bool right) {
            Bytes b{0x01, 0x01, 0x00, 12, 0x21, 0x12, 0xA4, 0x42};
            for (int k = 0; k < 12; ++k) b.push_back(right ? buf[8 + k] : u8(buf[8 + k] ^ 0xFF));
            b.insert(b.end(), {0x00, 0x20, 0x00, 8, 0x00, 0x01, u8((port >> 8) ^ 0x21), u8((port & 255) ^ 0x12)});
            b.insert(b.end(), {u8(v4[12] ^ 0x21), u8(v4[13] ^ 0x12), u8(v4[14] ^ 0xA4), u8(v4[15] ^ 0x42)});
            server.send_to(from, b);
        };
        server.send_to(from, Bytes{1, 2, 3});
        reply(false);
        n.update();
        CHECK(!n.public_address());
        reply(true);
        answered = true;
    }
    const auto mine = n.public_address();
    CHECK(mine.has_value());
    if (mine) {
        CHECK(mine->port() == n.local_port());
        CHECK(mine->to_string() == "127.0.0.1:" + std::to_string(n.local_port()));
    }
}

TEST(net_node_secret_set_after_open) {
    // Both opened with a placeholder, then given the lobby's: they link; one left on the placeholder never does.
    NodeConfig c = config();
    c.secret = "before";
    Pair p;
    p.host.open(0, c), p.guest.open(0, c);
    p.host.set_secret("lobby-ABC123"), p.guest.set_secret("lobby-ABC123");
    p.host.set_accepting(true);
    p.at_guest = p.guest.connect({loopback(p.host)});
    for (int i = 0; i < 2000 && !p.at_host; ++i) run(p.host, p.guest, 1), p.drain();
    CHECK(p.at_host != 0);
    Node other;
    other.open(0, c);
    const LinkId l = other.connect({loopback(p.host)});
    for (int i = 0; i < 1500; ++i) run(p.host, other, 1);
    CHECK(!other.info(l) || !other.info(l)->open);
}

TEST(net_node_candidates_added_while_connecting) {
    // A connect to an address no one answers, then the right one added: it links there.
    Node host, guest;
    CHECK(host.open(0, config()) && guest.open(0, config()));
    host.set_accepting(true);
    Address nowhere;
    resolve("127.0.0.1", 9, nowhere); // (discard: nothing answers)
    const LinkId l = guest.connect({nowhere});
    run(host, guest, 600);
    CHECK(guest.info(l) && guest.info(l)->connecting);
    CHECK(guest.add_candidates(l, {loopback(host)}));
    for (int i = 0; i < 2000 && !(guest.info(l) && guest.info(l)->open); ++i) run(host, guest, 1);
    CHECK(guest.info(l) && guest.info(l)->open);
    CHECK(!guest.add_candidates(l, {nowhere})); // (open: no more)
}
