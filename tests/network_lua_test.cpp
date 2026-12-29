#include "Engine.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    const std::filesystem::path directory = std::filesystem::temp_directory_path() /
        ("engine-network-lua-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::filesystem::path entry = directory / "main.lua";

    Fixture() { std::filesystem::create_directory(directory); }
    ~Fixture() {
        std::error_code error;
        std::filesystem::remove(entry, error);
        std::filesystem::remove(directory, error);
    }

    void write(std::string_view script) const {
        std::ofstream file(entry, std::ios::binary);
        file << script;
        file.close();
        require(static_cast<bool>(file), "cannot write Lua fixture");
    }
};

void offline(const Fixture& fixture) {
    fixture.write(R"lua(
function OnStart()
    assert(type(Network) == 'table', 'missing Lua Network module')
    assert(Network.mode() == 'offline')
    assert(Network.localPlayer() == 1)
    local players = Network.players()
    assert(#players == 4 and players[1] == true and players[2] == false
           and players[3] == false and players[4] == false)
    assert(not pcall(Network.sendInput, 'input'))
    assert(not pcall(Network.sendEvent, 'event'))
    assert(not pcall(Network.host, 7777))
    assert(not pcall(Network.join, '127.0.0.1', 7777))
    Network.leave()
    assert(Network.mode() == 'offline')
    Game.quit()
end
)lua");

    ge::Network network;
    ge::Context ctx;
    ctx.root = fixture.directory;
    ctx.headless = true;
    ge::Scripts scripts;
    scripts.start(ctx, fixture.entry);
    require(ctx.quit, "offline network assertions did not run");
    require(scripts.snapshot().empty(), "offline script produced a snapshot");
    ctx.network = &network;
    ctx.quit = false;
    scripts.start(ctx, fixture.entry);
    require(ctx.quit, "offline assertions failed with a network attached");
}

void online(const Fixture& fixture) {
    constexpr uint64_t content = 0x1234;
    const std::string payload{"a\0b", 3};
    ge::Network host, client;
    host.host(0, content);
    ge::Context hostContext, clientContext;
    hostContext.root = clientContext.root = fixture.directory;
    hostContext.network = &host;
    clientContext.network = &client;
    hostContext.networkEnabled = clientContext.networkEnabled = true;
    hostContext.content = clientContext.content = content;
    ge::Scripts hostScripts, clientScripts;

    fixture.write(R"lua(
local snapshots, input, stale, joined = 0, false, false, false
local payload = 'a\0b'
return {
    OnStart = function()
        assert(Network.mode() == 'host' and Network.localPlayer() == 1)
        assert(not pcall(Network.sendInput, payload))
        assert(not pcall(Network.sendEvent, 123))
        assert(not pcall(Network.sendEvent, string.rep('x', 769)))
    end,
    OnPlayerJoined = function(slot)
        assert(slot == 2 and Network.players()[slot] == true)
        joined = true
        Network.sendEvent(payload)
    end,
    OnNetworkInput = function(slot, data, seq)
        assert(joined and slot == 2 and seq == 1)
        if data == nil then
            stale = true
        else
            assert(data == payload)
            input = true
        end
    end,
    OnSaveSnapshot = function()
        assert(input)
        snapshots = snapshots + 1
        if snapshots == 2 then return string.rep('a', 32769) end
        if snapshots == 3 then return 42 end
        return payload
    end,
    OnPlayerLeft = function(slot)
        assert(stale and slot == 2 and Network.players()[slot] == false)
        Game.quit()
    end,
}
)lua");
    hostScripts.start(hostContext, fixture.entry);

    fixture.write("local port = " + std::to_string(host.port()) + R"lua(

local payload = 'a\0b'
local connected, event, loaded = false, false, false
function OnStart()
    assert(not pcall(Network.join, '127.0.0.1', 65536))
    assert(not pcall(Network.join, '127.0.0.1\0x', port))
    Network.join('127.0.0.1', port)
    assert(Network.mode() == 'connecting')
    assert(Network.localPlayer() == 1 and not Network.players()[1])
    assert(not pcall(Network.sendInput, payload))
end
function OnConnected(slot)
    assert(slot == 2 and Network.localPlayer() == slot and Network.mode() == 'client')
    assert(Network.players()[1] and Network.players()[slot])
    assert(not pcall(Network.sendInput, string.rep('a', 257)))
    assert(not pcall(Network.sendInput, 123))
    assert(not pcall(Network.sendEvent, payload))
    assert(Network.sendInput(payload) == 1)
    connected = true
end
function OnLoadSnapshot(data, ack)
    assert(connected and ack == 1 and data == payload)
    loaded = true
end
function OnNetworkEvent(data)
    assert(connected and data == payload)
    event = true
end
function OnDisconnected(reason)
    assert(connected and loaded and event and reason == 'test disconnect')
    Network.leave()
    assert(Network.mode() == 'offline')
    Game.quit()
end
)lua");
    clientScripts.start(clientContext, fixture.entry);

    using Kind = ge::Network::Kind;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    bool receivedInput = false;
    bool receivedSnapshot = false;
    bool receivedEvent = false;
    bool receivedStale = false;
    while ((!receivedSnapshot || !receivedEvent || !receivedStale) && std::chrono::steady_clock::now() < deadline) {
        for (const auto& message : host.poll()) {
            hostScripts.networkMessage(message);
            if (message.kind == Kind::Input) receivedInput = true;
            if (message.kind == Kind::Stale) receivedStale = true;
        }
        if (receivedInput && !receivedSnapshot) {
            require(hostScripts.snapshot() == payload, "snapshot lost its embedded zero byte");
            for (const auto* expected : {"exceeds 32768 bytes", "requires a binary string"}) {
                std::string error;
                try { hostScripts.snapshot(); }
                catch (const std::runtime_error& exception) { error = exception.what(); }
                require(error.starts_with("OnSaveSnapshot") && error.find(expected) != std::string::npos,
                        "invalid snapshot result was accepted");
            }
            host.snapshot(hostScripts.snapshot());
            receivedInput = false;
        }
        for (const auto& message : client.poll()) {
            clientScripts.networkMessage(message);
            if (message.kind == Kind::Snapshot) receivedSnapshot = true;
            if (message.kind == Kind::Event) receivedEvent = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(receivedSnapshot && receivedEvent, "client did not receive snapshot and event over loopback");
    require(receivedStale, "host did not receive a stale input callback");
    clientScripts.networkMessage({Kind::Disconnected, 0, "test disconnect"});
    require(clientContext.quit, "disconnect callback did not run or leave failed");
    const auto leaveDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!hostContext.quit && std::chrono::steady_clock::now() < leaveDeadline) {
        for (const auto& message : host.poll()) hostScripts.networkMessage(message);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(hostContext.quit, "player left callback did not run");
}

} // namespace

int main() {
    try {
        Fixture fixture;
        offline(fixture);
        online(fixture);
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
