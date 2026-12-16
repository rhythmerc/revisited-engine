#include "net/node.h"

#include "base/sha256.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace gt3r::net {

namespace {

enum Type : u8 { kHello = 1, kWelcome = 2, kData = 3, kBye = 4, kRefuse = 5, kPunch = 6 };
constexpr size_t kHeader = 4 + 2 + 1 + 4;
constexpr size_t kTag = 8;
constexpr u8 kPing = 1, kPong = 2;
constexpr double kHelloEvery = 250;
constexpr double kPunchEvery = 100;
constexpr int kFastPings = 8;
constexpr size_t kClockSamples = 32;
constexpr size_t kMaxEarly = 512;
constexpr double kStepMs = 100;     // a clock this far off is stepped, not slewed
constexpr double kSlewRate = 0.005; // ms of correction per ms

void put8(Bytes& b, u8 v) { b.push_back(v); }
void put16(Bytes& b, u16 v) { put8(b, u8(v)), put8(b, u8(v >> 8)); }
void put32(Bytes& b, u32 v) { put16(b, u16(v)), put16(b, u16(v >> 16)); }
void put_f64(Bytes& b, double v) {
    u64 u;
    std::memcpy(&u, &v, 8);
    put32(b, u32(u)), put32(b, u32(u >> 32));
}
void put_f32(Bytes& b, float v) {
    u32 u;
    std::memcpy(&u, &v, 4);
    put32(b, u);
}
void put(Bytes& b, ByteSpan s) { b.insert(b.end(), s.begin(), s.end()); }

// Reads a datagram's fields in order; a read past its end throws FormatError.
struct Cursor {
    ByteSpan d;
    size_t at = 0;
    u8 u8_() {
        if (at >= d.size()) throw FormatError("short datagram");
        return d[at++];
    }
    u16 u16_() { u16 v = rd16(d, at); at += 2; return v; }
    u32 u32_() { u32 v = rd32(d, at); at += 4; return v; }
    double f64_() { u64 u = rd64(d, at); at += 8; double v; std::memcpy(&v, &u, 8); return v; }
    float f32_() { u32 u = rd32(d, at); at += 4; float v; std::memcpy(&v, &u, 4); return v; }
    ByteSpan bytes(size_t n) {
        if (n > d.size() - at) throw FormatError("short datagram");
        ByteSpan s = d.subspan(at, n);
        at += n;
        return s;
    }
};

bool before(u16 a, u16 b) { return s16(u16(a - b)) < 0; }

NetEvent message(LinkId link, Channel channel, Bytes data) {
    NetEvent e;
    e.link = link;
    e.channel = channel;
    e.data = std::move(data);
    return e;
}

std::array<u8, 32> derive(const char* label, const std::string& secret, ByteSpan a = {}, ByteSpan b = {}) {
    Sha256 h;
    h.update({reinterpret_cast<const u8*>(label), std::strlen(label) + 1});
    h.update({reinterpret_cast<const u8*>(secret.data()), secret.size()});
    u8 zero = 0;
    h.update({&zero, 1});
    h.update(a);
    h.update(b);
    return h.finish();
}

template <typename T>
void fill_random(T& out) {
    std::random_device rd;
    for (auto& v : out) v = u8(rd());
}

} // namespace

std::array<u8, 32> hmac_sha256(ByteSpan key, ByteSpan data) {
    std::array<u8, 64> k{};
    if (key.size() > 64) {
        auto h = sha256(key);
        std::copy(h.begin(), h.end(), k.begin());
    } else {
        std::copy(key.begin(), key.end(), k.begin());
    }
    std::array<u8, 64> ipad, opad;
    for (int i = 0; i < 64; ++i) ipad[i] = k[i] ^ 0x36, opad[i] = k[i] ^ 0x5c;
    Sha256 inner;
    inner.update(ipad);
    inner.update(data);
    auto ih = inner.finish();
    Sha256 outer;
    outer.update(opad);
    outer.update(ih);
    return outer.finish();
}

