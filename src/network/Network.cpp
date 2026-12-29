#include "Network.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <iphlpapi.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <optional>
#include <random>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace ge {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
constexpr uint16_t protocolVersion = 1;
constexpr int datagramLimit = 1200;
constexpr size_t snapshotLimit = 32768;
constexpr size_t fragmentSize = 1150;
constexpr size_t fragmentLimit = (snapshotLimit + fragmentSize - 1) / fragmentSize;
constexpr size_t inputLimit = 256;
constexpr size_t eventLimit = 768;
constexpr size_t eventWindow = 64;
constexpr size_t eventQueueLimit = 256;
constexpr auto retryInterval = 100ms;
constexpr auto peerTimeout = 5s;

enum class Type : uint8_t {
    Join = 1, Accept, Reject, Heartbeat, Input, Snapshot, Reliable, ReliableAck, Restart, RestartAck, Leave, LeaveAck,
    Cancel
};
enum class Rejection : uint8_t { Protocol = 1, Content, Full };

class Winsock {
public:
    Winsock() {
        WSADATA data{};
        const int error = WSAStartup(MAKEWORD(2, 2), &data);
        if (error != 0) throw std::runtime_error("Winsock initialization failed (" + std::to_string(error) + ")");
    }
    ~Winsock() { WSACleanup(); }
};

void startWinsock() {
    static const Winsock winsock;
}

class Socket {
public:
    Socket() = default;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { close(); }

    void bind(uint16_t port) {
        startWinsock();
        handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (handle == INVALID_SOCKET) fail("Cannot open UDP socket");
        BOOL exclusive = TRUE;
        if (setsockopt(handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive),
                       sizeof(exclusive)) == SOCKET_ERROR) fail("Cannot reserve UDP socket");
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        local.sin_port = htons(port);
        if (::bind(handle, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
            fail("Cannot bind UDP port " + std::to_string(port));
        int size = sizeof(local);
        if (getsockname(handle, reinterpret_cast<sockaddr*>(&local), &size) == SOCKET_ERROR)
            fail("Cannot read UDP port");
        boundPort = ntohs(local.sin_port);
        u_long nonblocking = 1;
        if (ioctlsocket(handle, FIONBIO, &nonblocking) == SOCKET_ERROR) fail("Cannot configure UDP socket");
        constexpr int receiveBufferSize = 1024 * 1024;
        setsockopt(handle, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&receiveBufferSize), sizeof(receiveBufferSize));
        BOOL reportReset = FALSE;
        DWORD returned = 0;
        WSAIoctl(handle, SIO_UDP_CONNRESET, &reportReset, sizeof(reportReset), nullptr, 0, &returned, nullptr, nullptr);
    }

    void close() {
        if (handle != INVALID_SOCKET) closesocket(std::exchange(handle, INVALID_SOCKET));
        boundPort = 0;
    }

    void send(const sockaddr_in& address, std::string_view packet) const {
        if (handle != INVALID_SOCKET)
            sendto(handle, packet.data(), static_cast<int>(packet.size()), 0,
                   reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    }

    SOCKET handle = INVALID_SOCKET;
    uint16_t boundPort = 0;

private:
    [[noreturn]] void fail(const std::string& reason) {
        const int error = WSAGetLastError();
        close();
        throw std::runtime_error(reason + " (Winsock " + std::to_string(error) + ")");
    }
};

struct Writer {
    explicit Writer(Type type) : data("GEN1") { put(static_cast<uint8_t>(type), 1); }

    void put(uint64_t value, unsigned bytes) {
        while (bytes) data.push_back(static_cast<char>(value >> (--bytes * 8)));
    }

    std::string data;
};

struct Reader {
    template<class Integer>
    bool get(Integer& result) {
        if (data.size() < sizeof(result)) return false;
        uint64_t value = 0;
        for (const unsigned char byte : data.substr(0, sizeof(result))) value = (value << 8) | byte;
        result = static_cast<Integer>(value);
        data.remove_prefix(sizeof(result));
        return true;
    }

