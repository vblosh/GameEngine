#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge {
class Network {
public:
    enum class Mode { Offline, Hosting, Connecting, Client };
    enum class Kind { Connected, Joined, Left, Disconnected, Input, Stale, Snapshot, Event, Restart };
    struct Message {
        Kind kind;
        int slot = 0;
        std::string data;
        uint32_t sequence = 0; // input sequence or ack for Snapshot
    };
    Network();
    ~Network();
    // Throw std::runtime_error for local setup errors.
    void host(uint16_t port, uint64_t content);
    void join(const std::string& ipv4, uint16_t port, uint64_t content);
    void leave();
    Mode mode() const;
    uint64_t generation() const;
    int localPlayer() const;
    std::array<bool,4> players() const;
    uint16_t port() const;
    static std::vector<std::string> addresses();
    std::vector<Message> poll(); // uses steady clock. Disconnected carries reason, sets Offline
    uint32_t sendInput(const std::string& data); // max 256
    void sendEvent(const std::string& data); // host, max 768
    void snapshot(const std::string& data); // max 32768
    void restart(); // host, clients receive Restart before new epoch messages
private:
    struct Impl;
    std::unique_ptr<Impl> p;
    uint64_t generation_ = 0;
};
}