Node::~Node() { close(); }

double Node::now() const { return config_.clock ? config_.clock() : now_ms(); }

bool Node::open(u16 port, const NodeConfig& config, std::string* error) {
    close();
    std::lock_guard lock(mu_);
    config_ = config;
    if (!socket_.open(port, error)) return false;
    socket_.set_buffers(1 << 20);
    hello_key_ = derive("revisited-net hello", config_.secret);
    std::random_device rd;
    rng_.seed(rd());
    sim_rng_.seed(config_.sim_seed);
    links_.clear();
    events_.clear();
    punching_.clear();
    delayed_.clear();
    accepting_ = false;
    clock_link_ = 0;
    locked_ = false;
    last_session_ = -std::numeric_limits<double>::infinity();
    return true;
}

void Node::close() {
    stop();
    std::lock_guard lock(mu_);
    if (!socket_.is_open()) return;
    double t = now();
    for (auto& [id, l] : links_)
        if (l.open) send_bye(l, t);
    delayed_.clear();
    links_.clear();
    socket_.close();
}

bool Node::is_open() const {
    std::lock_guard lock(mu_);
    return socket_.is_open();
}

u16 Node::local_port() const {
    std::lock_guard lock(mu_);
    return socket_.local_port();
}

void Node::set_accepting(bool accepting) {
    std::lock_guard lock(mu_);
    accepting_ = accepting;
}

LinkId Node::new_id() {
    for (;;) {
        LinkId id = LinkId(rng_());
        if (id != 0 && !links_.count(id)) return id;
    }
}

Node::Link* Node::find(LinkId id) {
    auto it = links_.find(id);
    return it == links_.end() ? nullptr : &it->second;
}

const Node::Link* Node::find(LinkId id) const {
    auto it = links_.find(id);
    return it == links_.end() ? nullptr : &it->second;
}

LinkId Node::connect(const std::vector<Address>& candidates, u32 token) {
    std::lock_guard lock(mu_);
    if (!socket_.is_open() || candidates.empty()) return 0;
    double t = now();
    Link l;
    l.id = new_id();
    l.connecting = true;
    l.initiator = true;
    l.candidates = candidates;
    l.token = token;
    l.started = t;
    l.next_hello = t;
    fill_random(l.nonce);
    LinkId id = l.id;
    links_.emplace(id, std::move(l));
    return id;
}

bool Node::add_candidates(LinkId link, const std::vector<Address>& candidates) {
    std::lock_guard lock(mu_);
    Link* l = find(link);
    if (!l || !l->connecting) return false;
    for (const Address& a : candidates)
        if (std::find(l->candidates.begin(), l->candidates.end(), a) == l->candidates.end()) l->candidates.push_back(a);
    l->next_hello = now(); // (at once)
    return true;
}

void Node::punch(const std::vector<Address>& candidates) {
    std::lock_guard lock(mu_);
    double t = now();
    punching_.push_back({candidates, t + config_.punch_ms, t});
}

void Node::disconnect(LinkId link) {
    std::lock_guard lock(mu_);
    Link* l = find(link);
    if (!l) return;
    if (l->open) send_bye(*l, now());
    links_.erase(link); // a clock synced to it keeps its last offset
}

bool Node::send(LinkId link, Channel channel, ByteSpan data) {
    std::lock_guard lock(mu_);
    Link* l = find(link);
    if (!l || data.size() > kMaxMessage) return false;
    if (channel == Channel::Reliable) {
        l->out.push_back({l->next_number++, Bytes(data.begin(), data.end()), -1});
    } else if (l->open) {
        l->unreliable.emplace_back(data.begin(), data.end());
    }
    return true;
}

std::optional<NetEvent> Node::next_event() {
    std::lock_guard lock(mu_);
    if (events_.empty()) return std::nullopt;
    NetEvent e = std::move(events_.front());
    events_.pop_front();
    return e;
}