    std::string_view data;
};

bool sameAddress(const sockaddr_in& lhs, const sockaddr_in& rhs) {
    return lhs.sin_addr.s_addr == rhs.sin_addr.s_addr && lhs.sin_port == rhs.sin_port;
}

uint64_t token() {
    std::random_device random;
    uint64_t value = (static_cast<uint64_t>(random()) << 32) | random();
    return value ? value : 1;
}

bool newer(uint32_t candidate, uint32_t previous) {
    return candidate != previous && candidate - previous < (uint32_t{1} << 31);
}

uint32_t advance(uint32_t& value) {
    if (++value == 0) ++value;
    return value;
}

struct Event {
    uint32_t id;
    std::string data;
    Time sent{};
};

struct Peer {
    sockaddr_in address{};
    uint64_t connection = 0;
    uint64_t nonce = 0;
    Time lastHeard{};
    Time inputTime{};
    Time restartSent{};
    uint32_t inputId = 0;
    uint32_t eventSent = 0;
    uint32_t eventReceived = 0;
    size_t eventCursor = 0;
    bool activeInput = false;
    bool confirmed = false;
    bool restartPending = false;
    std::optional<Network::Message> input;
    std::deque<Event> outgoing;
    std::array<std::optional<Event>, eventWindow> incoming;

    void resetEpoch() {
        inputTime = {};
        restartSent = {};
        inputId = 0;
        eventSent = 0;
        eventReceived = 0;
        eventCursor = 0;
        activeInput = false;
        input.reset();
        outgoing.clear();
        incoming = {};
    }

    void queue(const std::string& data) {
        if (outgoing.size() < eventQueueLimit) outgoing.push_back({advance(eventSent), data});
    }
};

struct Snapshot {
    uint32_t id = 0;
    uint32_t ack = 0;
    size_t count = 0;
    std::array<bool, fragmentLimit> received{};
    std::string data;
};

struct Departing {
    sockaddr_in address{};
    uint64_t connection = 0;
    Time expires{};
};
}

struct Network::Impl {
    Socket socket;
    Mode mode = Mode::Offline;
    int player = 0;
    uint8_t roster = 0;
    uint32_t rosterVersion = 0;
    uint64_t content = 0;
    uint64_t session = 0;
    uint32_t epoch = 0;
    uint32_t snapshotId = 0;
    uint32_t sentInput = 0;
    Time started{};
    Time lastJoin{};
    Time lastHeartbeat{};
    Time closingUntil{};
    Time lastLeave{};
    Peer host;
    std::array<Peer, 3> clients;
    std::array<Departing, 8> departed;
    size_t nextDeparted = 0;
    std::vector<Departing> closing;
    Snapshot assembly;
    std::vector<Message> messages;

    Writer packet(Type type, uint64_t connection) const {
        Writer writer(type);
        writer.put(session, 8);
        writer.put(connection, 8);
        writer.put(epoch, 4);
        return writer;
    }

    void send(Type type, const Peer& peer) const {
        socket.send(peer.address, packet(type, peer.connection).data);
    }

    void note(Kind kind, int slot = 0, std::string data = {}, uint32_t sequence = 0) {
        messages.push_back({kind, slot, std::move(data), sequence});
    }

    void updateRoster(uint32_t version, uint8_t mask) {
        if (!newer(version, rosterVersion)) return;
        rosterVersion = version;
        for (int i = 1; i < 4; ++i) {
            const auto bit = static_cast<uint8_t>(1 << i);
            if (i + 1 != player && (roster & bit) != (mask & bit))
                note(mask & bit ? Kind::Joined : Kind::Left, i + 1);
        }
        roster = mask;
    }

    void changeHostRoster(uint8_t mask) {
        roster = mask;
        advance(rosterVersion);
        lastHeartbeat = {};
    }

    bool readRoster(Reader& reader, uint32_t& version, uint8_t& mask) const {
        return reader.get(version) && version && reader.get(mask) && !(mask & 0xf0) &&
               (mask & 1) && (mask & (1 << (player - 1)));
    }

    void disconnected(std::string reason) {
        mode = Mode::Offline;
        player = 0;
        roster = 0;
        socket.close();
        note(Kind::Disconnected, 0, std::move(reason));
    }

