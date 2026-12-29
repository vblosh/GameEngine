#include "Menu.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace {

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

ge::Input press(const char* key, std::string text = {}) {
    ge::Input input;
    input.pressed.insert(key);
    input.text = std::move(text);
    return input;
}

ge::Input click(const ge::Menu& menu, const char* label, int width, int height) {
    std::vector<ge::Draw> draws;
    menu.draw(draws, width, height);
    const auto item = std::find_if(draws.begin(), draws.end(), [&](const ge::Draw& draw) {
        return draw.kind == ge::Draw::Text && draw.text == label;
    });
    check(item != draws.end(), "Missing menu label");
    auto input = press("mouse1");
    input.width = width;
    input.height = height;
    input.mouseX = item->x + 1;
    input.mouseY = item->y + 1;
    return input;
}

}

int main(int argc, char** argv) {
    using Action = ge::Menu::Action;
    ge::Menu menu;
    if (argc == 2) {
        ge::Renderer renderer;
        renderer.open(std::filesystem::current_path(), "Menu", 1280, 720, true);
        std::vector<ge::Draw> ui;
        menu.draw(ui, 1280, 720);
        renderer.draw(ge::World{}, ui);
        check(renderer.captureBmp(argv[1]), "Could not capture menu");
    }
    check(menu.update(press("enter")) == Action::Offline, "Default action must be single player");
    menu.main();
    check(menu.update(click(menu, "Join Game", 640, 480)) == Action::None, "Join opens the address form");
    check(menu.update(press("enter", "192.168.3.400:7777")) == Action::None, "Invalid IPv4 cannot join");
    check(menu.update(press("escape")) == Action::None, "Escape returns to the main menu");
    menu.update(click(menu, "Join Game", 1280, 720));
    check(menu.update(press("enter", "192.168.3.4:6999")) == Action::Join, "Custom join address");
    check(menu.address() == "192.168.3.4" && menu.port() == 6999, "Extract IPv4 and custom port");
    menu.connecting(menu.address());
    check(menu.update(press("escape")) == Action::Leave, "Escape cancels an active connection");
    menu.main();
    menu.update(press("down"));
    menu.update(press("enter"));
    menu.update(press("7", "7654"));
    check(menu.update(press("enter")) == Action::Host && menu.port() == 7654, "Edit the host port");
    menu.pause(true);
    menu.setAddresses({"10.0.0.2"});
    std::vector<ge::Draw> draws;
    menu.draw(draws, 1280, 720);
    check(std::any_of(draws.begin(), draws.end(), [](const ge::Draw& draw) {
        return draw.kind == ge::Draw::Text && draw.text == "10.0.0.2:7654";
    }), "Host pause menu displays the connect address");
    check(std::any_of(draws.begin(), draws.end(), [](const ge::Draw& draw) {
        return draw.kind == ge::Draw::Text && draw.text.find("MATCH LIVE") != std::string::npos;
    }), "Players must know that the match continues while the menu is open");
    check(menu.update(press("escape")) == Action::Resume, "Escape resumes the match");
    check(menu.update(click(menu, "Leave Game", 1280, 720)) == Action::Leave, "Leave game is clickable");
}