std::optional<LinkInfo> Node::info(LinkId link) const {
    std::lock_guard lock(mu_);
    const Link* l = find(link);
    if (!l) return std::nullopt;
    LinkInfo i;
    i.open = l->open;
    i.connecting = l->connecting;
    i.address = l->address;
    i.token = l->token;
    i.rtt_ms = l->rtt;
    if (!l->samples.empty()) {
        i.rtt_min_ms = std::min_element(l->samples.begin(), l->samples.end(),
                                        [](const Sample& a, const Sample& b) { return a.rtt < b.rtt; })->rtt;
        i.offset_ms = best_offset(*l);
    }
    i.loss = l->loss;
    i.reliable_waiting = l->out.size();
    i.bytes_sent = l->bytes_sent;
    i.bytes_received = l->bytes_received;
    i.datagrams_sent = l->datagrams_sent;
    i.datagrams_received = l->datagrams_received;
    return i;
}

std::vector<LinkId> Node::links() const {
    std::lock_guard lock(mu_);
    std::vector<LinkId> out;
    for (auto& [id, l] : links_) out.push_back(id);
    return out;
}

void Node::sync_clock_to(LinkId link) {
    std::lock_guard lock(mu_);
    clock_link_ = link;
    locked_ = false;
    last_session_ = -std::numeric_limits<double>::infinity();
}

double Node::session_ms() {
    std::lock_guard lock(mu_);
    double t = now();
    slew(t);
    return session_locked(t);
}

bool Node::clock_locked() const {
    std::lock_guard lock(mu_);
    return clock_link_ == 0 || locked_;
}

double Node::best_offset(const Link& l) const {
    const Sample* best = nullptr;
    for (const Sample& s : l.samples)
        if (!best || s.rtt < best->rtt) best = &s;
    return best ? best->offset : 0;
}

void Node::slew(double t) {
    const Link* l = clock_link_ ? find(clock_link_) : nullptr;
    if (!l || l->samples.empty()) return;
    double target = best_offset(*l);
    if (!locked_ || std::abs(target - applied_) > kStepMs) {
        applied_ = target;
        locked_ = true;
        last_slew_ = t;
        last_session_ = -std::numeric_limits<double>::infinity(); // a step may go back
        return;
    }
    double step = kSlewRate * std::max(0.0, t - last_slew_);
    last_slew_ = t;
    applied_ += std::clamp(target - applied_, -step, step);
}

double Node::session_locked(double t) {
    if (clock_link_ && !locked_) return t;
    double v = std::max(t + (clock_link_ ? applied_ : 0.0), last_session_);
    last_session_ = v;
    return v;
}

void Node::push(NetEvent e) { events_.push_back(std::move(e)); }

void Node::header(Bytes& b, u8 type, u32 to) const {
    put32(b, config_.magic);
    put16(b, config_.protocol);
    put8(b, type);
    put32(b, to);
}

void Node::seal(Bytes& b, const std::array<u8, 32>& key) const {
    auto tag = hmac_sha256(key, b);
    b.insert(b.end(), tag.begin(), tag.begin() + kTag);
}

bool Node::sealed(ByteSpan d, const std::array<u8, 32>& key) const {
    if (d.size() < kHeader + kTag) return false;
    auto tag = hmac_sha256(key, d.first(d.size() - kTag));
    u8 diff = 0;
    for (size_t i = 0; i < kTag; ++i) diff |= u8(tag[i] ^ d[d.size() - kTag + i]);
    return diff == 0;
}

void Node::send_raw(const Address& to, Bytes data, double t) {
    if (config_.sim_loss > 0 && std::uniform_real_distribution<double>(0, 1)(sim_rng_) < config_.sim_loss) return;
    if (config_.sim_latency_ms > 0 || config_.sim_jitter_ms > 0) {
        double hold = config_.sim_latency_ms +
                      std::uniform_real_distribution<double>(0, std::max(0.0, config_.sim_jitter_ms))(sim_rng_);
        delayed_.push_back({t + hold, to, std::move(data)});
        return;
    }
    socket_.send_to(to, data);
}