    void sendJoin(Time now) {
        Writer writer(Type::Join);
        writer.put(host.nonce, 8);
        writer.put(protocolVersion, 2);
        writer.put(content, 8);
        socket.send(host.address, writer.data);
        lastJoin = now;
    }

    void reject(const sockaddr_in& address, uint64_t nonce, Rejection reason) const {
        Writer writer(Type::Reject);
        writer.put(nonce, 8);
        writer.put(static_cast<uint8_t>(reason), 1);
        socket.send(address, writer.data);
    }

    void accept(const Peer& peer, int slot) const {
        auto writer = packet(Type::Accept, peer.connection);
        writer.put(peer.nonce, 8);
        writer.put(static_cast<uint8_t>(slot), 1);
        writer.put(rosterVersion, 4);
        // Only the joining client sees its provisional slot until it replies.
        writer.put(roster | (1 << (slot - 1)), 1);
        socket.send(peer.address, writer.data);
    }

    void handleJoin(const sockaddr_in& address, Reader reader, Time now) {
        uint64_t nonce = 0, remoteContent = 0;
        uint16_t version = 0;
        if (!reader.get(nonce) || !nonce || !reader.get(version) || !reader.get(remoteContent) || !reader.data.empty()) return;
        if (version != protocolVersion) return reject(address, nonce, Rejection::Protocol);
        if (remoteContent != content) return reject(address, nonce, Rejection::Content);

        size_t free = clients.size();
        for (size_t i = 0; i < clients.size(); ++i) {
            auto& peer = clients[i];
            if (!peer.connection) {
                if (free == clients.size()) free = i;
            } else if (sameAddress(peer.address, address)) {
                if (peer.nonce == nonce) {
                    if (!peer.confirmed) peer.lastHeard = now;
                    accept(peer, static_cast<int>(i) + 2);
                }
                return;
            }
        }
        if (free == clients.size()) return reject(address, nonce, Rejection::Full);
        auto& peer = clients[free];
        peer.address = address;
        peer.nonce = nonce;
        peer.connection = token();
        peer.lastHeard = now;
        accept(peer, static_cast<int>(free) + 2);
    }

    void handleAnswer(Type type, const sockaddr_in& address, Reader reader, Time now) {
        if (!sameAddress(host.address, address)) return;
        if (type == Type::Reject) {
            uint64_t nonce = 0;
            uint8_t reason = 0;
            if (!reader.get(nonce) || nonce != host.nonce || !reader.get(reason) || !reader.data.empty()) return;
            switch (static_cast<Rejection>(reason)) {
            case Rejection::Protocol: disconnected("Network protocol version does not match"); break;
            case Rejection::Content: disconnected("Game content does not match"); break;
            case Rejection::Full: disconnected("Session is full"); break;
            }
            return;
        }
        if (type != Type::Accept) return;
        uint64_t sessionId = 0, connection = 0, nonce = 0;
        uint32_t acceptedEpoch = 0, version = 0;
        uint8_t slot = 0, mask = 0;
        if (!reader.get(sessionId) || !sessionId || !reader.get(connection) || !connection ||
            !reader.get(acceptedEpoch) || !acceptedEpoch || !reader.get(nonce) || nonce != host.nonce ||
            !reader.get(slot) || slot < 2 || slot > 4 || !reader.get(version) || !version || !reader.get(mask) || !reader.data.empty() ||
            (mask & 0xf0) || !(mask & 1) || !(mask & (1 << (slot - 1)))) return;
        session = sessionId;
        epoch = acceptedEpoch;
        host.connection = connection;
        host.lastHeard = now;
        mode = Mode::Client;
        player = slot;
        roster = mask;
        rosterVersion = version;
        note(Kind::Connected, player);
        send(Type::Heartbeat, host);
        lastHeartbeat = now;
    }

    void removeClient(size_t index, Time now) {
        auto& peer = clients[index];
        if (!peer.confirmed) {
            peer = {};
            return;
        }
        departed[nextDeparted++ % departed.size()] = {peer.address, peer.connection, now + peerTimeout};
        peer = {};
        changeHostRoster(static_cast<uint8_t>(roster & ~(1 << (index + 1))));
        note(Kind::Left, static_cast<int>(index) + 2);
    }

