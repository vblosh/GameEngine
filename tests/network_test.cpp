#include "Network.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {
using namespace std::chrono_literals;
using ge::Network;
using Kind = Network::Kind;
using Mode = Network::Mode;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Endpoint {
    Network net;
    std::vector<Network::Message> messages;

    void poll() {
        for (auto& message : net.poll()) messages.push_back(std::move(message));
    }

    bool saw(Kind kind, int slot = 0, const std::string& data = {}) const {
        return std::ranges::any_of(messages, [&](const auto& message) {
            return message.kind == kind && (!slot || message.slot == slot) &&
                   (data.empty() || message.data == data);
        });
    }
};

template<class Predicate>
void pump(std::initializer_list<Endpoint*> endpoints, Predicate done, const char* error,
          std::chrono::milliseconds timeout = 2000ms) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    do {
        for (auto* endpoint : endpoints) endpoint->poll();
        if (done()) return;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error(error);
}

void connect(Endpoint& host, Endpoint& client, int slot) {
    client.net.join("127.0.0.1", host.net.port(), 42);
    pump({&host, &client}, [&] { return client.net.mode() == Mode::Client && host.saw(Kind::Joined, slot); },
         "client did not join");
    check(client.net.localPlayer() == slot && client.saw(Kind::Connected, slot), "wrong client slot");
    host.poll();
}

void cancelledJoin() {
    Endpoint host, cancelled, first, second, third;
    host.net.host(0, 42);
    // Let the host issue its offer without letting the client read or confirm it.
    cancelled.net.join("127.0.0.1", host.net.port(), 42);
    for (int i = 0; i < 10; ++i) {
        host.poll();
        std::this_thread::sleep_for(2ms);
    }
    check(!host.saw(Kind::Joined) && !host.net.players()[1], "initial offer displaced a bot");
    cancelled.net.leave();
    host.poll();
    cancelled.net.join("127.0.0.1", host.net.port(), 42);
    cancelled.net.leave();
    for (int i = 0; i < 10; ++i) {
        host.poll();
        std::this_thread::sleep_for(2ms);
    }
    check(!host.saw(Kind::Joined) && !host.saw(Kind::Left) && !host.net.players()[1],
          "unconfirmed connection displaced a bot");
    connect(host, first, 2);
    connect(host, second, 3);
    connect(host, third, 4);
}

void loopback() {
    Endpoint host, client, second, third, rejected;
    host.net.host(0, 42);
    check(host.net.mode() == Mode::Hosting && host.net.localPlayer() == 1 && host.net.port() != 0,
          "host did not bind an ephemeral port");
    connect(host, client, 2);

    rejected.net.join("127.0.0.1", host.net.port(), 43);
    pump({&host, &client, &rejected}, [&] { return rejected.saw(Kind::Disconnected); },
         "content mismatch did not reject client");
    check(rejected.net.mode() == Mode::Offline && !host.net.players()[2], "rejection changed the roster");

    host.net.snapshot("state before input");
    pump({&host, &client}, [&] { return client.saw(Kind::Snapshot, 0, "state before input"); },
         "initial state was not delivered");
    const std::string input("held\0turn", 9);
    client.net.sendInput("old");
    const auto latest = client.net.sendInput(input);
    pump({&host, &client}, [&] { return host.saw(Kind::Input, 2, input); }, "input was not delivered");
    check(!host.saw(Kind::Input, 2, "old"), "input was not newest-only");
    pump({&host, &client}, [&] { return host.saw(Kind::Stale, 2); }, "inactive inputs did not expire");
    for (const auto& message : host.messages)
        if (message.kind == Kind::Stale) check(message.sequence == latest, "stale input lost its sequence");
    for (const auto& message : client.messages)
        if (message.kind == Kind::Snapshot && message.data == "state before input")
            check(message.sequence == 0, "a snapshot acknowledged input newer than its game state");

    std::string snapshot(32768, '\0');
    for (size_t i = 0; i < snapshot.size(); ++i) snapshot[i] = static_cast<char>(i % 251);
    host.net.snapshot(snapshot);
    pump({&host, &client}, [&] {
        return std::ranges::any_of(client.messages, [&](const auto& message) {
            return message.kind == Kind::Snapshot && message.data == snapshot && message.sequence == latest;
        });
    }, "binary snapshot was not reassembled with the delivered input acknowledgement");
    client.net.sendEvent("forged host event");
    for (int i = 0; i < 30; ++i) host.net.sendEvent(std::to_string(i));
    host.poll();
    // Let the host retry before the client reads and acknowledges either copy.
    std::this_thread::sleep_for(125ms);
    host.poll();
    pump({&host, &client}, [&] { return client.saw(Kind::Event, 1, "29"); }, "reliable event burst was lost");
    int observed = 0;
    for (const auto& message : client.messages) {
        if (message.kind == Kind::Event) check(message.data == std::to_string(observed++), "event order or deduplication failed");
    }
    check(observed == 30, "wrong event count");
    check(!host.saw(Kind::Event), "host accepted a client-side event");

    client.messages.clear();
    host.net.restart();
    host.net.sendEvent("new round");
    host.net.snapshot("new world");
    pump({&host, &client}, [&] {
        return client.saw(Kind::Event, 1, "new round") && client.saw(Kind::Snapshot, 0, "new world");
    }, "restarted match did not deliver new state");
    const auto first = std::ranges::find_if(client.messages, [](const auto& message) {
        return message.kind == Kind::Restart || message.kind == Kind::Snapshot || message.kind == Kind::Event;
    });
    check(first != client.messages.end() && first->kind == Kind::Restart, "epoch content arrived before restart");

    connect(host, second, 3);
    connect(host, third, 4);
    rejected.messages.clear();
    rejected.net.join("127.0.0.1", host.net.port(), 42);
    pump({&host, &client, &second, &third, &rejected}, [&] {
        return rejected.saw(Kind::Disconnected) && client.net.players()[3];
    }, "full host did not reject a fifth player or propagate the roster");

    third.net.leave();
    pump({&host, &client, &second, &third}, [&] { return host.saw(Kind::Left, 4) && !client.net.players()[3]; },
         "client disconnect was not propagated");
    host.net.leave();
    pump({&host, &client, &second}, [&] { return client.saw(Kind::Disconnected) && second.saw(Kind::Disconnected); },
         "host disconnect was not propagated");
}