void Node::send_welcome(Link& l, double t) {
    Bytes b;
    header(b, kWelcome, l.peer);
    put32(b, l.id);
    put(b, l.nonce);
    seal(b, l.key);
    l.bytes_sent += b.size();
    ++l.datagrams_sent;
    send_raw(l.address, std::move(b), t);
}

void Node::send_bye(Link& l, double t) {
    Bytes b;
    header(b, kBye, l.peer);
    seal(b, l.key);
    for (int i = 0; i < 3; ++i) socket_.send_to(l.address, b); // past the simulation: the node may be closing
}

void Node::lose(Link& l, const std::string& reason) {
    NetEvent e;
    e.kind = NetEvent::Kind::Lost;
    e.link = l.id;
    e.reason = reason;
    push(std::move(e));
    l.open = l.connecting = false;
}

void Node::add_sample(Link& l, double rtt, double offset) {
    l.samples.push_back({rtt, offset});
    if (l.samples.size() > kClockSamples) l.samples.pop_front();
    l.rtt = l.rtt <= 0 ? rtt : l.rtt * 0.875 + rtt * 0.125;
}

// --- STUN (RFC 5389): a Binding request, and its answer's (XOR-)MAPPED-ADDRESS -------------

namespace {
constexpr u32 kStunCookie = 0x2112A442;
u16 be16(ByteSpan d, size_t at) { return u16(d[at] << 8 | d[at + 1]); }
u32 be32(ByteSpan d, size_t at) { return u32(be16(d, at)) << 16 | be16(d, at + 2); }
bool same_peer(const Address& a, const Address& b) {
    u8 x[16], y[16];
    a.ip16(x), b.ip16(y);
    return a.port() == b.port() && std::memcmp(x, y, 16) == 0;
}
} // namespace

void Node::ask_public_address(const Address& server, double for_ms) {
    std::lock_guard lock(mu_);
    stun_.server = server;
    for (u8& b : stun_.transaction) b = u8(rng_());
    stun_.next = 0, stun_.until = now() + for_ms;
    public_.reset();
}

void Node::set_secret(const std::string& secret) {
    std::lock_guard lock(mu_);
    config_.secret = secret;
    hello_key_ = derive("revisited-net hello", config_.secret);
}

std::optional<Address> Node::public_address() const {
    std::lock_guard lock(mu_);
    return public_;
}

bool Node::on_stun(const Address& from, ByteSpan d) {
    if (!stun_.server.valid() || !same_peer(from, stun_.server) || d.size() < 20 || be32(d, 4) != kStunCookie) return false;
    if (be16(d, 0) != 0x0101 || std::memcmp(d.data() + 8, stun_.transaction.data(), 12) != 0) return true;
    const size_t end = std::min(d.size(), size_t(20) + be16(d, 2));
    for (size_t at = 20; at + 4 <= end;) {
        const u16 type = be16(d, at), length = be16(d, at + 2);
        const size_t v = at + 4;
        if (v + length > end) break;
        // (IPv4 only: a dual-stack socket's IPv6 mapping would need the transaction id too)
        if ((type == 0x0020 || type == 0x0001) && length >= 8 && d[v + 1] == 0x01) {
            const bool x = type == 0x0020;
            const u16 port = u16(be16(d, v + 2) ^ (x ? kStunCookie >> 16 : 0));
            const u32 ip = be32(d, v + 4) ^ (x ? kStunCookie : 0);
            const std::string text = std::to_string(ip >> 24) + "." + std::to_string(ip >> 16 & 255) + "." +
                                     std::to_string(ip >> 8 & 255) + "." + std::to_string(ip & 255);
            Address a;
            if (resolve(text, port, a)) {
                public_ = a;
                stun_.until = 0;
                if (x) break; // (XOR-MAPPED-ADDRESS over MAPPED-ADDRESS)
            }
        }
        at = v + ((length + 3) & ~size_t(3));
    }
    return true;
}

