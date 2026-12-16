#pragma once

// Links between game machines over UDP: one socket, any number of links, each with a reliable
// ordered channel and an unreliable one, a keyed MAC on every datagram, round trips and loss, and
// a session clock shared over the links. No game code: an app gives its own magic and protocol
// number and decides what its messages mean, who connects to whom, and who keeps the clock.
//
//   net::Node n;
//   n.open(port, {.magic = 0x4E43414F, .protocol = 1, .secret = lobby_secret});
//   n.set_accepting(true);                     // a host: a peer's hello opens a link
//   net::LinkId h = n.connect({address});      // a guest; then n.sync_clock_to(h)
//   n.start();                                 // its own thread (or call n.update() often)
//   n.send(link, net::Channel::Reliable, bytes);
//   while (auto e = n.next_event()) ...        // Connected, Lost, Refused, Message
//   n.session_ms();                            // the clock every machine shares
//
// Connecting: the side that connects sends Hello to each of the peer's candidate addresses
// every 250 ms; the other answers the first that reaches it with Welcome, and its address
// becomes the link's. Behind two NATs both sides must send at once: the accepting side calls
// punch() with the connecting side's candidates, which sends Punch datagrams that open its
// own NAT's mapping towards them (UDP hole punching).
//
// Keys: a Hello and a Refuse carry a MAC keyed by SHA-256 of the session's secret, so a
// machine without the secret can open nothing. Each link's datagrams carry a MAC keyed by
// SHA-256 of the secret and both sides' random nonces (exchanged in Hello and Welcome). The
// MAC is HMAC-SHA-256 cut to 8 bytes: it keeps out datagrams from anyone who has not seen
// the link's first two, and corrupted ones.
//
// Datagrams (little endian), at most kMaxDatagram bytes:
//   u32 magic, u16 protocol, u8 type, u32 to (the receiver's id for the link; 0 in Hello, Punch)
//   Hello   u32 from (the sender's id for the link), u8[16] nonce, u32 token     MAC (hello key)
//   Welcome u32 from, u8[16] nonce                                              MAC (link key)
//   Data    u16 packet number, u16 ack (the next reliable number expected: every lower one
//           arrived), u8 flags, [flags & 1: f64 ping time], [flags & 2: f64 echoed ping time,
//           f64 the responder's session time, f32 ms the responder held it], u8 n reliable,
//           {u16 number, u16 length, bytes}, u8 n unreliable, {u16 length, bytes}  MAC (link key)
//   Bye     (nothing)                                                           MAC (link key)
//   Refuse  u8 reason (1: another protocol), u16 the refuser's protocol         MAC (hello key)
//   Punch   (nothing; no MAC: it only opens a NAT mapping and is ignored)
// Its public address: ask_public_address() sends a STUN Binding request (RFC 5389) from the
// node's own socket, so the answer is the mapping the node's NAT gives its links, the address
// to hand peers (with its LAN addresses) as candidates. A STUN answer from that server is the
// only datagram without our magic that is read.
// A datagram with another magic is not ours and is dropped; so is one whose MAC fails. A Hello
// with another protocol gets Refuse. A Data datagram from a new address with a good MAC moves
// the link there (a NAT that changed its mapping).
//
// Reliable messages are numbered per link and direction; unacknowledged ones are sent again
// after 1.5 round trips (60 ms to 1 s), at most kWindow in flight, delivered once and in order.
// Unreliable ones go once, in the next datagram.
//
// The clock: every link pings every second (every 100 ms for its first 8), the answer carrying
// the responder's session time. A node synced to a link keeps the offset of the sample with the
// least round trip among the last 32 (the most symmetric, so the best estimate); its session
// time is its own clock plus that offset, stepped when it first locks or is more than 100 ms
// off, otherwise slewed at 5 ms a second, and never going back. A node synced to no link has
// its own clock as the session's.

#include "base/bytes.h"
#include "net/socket.h"

#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace gt3r::net {

using LinkId = u32; // nonzero; 0 = none

enum class Channel : u8 { Unreliable = 0, Reliable = 1 };