void timeout() {
    Endpoint host, client;
    host.net.host(0, 42);
    connect(host, client, 2);
    pump({&host}, [&] { return host.saw(Kind::Left, 2); }, "silent client was not removed", 6500ms);
    check(!host.net.players()[1], "timed-out client still occupied its slot");
}

void malformedDatagrams() {
    Endpoint host, client;
    host.net.host(0, 42);
    struct RawSocket {
        SOCKET value = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        ~RawSocket() { if (value != INVALID_SOCKET) closesocket(value); }
    } sender;
    check(sender.value != INVALID_SOCKET, "cannot open malformed-packet fixture socket");
    sockaddr_in destination{};
    destination.sin_family = AF_INET;
    destination.sin_port = htons(host.net.port());
    destination.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(connect(sender.value, reinterpret_cast<const sockaddr*>(&destination), sizeof(destination)) == 0,
          "cannot connect malformed-packet fixture socket");
    u_long nonblocking = 1;
    check(ioctlsocket(sender.value, FIONBIO, &nonblocking) == 0, "cannot configure malformed-packet fixture socket");

    const std::string nonce("counter1");
    const auto join = [nonce](uint8_t version) {
        std::string data = "GEN1\x01" + nonce;
        data.append(1, '\0');
        data.append(1, static_cast<char>(version));
        data.append(7, '\0');
        data.append(1, '\x2a');
        return data;
    };
    const auto transmit = [&](const std::string& data) {
        const int length = static_cast<int>(data.size());
        check(send(sender.value, data.data(), length, 0) == length, "cannot send test datagram");
    };
    transmit(join(1).substr(0, 19));
    transmit(join(1) + std::string(4096, '\x55'));
    transmit(join(2));

    std::string rejected;
    pump({&host}, [&] {
        std::array<char, 128> bytes;
        const int length = recv(sender.value, bytes.data(), static_cast<int>(bytes.size()), 0);
        if (length <= 0) return false;
        rejected.assign(bytes.data(), static_cast<size_t>(length));
        return true;
    }, "incompatible protocol did not return a rejection");
    check(rejected == "GEN1\x03" + nonce + '\x01', "incompatible protocol returned the wrong rejection");
    check(host.net.players() == std::array{true, false, false, false} && !host.saw(Kind::Joined),
          "invalid datagram occupied a player slot");
    connect(host, client, 2);
}
}

int main() {
    try {
        cancelledJoin();
        loopback();
        malformedDatagrams();
        timeout();
        std::cout << "network loopback tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