void Node::receive(const Address& from, ByteSpan d, double t) {
    try {
        if (on_stun(from, d)) return;
        if (d.size() < kHeader) return;
        Cursor c{d};
        if (c.u32_() != config_.magic) return;
        u16 protocol = c.u16_();
        u8 type = c.u8_();
        u32 to = c.u32_();
        if (type == kPunch) return;
        if (type == kHello) {
            if (!sealed(d, hello_key_)) return;
            if (protocol != config_.protocol) {
                Bytes b;
                header(b, kRefuse, c.u32_());
                put8(b, 1);
                put16(b, config_.protocol);
                seal(b, hello_key_);
                send_raw(from, std::move(b), t);
                return;
            }
            on_hello(from, d, t);
            return;
        }
        if (type == kRefuse) {
            if (!sealed(d, hello_key_)) return;
            Link* l = find(to);
            if (!l || !l->connecting) return;
            c.u8_();
            NetEvent e;
            e.kind = NetEvent::Kind::Refused;
            e.link = l->id;
            e.protocol = c.u16_();
            e.reason = "protocol";
            push(std::move(e));
            links_.erase(to);
            return;
        }
        if (protocol != config_.protocol) return;
        Link* l = find(to);
        if (!l) return;
        if (type == kWelcome) {
            on_welcome(*l, from, d, t);
        } else if (type == kData) {
            on_data(*l, from, d, t);
        } else if (type == kBye) {
            if (!l->open || !sealed(d, l->key)) return;
            lose(*l, "left");
        }
    } catch (const FormatError&) {
    }
}

void Node::on_hello(const Address& from, ByteSpan d, double t) {
    if (!accepting_) return;
    Cursor c{d, kHeader};
    u32 peer = c.u32_();
    ByteSpan nonce = c.bytes(16);
    u32 token = c.u32_();
    for (auto& [id, l] : links_) {
        if (!l.initiator && l.peer == peer && std::equal(nonce.begin(), nonce.end(), l.peer_nonce.begin())) {
            if (l.open) send_welcome(l, t); // our Welcome was lost: the peer says Hello again
            return;
        }
    }
    Link l;
    l.id = new_id();
    l.peer = peer;
    l.open = true;
    l.address = from;
    l.token = token;
    fill_random(l.nonce);
    std::copy(nonce.begin(), nonce.end(), l.peer_nonce.begin());
    l.key = derive("revisited-net link", config_.secret, l.peer_nonce, l.nonce);
    l.started = l.last_heard = l.next_ping = t;
    l.bytes_received += d.size();
    ++l.datagrams_received;
    LinkId id = l.id;
    auto& stored = links_.emplace(id, std::move(l)).first->second;
    NetEvent e;
    e.kind = NetEvent::Kind::Connected;
    e.link = id;
    e.token = token;
    push(std::move(e));
    send_welcome(stored, t);
}

void Node::on_welcome(Link& l, const Address& from, ByteSpan d, double t) {
    if (!l.connecting) return; // a copy of one already taken
    Cursor c{d, kHeader};
    u32 peer = c.u32_();
    ByteSpan nonce = c.bytes(16);
    auto key = derive("revisited-net link", config_.secret, l.nonce, nonce);
    if (!sealed(d, key)) return;
    l.peer = peer;
    std::copy(nonce.begin(), nonce.end(), l.peer_nonce.begin());
    l.key = key;
    l.address = from;
    l.connecting = false;
    l.open = true;
    l.last_heard = l.next_ping = t;
    l.bytes_received += d.size();
    ++l.datagrams_received;
    NetEvent e;
    e.kind = NetEvent::Kind::Connected;
    e.link = l.id;
    e.token = l.token;
    push(std::move(e));
}