constexpr size_t kMaxDatagram = 1200;
constexpr size_t kMaxMessage = 1100; // one message's bytes at most
constexpr size_t kWindow = 64;       // reliable messages in flight on a link

struct NodeConfig {
    u32 magic = 0;      // the app's, first in every datagram
    u16 protocol = 1;   // the app's wire version: a peer with another is refused
    std::string secret; // shared by the session's members (from the lobby); in every key
    double timeout_ms = 10000;  // a link that hears nothing this long is lost
    double connect_ms = 10000;  // a connect that gets no Welcome this long fails
    double punch_ms = 5000;     // punch() keeps sending this long
    // The node's own clock in ms (default now_ms). Tests give each node its own.
    std::function<double()> clock;
    // Tests: what the node's outgoing datagrams go through (0: nothing). Lost at random with
    // `sim_loss`'s probability, held `sim_latency_ms` plus up to `sim_jitter_ms`.
    double sim_loss = 0, sim_latency_ms = 0, sim_jitter_ms = 0;
    u32 sim_seed = 1;
};

struct NetEvent {
    enum class Kind {
        Connected, // a link opened: ours (connect) or a peer's hello (accepting)
        Lost,      // a link closed: `reason` ("left", "timed out", "couldn't connect")
        Refused,   // the peer refused our hello: `reason`, `protocol` the peer's
        Message,   // `data` arrived on `channel`
    };
    Kind kind = Kind::Message;
    LinkId link = 0;
    Channel channel = Channel::Unreliable;
    Bytes data;
    std::string reason;
    u32 token = 0;     // Connected: the hello's token (the connecting side's, for the app)
    u16 protocol = 0;  // Refused
};

struct LinkInfo {
    bool open = false;
    bool connecting = false; // waiting for Welcome
    Address address;         // where the peer is (connecting: unset)
    u32 token = 0;
    double rtt_ms = 0;       // smoothed round trip
    double rtt_min_ms = 0;   // the least among the clock's samples
    double offset_ms = 0;    // the peer's session time less our clock, as the best sample has it
    double loss = 0;         // the share of the peer's datagrams that never came, lately
    size_t reliable_waiting = 0; // ours not yet acknowledged
    u64 bytes_sent = 0, bytes_received = 0, datagrams_sent = 0, datagrams_received = 0;
};

class Node {
public:
    Node() = default;
    ~Node();
    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    // Binds `port` on every interface (0: any free one).
    bool open(u16 port, const NodeConfig& config, std::string* error = nullptr);
    void close(); // stops the thread, says Bye on every link, closes the socket
    bool is_open() const;
    u16 local_port() const;

    // The session's secret from now on (a lobby's, learned after the node opened): links opened
    // before keep the keys they have.
    void set_secret(const std::string& secret);
    // A peer's hello opens a link (a host). Off by default.
    void set_accepting(bool accepting);
    // Starts a link to a peer at one of `candidates`; `token` travels in the hello (an app's
    // seat or ticket). The link opens with Connected, or fails with Lost or Refused.
    LinkId connect(const std::vector<Address>& candidates, u32 token = 0);
    // More addresses for a link still connecting (a relay's, once the first went unanswered a
    // while): its hellos go to them too. False when there is no such link connecting.
    bool add_candidates(LinkId link, const std::vector<Address>& candidates);
    // Opens our NAT towards a peer that will connect to us from one of `candidates`.
    void punch(const std::vector<Address>& candidates);
    // Our address as `server` (a STUN server) sees it, asked from our socket every 250 ms until
    // it answers, for up to `for_ms`. public_address() has it from then on (none until).
    void ask_public_address(const Address& server, double for_ms = 3000);
    std::optional<Address> public_address() const;
    // Ends a link: Bye to the peer (sent three times), no event here.
    void disconnect(LinkId link);

    // Queues a message (false: no such open link, or too long). Unreliable messages for a
    // link still connecting are dropped; reliable ones wait for it to open.
    bool send(LinkId link, Channel channel, ByteSpan data);