    bool receiveSnapshot(Reader reader) {
        uint32_t id = 0, ack = 0, version = 0;
        uint8_t mask = 0, fragment = 0;
        uint16_t length = 0;
        if (!reader.get(id) || !id || !reader.get(ack) || !readRoster(reader, version, mask) ||
            !reader.get(fragment) || !reader.get(length) || length > snapshotLimit) return false;
        const size_t count = std::max<size_t>(1, (length + fragmentSize - 1) / fragmentSize);
        if (fragment >= count) return false;
        const size_t offset = fragment * fragmentSize;
        if (reader.data.size() != std::min(fragmentSize, length - offset)) return false;
        updateRoster(version, mask);
        if (newer(id, assembly.id)) {
            assembly = {};
            assembly.id = id;
            assembly.ack = ack;
            assembly.data.resize(length);
        }
        if (assembly.id != id || assembly.received[fragment]) return true;
        if (assembly.ack != ack || assembly.data.size() != length) return false;
        std::copy(reader.data.begin(), reader.data.end(), assembly.data.begin() + offset);
        assembly.received[fragment] = true;
        if (++assembly.count == count) note(Kind::Snapshot, player, assembly.data, ack);
        return true;
    }

    bool receiveEvent(Peer& peer, Reader reader) {
        uint32_t id = 0;
        if (!reader.get(id) || !id || reader.data.size() > eventLimit) return false;
        const uint32_t distance = id - peer.eventReceived - (id < peer.eventReceived ? 1 : 0);
        if (distance > 0 && distance <= eventWindow) {
            auto& entry = peer.incoming[(peer.eventCursor + distance - 1) % eventWindow];
            if (!entry) entry = Event{id, std::string(reader.data)};
        }
        while (auto& entry = peer.incoming[peer.eventCursor]) {
            note(Kind::Event, 1, std::move(entry->data));
            peer.eventReceived = entry->id;
            entry.reset();
            peer.eventCursor = (peer.eventCursor + 1) % eventWindow;
        }
        auto reply = packet(Type::ReliableAck, peer.connection);
        reply.put(peer.eventReceived, 4);
        socket.send(peer.address, reply.data);
        return true;
    }

    static bool receiveAck(Peer& peer, Reader reader) {
        uint32_t ack = 0;
        if (!reader.get(ack) || !reader.data.empty() || newer(ack, peer.eventSent)) return false;
        if (!ack) return true;
        while (!peer.outgoing.empty() && !newer(peer.outgoing.front().id, ack) && peer.outgoing.front().sent != Time{})
            peer.outgoing.pop_front();
        return true;
    }