void Node::on_data(Link& l, const Address& from, ByteSpan d, double t) {
    if (!l.open || !sealed(d, l.key)) return;
    if (from != l.address) l.address = from; // the peer's NAT moved it
    l.last_heard = t;
    l.bytes_received += d.size();
    ++l.datagrams_received;
    Cursor c{d.first(d.size() - kTag), kHeader};
    u16 packet = c.u16_();
    // Loss: the peer's packet numbers expected against those that came, both halved past 128
    // expected so the figure follows the last few seconds.
    if (!l.heard_packet) {
        l.heard_packet = true;
        l.last_packet = packet;
    } else if (before(l.last_packet, packet)) {
        l.expected += u16(packet - l.last_packet);
        l.last_packet = packet;
    }
    l.arrived += 1;
    if (l.expected > 128) l.expected /= 2, l.arrived /= 2;
    if (l.expected > 0) l.loss = std::clamp(1 - l.arrived / l.expected, 0.0, 1.0);
    u16 ack = c.u16_();
    // Everything before `ack` arrived (an ack past what we sent is not ours: ignored).
    if (!before(l.next_number, ack))
        while (!l.out.empty() && before(l.out.front().number, ack)) l.out.pop_front();
    u8 flags = c.u8_();
    if (flags & kPing) {
        l.pong_due = true;
        l.pong_echo = c.f64_();
        l.pong_heard = t;
    }
    if (flags & kPong) {
        double sent = c.f64_();
        double theirs = c.f64_();
        double held = c.f32_();
        double rtt = t - sent - held;
        if (rtt >= 0 && sent <= t) add_sample(l, rtt, theirs - held - (sent + rtt / 2));
    }
    for (int n = c.u8_(); n > 0; --n) {
        u16 number = c.u16_();
        ByteSpan m = c.bytes(c.u16_());
        l.ack_due = true;
        if (number == l.expect) {
            push(message(l.id, Channel::Reliable, Bytes(m.begin(), m.end())));
            ++l.expect;
            for (auto it = l.early.find(l.expect); it != l.early.end(); it = l.early.find(l.expect)) {
                push(message(l.id, Channel::Reliable, std::move(it->second)));
                l.early.erase(it);
                ++l.expect;
            }
        } else if (before(l.expect, number) && u16(number - l.expect) < 2 * kMaxEarly && l.early.size() < kMaxEarly) {
            l.early.emplace(number, Bytes(m.begin(), m.end()));
        }
    }
    for (int n = c.u8_(); n > 0; --n) {
        ByteSpan m = c.bytes(c.u16_());
        push(message(l.id, Channel::Unreliable, Bytes(m.begin(), m.end())));
    }
}