    std::optional<NetEvent> next_event();
    std::optional<LinkInfo> info(LinkId link) const;
    std::vector<LinkId> links() const; // open and connecting

    // The session clock follows this link's peer (0: our own clock is the session's). If the
    // link is lost the clock keeps the offset it had.
    void sync_clock_to(LinkId link);
    double session_ms();
    bool clock_locked() const; // synced to a link that has given a sample (or synced to none)

    // Receives, answers, sends what is due, times out. The thread calls it every millisecond;
    // without start(), call it often (each frame at least).
    void update();
    void start();
    void stop();

private:
    struct Out {
        u16 number = 0;
        Bytes data;
        double sent = -1; // last sent (our clock); -1: not yet
    };
    struct Sample {
        double rtt, offset;
    };
    struct Link {
        LinkId id = 0, peer = 0;
        bool connecting = false, open = false, initiator = false;
        std::vector<Address> candidates;
        Address address;
        std::array<u8, 16> nonce{}, peer_nonce{};
        std::array<u8, 32> key{};
        u32 token = 0;
        double started = 0, last_heard = 0, next_hello = 0, next_ping = 0;
        int pings = 0;
        u16 next_number = 0, expect = 0;
        std::deque<Out> out;
        std::map<u16, Bytes> early;
        bool ack_due = false;
        std::vector<Bytes> unreliable;
        u16 packet = 0;
        // Loss: the peer's packet numbers.
        bool heard_packet = false;
        u16 last_packet = 0;
        double expected = 0, arrived = 0, loss = 0;
        // A ping of the peer's to answer in our next datagram.
        bool pong_due = false;
        double pong_echo = 0, pong_heard = 0;
        // The clock.
        std::deque<Sample> samples;
        double rtt = 0;
        u64 bytes_sent = 0, bytes_received = 0, datagrams_sent = 0, datagrams_received = 0;
    };
    struct Delayed {
        double at;
        Address to;
        Bytes data;
    };

    double now() const;
    LinkId new_id();
    Link* find(LinkId id);
    const Link* find(LinkId id) const;
    void receive(const Address& from, ByteSpan d, double t);
    void on_hello(const Address& from, ByteSpan d, double t);
    void on_welcome(Link& l, const Address& from, ByteSpan d, double t);
    void on_data(Link& l, const Address& from, ByteSpan d, double t);
    void flush(Link& l, double t);
    void send_raw(const Address& to, Bytes data, double t);
    void send_welcome(Link& l, double t);
    void send_bye(Link& l, double t);
    void lose(Link& l, const std::string& reason);
    void push(NetEvent e);
    void add_sample(Link& l, double rtt, double offset);
    double best_offset(const Link& l) const;
    void slew(double t);
    double session_locked(double t);
    void header(Bytes& b, u8 type, u32 to) const;
    void seal(Bytes& b, const std::array<u8, 32>& key) const;
    bool sealed(ByteSpan d, const std::array<u8, 32>& key) const;

    mutable std::mutex mu_;
    UdpSocket socket_;
    NodeConfig config_;
    std::array<u8, 32> hello_key_{};
    bool accepting_ = false;
    std::map<LinkId, Link> links_;
    std::deque<NetEvent> events_;
    struct Punching {
        std::vector<Address> to;
        double until = 0, next = 0;
    };
    std::vector<Punching> punching_;
    struct Stun {
        Address server;
        std::array<u8, 12> transaction{};
        double until = 0, next = 0;
    } stun_;
    std::optional<Address> public_;
    bool on_stun(const Address& from, ByteSpan d);
    std::deque<Delayed> delayed_;
    std::mt19937 rng_{1};
    std::mt19937 sim_rng_{1};
    // The clock.
    LinkId clock_link_ = 0;
    bool locked_ = false;
    double applied_ = 0, last_slew_ = 0, last_session_ = -1e300;

    std::thread thread_;
    std::atomic<bool> running_{false};
};

// HMAC-SHA-256 (RFC 2104), whole.
std::array<u8, 32> hmac_sha256(ByteSpan key, ByteSpan data);

} // namespace gt3r::net