    void receive(const sockaddr_in& address, Reader reader, Time now) {
        if (!reader.data.starts_with("GEN1")) return;
        reader.data.remove_prefix(4);
        uint8_t tag = 0;
        if (!reader.get(tag) || tag < static_cast<uint8_t>(Type::Join) || tag > static_cast<uint8_t>(Type::Cancel)) return;
        const auto type = static_cast<Type>(tag);
        if (mode == Mode::Connecting) return handleAnswer(type, address, reader, now);
        if (type == Type::Join && mode == Mode::Hosting) return handleJoin(address, reader, now);
        if (type == Type::Cancel && mode == Mode::Hosting) {
            uint64_t nonce = 0;
            if (!reader.get(nonce) || !nonce || !reader.data.empty()) return;
            for (auto& pending : clients)
                if (!pending.confirmed && pending.nonce == nonce && sameAddress(pending.address, address))
                    pending = {};
            return;
        }

        uint64_t sessionId = 0, connection = 0;
        uint32_t packetEpoch = 0;
        if (!reader.get(sessionId) || sessionId != session || !reader.get(connection) || !connection ||
            !reader.get(packetEpoch) || !packetEpoch) return;
        if (mode == Mode::Offline) {
            if ((type == Type::LeaveAck || type == Type::Leave) && reader.data.empty()) {
                const auto peer = std::ranges::find_if(closing, [&](const Departing& entry) {
                    return entry.connection == connection && sameAddress(entry.address, address);
                });
                if (peer == closing.end()) return;
                if (type == Type::Leave) socket.send(address, packet(Type::LeaveAck, connection).data);
                else closing.erase(peer);
            }
            return;
        }

        Peer* peer = nullptr;
        size_t index = 0;
        const bool hosting = mode == Mode::Hosting;
        if (hosting) {
            for (; index < clients.size(); ++index) {
                auto& client = clients[index];
                if (client.connection == connection && sameAddress(client.address, address)) {
                    peer = &client;
                    break;
                }
            }
        } else if (host.connection == connection && sameAddress(host.address, address)) {
            peer = &host;
        }
        if (!peer) {
            if (hosting && type == Type::Leave && reader.data.empty() &&
                std::ranges::any_of(departed, [&](const Departing& entry) {
                    return entry.expires > now && entry.connection == connection && sameAddress(entry.address, address);
                })) socket.send(address, packet(Type::LeaveAck, connection).data);
            return;
        }
        if (type == Type::Leave && reader.data.empty()) {
            send(Type::LeaveAck, *peer);
            if (hosting) removeClient(index, now);
            else {
                leave();
                note(Kind::Disconnected, 0, "Host ended the session");
            }
            return;
        }
        if (!hosting && type == Type::Restart && reader.data.empty()) {
            if (newer(packetEpoch, epoch)) {
                epoch = packetEpoch;
                sentInput = 0;
                host.resetEpoch();
                assembly = {};
                note(Kind::Restart);
            }
            if (packetEpoch == epoch) {
                host.lastHeard = now;
                send(Type::RestartAck, host);
            }
            return;
        }
        if (packetEpoch != epoch) return;
        const int slot = hosting ? static_cast<int>(index) + 2 : 1;
        switch (type) {
        case Type::Heartbeat: {
            uint32_t version = 0;
            uint8_t mask = 0;
            if ((!hosting && !readRoster(reader, version, mask)) || !reader.data.empty()) return;
            if (!hosting) updateRoster(version, mask);
            break;
        }
        case Type::Input: {
            uint32_t id = 0;
            if (!hosting || !reader.get(id) || !id || reader.data.size() > inputLimit) return;
            if (newer(id, peer->inputId)) {
                peer->input = Message{Kind::Input, slot, std::string(reader.data), id};
                peer->inputId = id;
                peer->inputTime = now;
                peer->activeInput = true;
            }
            break;
        }
        case Type::Snapshot:
            if (hosting || !receiveSnapshot(reader)) return;
            break;
        case Type::Reliable:
            if (hosting || !receiveEvent(*peer, reader)) return;
            break;
        case Type::ReliableAck:
            if (!hosting || !receiveAck(*peer, reader)) return;
            break;
        case Type::RestartAck:
            if (!hosting || !reader.data.empty()) return;
            peer->restartPending = false;
            break;
        default:
            return;
        }
        if (hosting && !peer->confirmed) {
            changeHostRoster(static_cast<uint8_t>(roster | (1 << (slot - 1))));
            note(Kind::Joined, slot);
        }
        peer->confirmed = true;
        peer->lastHeard = now;
    }

    void sendEvents(Peer& peer, Time now) const {
        size_t sent = 0;
        for (auto& event : peer.outgoing) {
            if (++sent > eventWindow) break;
            if (event.sent != Time{} && now - event.sent < retryInterval) continue;
            auto writer = packet(Type::Reliable, peer.connection);
            writer.put(event.id, 4);
            writer.data += event.data;
            socket.send(peer.address, writer.data);
            event.sent = now;
        }
    }

    void sendSnapshot(const Peer& peer, const std::string& snapshot) const {
        const size_t count = std::max<size_t>(1, (snapshot.size() + fragmentSize - 1) / fragmentSize);
        for (size_t i = 0; i < count; ++i) {
            auto writer = packet(Type::Snapshot, peer.connection);
            writer.put(snapshotId, 4);
            writer.put(peer.inputId, 4);
            writer.put(rosterVersion, 4);
            writer.put(roster, 1);
            writer.put(i, 1);
            writer.put(snapshot.size(), 2);
            writer.data.append(snapshot, i * fragmentSize, fragmentSize);
            socket.send(peer.address, writer.data);
        }
    }