void Node::flush(Link& l, double t) {
    if (l.connecting) {
        if (t - l.started > config_.connect_ms) {
            lose(l, "couldn't connect");
            return;
        }
        if (t < l.next_hello) return;
        l.next_hello = t + kHelloEvery;
        Bytes b;
        header(b, kHello, 0);
        put32(b, l.id);
        put(b, l.nonce);
        put32(b, l.token);
        seal(b, hello_key_);
        for (const Address& a : l.candidates) {
            l.bytes_sent += b.size();
            ++l.datagrams_sent;
            send_raw(a, b, t);
        }
        return;
    }
    if (!l.open) return;
    if (t - l.last_heard > config_.timeout_ms) {
        lose(l, "timed out");
        return;
    }
    bool ping = t >= l.next_ping;
    if (ping) l.next_ping = t + (++l.pings < kFastPings ? 100.0 : 1000.0);
    double resend = l.rtt > 0 ? std::clamp(l.rtt * 1.5, 60.0, 1000.0) : 200.0;
    std::vector<Out*> due;
    for (size_t i = 0; i < l.out.size() && i < kWindow; ++i)
        if (l.out[i].sent < 0 || t - l.out[i].sent >= resend) due.push_back(&l.out[i]);
    if (due.empty() && l.unreliable.empty() && !l.pong_due && !l.ack_due && !ping) return;

    size_t r = 0, u = 0;
    bool first = true;
    while (first || r < due.size() || u < l.unreliable.size()) {
        Bytes b;
        b.reserve(kMaxDatagram);
        header(b, kData, l.peer);
        put16(b, l.packet++);
        put16(b, l.expect);
        u8 flags = first ? u8((ping ? kPing : 0) | (l.pong_due ? kPong : 0)) : 0;
        put8(b, flags);
        if (flags & kPing) put_f64(b, t); // our own clock
        if (flags & kPong) {
            put_f64(b, l.pong_echo);
            put_f64(b, session_locked(t));
            put_f32(b, float(t - l.pong_heard));
        }
        size_t count_at = b.size();
        put8(b, 0);
        int n = 0;
        // Room for the unreliable count and the tag after.
        while (r < due.size() && n < 255 && b.size() + 4 + due[r]->data.size() + 1 + kTag <= kMaxDatagram) {
            put16(b, due[r]->number);
            put16(b, u16(due[r]->data.size()));
            put(b, due[r]->data);
            due[r]->sent = t;
            ++r, ++n;
        }
        b[count_at] = u8(n);
        count_at = b.size();
        put8(b, 0);
        n = 0;
        while (u < l.unreliable.size() && n < 255 && b.size() + 2 + l.unreliable[u].size() + kTag <= kMaxDatagram) {
            put16(b, u16(l.unreliable[u].size()));
            put(b, l.unreliable[u]);
            ++u, ++n;
        }
        b[count_at] = u8(n);
        seal(b, l.key);
        l.bytes_sent += b.size();
        ++l.datagrams_sent;
        send_raw(l.address, std::move(b), t);
        first = false;
    }
    l.unreliable.clear();
    l.pong_due = l.ack_due = false;
}

void Node::update() {
    std::lock_guard lock(mu_);
    if (!socket_.is_open()) return;
    double t = now();
    Address from;
    u8 buf[2048];
    while (size_t n = socket_.recv_from(from, buf, sizeof buf)) receive(from, {buf, n}, t);
    for (size_t i = 0; i < delayed_.size();) {
        if (delayed_[i].at <= t) {
            socket_.send_to(delayed_[i].to, delayed_[i].data);
            delayed_[i] = std::move(delayed_.back());
            delayed_.pop_back();
        } else {
            ++i;
        }
    }
    for (auto& p : punching_) {
        if (t < p.next) continue;
        p.next = t + kPunchEvery;
        Bytes b;
        header(b, kPunch, 0);
        for (const Address& a : p.to) send_raw(a, b, t);
    }
    std::erase_if(punching_, [t](const Punching& p) { return t > p.until; });
    if (stun_.server.valid() && t < stun_.until && t >= stun_.next) {
        stun_.next = t + kHelloEvery;
        Bytes b{0x00, 0x01, 0x00, 0x00, u8(kStunCookie >> 24), u8(kStunCookie >> 16), u8(kStunCookie >> 8), u8(kStunCookie)};
        b.insert(b.end(), stun_.transaction.begin(), stun_.transaction.end());
        send_raw(stun_.server, std::move(b), t);
    }
    for (auto& [id, l] : links_) flush(l, t);
    for (auto it = links_.begin(); it != links_.end();) {
        if (!it->second.open && !it->second.connecting) {
            it = links_.erase(it); // a clock synced to it keeps its last offset
        } else {
            ++it;
        }
    }
    slew(t);
}

void Node::start() {
    if (running_.exchange(true)) return;
    thread_ = std::thread([this] {
        while (running_.load()) {
            update();
            socket_.wait_readable(1);
        }
    });
}

void Node::stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) thread_.join();
}

} // namespace gt3r::net