    void runHost(Time now) {
        for (size_t i = 0; i < clients.size(); ++i) {
            auto& peer = clients[i];
            if (!peer.connection) continue;
            if (now - peer.lastHeard >= peerTimeout) {
                removeClient(i, now);
                continue;
            }
            if (peer.input) {
                messages.push_back(std::move(*peer.input));
                peer.input.reset();
            } else if (peer.activeInput && now - peer.inputTime >= 250ms) {
                peer.activeInput = false;
                note(Kind::Stale, static_cast<int>(i) + 2, {}, peer.inputId);
            }
            if (peer.restartPending && now - peer.restartSent >= retryInterval) {
                send(Type::Restart, peer);
                peer.restartSent = now;
            }
            if (peer.confirmed && !peer.restartPending) sendEvents(peer, now);
        }
        if (now - lastHeartbeat >= 250ms) {
            lastHeartbeat = now;
            for (const auto& peer : clients) {
                if (!peer.connection || !peer.confirmed || peer.restartPending) continue;
                auto writer = packet(Type::Heartbeat, peer.connection);
                writer.put(rosterVersion, 4);
                writer.put(roster, 1);
                socket.send(peer.address, writer.data);
            }
        }
    }

    void runClient(Time now) {
        if (now - host.lastHeard >= peerTimeout) return disconnected("Connection to host timed out");
        if (now - lastHeartbeat >= 250ms) {
            send(Type::Heartbeat, host);
            lastHeartbeat = now;
        }
    }

    void sendLeave(Time now) {
        for (const auto& peer : closing) socket.send(peer.address, packet(Type::Leave, peer.connection).data);
        lastLeave = now;
    }

    void leave() {
        if (mode == Mode::Offline) return;
        if (mode == Mode::Hosting) {
            for (const auto& peer : clients)
                if (peer.connection) closing.push_back({peer.address, peer.connection});
        } else if (mode == Mode::Client) {
            closing.push_back({host.address, host.connection});
        } else if (mode == Mode::Connecting) {
            Writer cancel(Type::Cancel);
            cancel.put(host.nonce, 8);
            for (int i = 0; i < 3; ++i) socket.send(host.address, cancel.data);
        }
        if (closing.empty()) socket.close();
        else {
            const auto now = Clock::now();
            closingUntil = now + 1s;
            // Also notify peers when the caller closes the game without polling again.
            for (int i = 0; i < 3; ++i) sendLeave(now);
        }
        mode = Mode::Offline;
        player = 0;
        roster = 0;
    }

    std::vector<Message> poll() {
        const auto now = Clock::now();
        for (int i = 0; socket.handle != INVALID_SOCKET && i < 512; ++i) {
            std::array<char, datagramLimit> bytes;
            sockaddr_in address{};
            int addressSize = sizeof(address);
            const int count = recvfrom(socket.handle, bytes.data(), static_cast<int>(bytes.size()), 0,
                                       reinterpret_cast<sockaddr*>(&address), &addressSize);
            if (count == SOCKET_ERROR) {
                const int error = WSAGetLastError();
                if (error == WSAEMSGSIZE || error == WSAECONNRESET) continue;
                break;
            }
            receive(address, {std::string_view(bytes.data(), static_cast<size_t>(count))}, now);
        }
        switch (mode) {
        case Mode::Hosting: runHost(now); break;
        case Mode::Client: runClient(now); break;
        case Mode::Connecting:
            if (now - started >= peerTimeout) disconnected("Connection to host timed out");
            else if (now - lastJoin >= 200ms) sendJoin(now);
            break;
        case Mode::Offline:
            if (closing.empty() || now >= closingUntil) {
                socket.close();
                closing.clear();
            } else if (now - lastLeave >= retryInterval) sendLeave(now);
            break;
        }
        return std::exchange(messages, {});
    }
};

Network::Network() : p(std::make_unique<Impl>()) {}
Network::~Network() = default;

void Network::host(uint16_t port, uint64_t content) {
    ++generation_;
    p->leave();
    p = std::make_unique<Impl>();
    p->socket.bind(port);
    p->content = content;
    p->session = token();
    p->epoch = 1;
    p->roster = 1;
    p->rosterVersion = 1;
    p->player = 1;
    p->mode = Mode::Hosting;
}

void Network::join(const std::string& ipv4, uint16_t port, uint64_t content) {
    startWinsock();
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    const char* target = ipv4 == "localhost" ? "127.0.0.1" : ipv4.c_str();
    if (!port || InetPtonA(AF_INET, target, &address.sin_addr) != 1)
        throw std::runtime_error("Provide a valid IPv4 address and UDP port");
    ++generation_;
    p->leave();
    p = std::make_unique<Impl>();
    p->socket.bind(0);
    p->host.address = address;
    p->host.nonce = token();
    p->content = content;
    p->mode = Mode::Connecting;
    p->started = Clock::now();
    p->sendJoin(p->started);
}

void Network::leave() {
    ++generation_;
    p->leave();
}
Network::Mode Network::mode() const { return p->mode; }
uint64_t Network::generation() const { return generation_; }
int Network::localPlayer() const { return p->player; }
uint16_t Network::port() const { return p->mode == Mode::Offline ? 0 : p->socket.boundPort; }

std::array<bool, 4> Network::players() const {
    std::array<bool, 4> players{};
    for (size_t i = 0; i < players.size(); ++i) players[i] = (p->roster & (1 << i)) != 0;
    return players;
}

std::vector<std::string> Network::addresses() {
    startWinsock();
    ULONG length = 15000;
    std::vector<unsigned char> bytes(length);
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    const auto list = [&] { return reinterpret_cast<IP_ADAPTER_ADDRESSES*>(bytes.data()); };
    ULONG status = GetAdaptersAddresses(AF_INET, flags, nullptr, list(), &length);
    if (status == ERROR_BUFFER_OVERFLOW) {
        bytes.resize(length);
        status = GetAdaptersAddresses(AF_INET, flags, nullptr, list(), &length);
    }
    std::vector<std::string> addresses;
    if (status == NO_ERROR) {
        for (auto* adapter = list(); adapter; adapter = adapter->Next) {
            if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* entry = adapter->FirstUnicastAddress; entry; entry = entry->Next) {
                if (!entry->Address.lpSockaddr || entry->Address.lpSockaddr->sa_family != AF_INET ||
                    entry->Address.iSockaddrLength < sizeof(sockaddr_in)) continue;
                const auto* address = reinterpret_cast<const sockaddr_in*>(entry->Address.lpSockaddr);
                char text[INET_ADDRSTRLEN];
                if (InetNtopA(AF_INET, &address->sin_addr, text, sizeof(text))) addresses.emplace_back(text);
            }
        }
    }
    std::ranges::sort(addresses);
    addresses.erase(std::unique(addresses.begin(), addresses.end()), addresses.end());
    return addresses;
}

std::vector<Network::Message> Network::poll() { return p->poll(); }

uint32_t Network::sendInput(const std::string& data) {
    if (p->mode != Mode::Client || data.size() > inputLimit) return 0;
    auto writer = p->packet(Type::Input, p->host.connection);
    const auto id = advance(p->sentInput);
    writer.put(id, 4);
    writer.data += data;
    p->socket.send(p->host.address, writer.data);
    return id;
}

void Network::sendEvent(const std::string& data) {
    if (p->mode != Mode::Hosting || data.size() > eventLimit) return;
    for (auto& peer : p->clients) if (peer.confirmed) peer.queue(data);
}

void Network::snapshot(const std::string& data) {
    if (p->mode != Mode::Hosting || data.size() > snapshotLimit) return;
    advance(p->snapshotId);
    for (const auto& peer : p->clients)
        if (peer.connection && peer.confirmed) p->sendSnapshot(peer, data);
}

void Network::restart() {
    if (p->mode != Mode::Hosting) return;
    advance(p->epoch);
    p->snapshotId = 0;
    const auto now = Clock::now();
    for (auto& peer : p->clients) {
        if (!peer.connection) continue;
        peer.resetEpoch();
        peer.restartPending = true;
        peer.restartSent = now;
        p->send(Type::Restart, peer);
    }
}
}
