#include "Menu.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <string_view>
#include <utility>

namespace ge {
namespace {

constexpr float panelWidth = 832;
constexpr float panelHeight = 504;
constexpr float contentLeft = 36;
constexpr float buttonWidth = 336;
constexpr float buttonHeight = 45;
constexpr float buttonPitch = 53;
constexpr float fieldTop = 184;
constexpr float fieldHeight = 45;
constexpr float fieldTextLeft = contentLeft + 14;
constexpr float fieldTextScale = 1.6f;
constexpr Color panel{0.036f, 0.065f, 0.09f, 0.98f};
constexpr Color surface{0.072f, 0.115f, 0.15f, 1};
constexpr Color edge{0.13f, 0.235f, 0.29f, 1};
constexpr Color accent{0.35f, 0.92f, 0.78f, 1};
constexpr Color primary{0.88f, 0.96f, 0.98f, 1};
constexpr Color secondary{0.53f, 0.69f, 0.75f, 1};
constexpr Color warning{1, 0.64f, 0.47f, 1};

struct Layout {
    float scale;
    float x;
    float y;

    Layout(int width, int height)
        : scale(std::clamp(std::min((width - 24) / panelWidth, (height - 24) / panelHeight),
                           0.01f, 1.25f)),
          x((width - panelWidth * scale) / 2),
          y((height - panelHeight * scale) / 2) {}
};

struct Painter {
    const Layout& layout;
    std::vector<Draw>& draws;

    void rect(float x, float y, float w, float h, Color color) {
        draws.push_back({Draw::Rect, layout.x + x * layout.scale, layout.y + y * layout.scale,
                         w * layout.scale, h * layout.scale, 1, color, {}});
    }

    void text(float x, float y, float scale, Color color, std::string_view value) {
        draws.push_back({Draw::Text, layout.x + x * layout.scale, layout.y + y * layout.scale, 0, 0,
                         scale * layout.scale, color, std::string(value)});
    }

    void line(float x, float y, float endX, float endY, Color color) {
        draws.push_back({Draw::Line, layout.x + x * layout.scale, layout.y + y * layout.scale,
                         layout.x + endX * layout.scale, layout.y + endY * layout.scale,
                         layout.scale, color, {}});
    }
};

bool parseNumber(std::string_view text, unsigned limit, unsigned& result) {
    if (text.empty()) return false;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
    return error == std::errc{} && end == text.data() + text.size() && result <= limit;
}

bool parsePort(std::string_view text, unsigned short& port) {
    unsigned number = 0;
    if (!parseNumber(text, 65535, number) || number == 0) return false;
    port = static_cast<unsigned short>(number);
    return true;
}

bool parseAddress(std::string_view text, std::string& address, unsigned short& port) {
    const auto colon = text.find(':');
    auto ip = text.substr(0, colon);
    unsigned short parsedPort = 7777;
    if (colon != std::string_view::npos && !parsePort(text.substr(colon + 1), parsedPort)) return false;
    std::string normalized;
    for (int octet = 0; octet < 4; ++octet) {
        const auto dot = ip.find('.');
        if ((dot != std::string_view::npos) != (octet < 3)) return false;
        const auto digits = ip.substr(0, dot);
        unsigned value = 0;
        if (digits.size() > 3 || !parseNumber(digits, 255, value)) return false;
        if (octet > 0) normalized.push_back('.');
        normalized += std::to_string(value);
        if (dot != std::string_view::npos) ip.remove_prefix(dot + 1);
    }
    address = std::move(normalized);
    port = parsedPort;
    return true;
}

void drawRelay(Painter& paint) {
    constexpr Color grid{0.09f, 0.17f, 0.22f, 1};
    constexpr Color relay{0.18f, 0.46f, 0.47f, 1};
    paint.rect(414, 120, 382, 292, {0.045f, 0.085f, 0.113f, 1});
    for (int x = 430; x < 796; x += 24) paint.line(float(x), 121, float(x), 411, grid);
    for (int y = 134; y < 412; y += 24) paint.line(415, float(y), 795, float(y), grid);
    constexpr std::array<std::array<float, 2>, 6> nodes{{
        {605, 150}, {731, 208}, {731, 324}, {605, 382}, {479, 324}, {479, 208}
    }};
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto [x, y] = nodes[i];
        const auto [nextX, nextY] = nodes[(i + 1) % nodes.size()];
        paint.line(x, y, nextX, nextY, relay);
        paint.line(x, y, 605, 266, relay);
        paint.rect(x - 3, y - 3, 6, 6, accent);
    }
    paint.rect(589, 250, 32, 32, panel);
    paint.line(605, 249, 622, 266, accent);
    paint.line(622, 266, 605, 283, accent);
    paint.line(605, 283, 588, 266, accent);
    paint.line(588, 266, 605, 249, accent);
    paint.rect(602, 263, 6, 6, accent);
}

}

void Menu::open(Page page) {
    page_ = page;
    selected_ = 0;
    hovered_ = -1;
    fieldSelected_ = false;
    error_.clear();
}

void Menu::main(std::string error) {
    open(Page::Main);
    error_ = std::move(error);
}

void Menu::pause(bool host) {
    open(Page::Pause);
    hosting_ = host;
}

void Menu::connecting(std::string address) {
    open(Page::Connecting);
    connectingTo_ = std::move(address);
}

void Menu::setPort(unsigned short port) {
    port_ = port == 0 ? 7777 : port;
    hostPort_ = port_;
}

void Menu::setAddresses(std::vector<std::string> addresses) {
    hostAddresses_ = std::move(addresses);
}

int Menu::itemCount() const {
    if (page_ == Page::Main) return 4;
    if (page_ == Page::Connecting) return 1;
    return 2;
}

float Menu::buttonTop() const {
    return page_ == Page::Host || page_ == Page::Join ? 255.0f : 164.0f;
}

Menu::Action Menu::activate() {
    switch (page_) {
    case Page::Main:
        if (selected_ == 0) return Action::Offline;
        if (selected_ == 3) return Action::Exit;
        if (selected_ == 1) {
            open(Page::Host);
            field_ = std::to_string(hostPort_);
            fieldSelected_ = true;
        } else {
            open(Page::Join);
            field_.clear();
        }
        break;
    case Page::Host:
        if (selected_ == 1) {
            main();
        } else if (parsePort(field_, port_)) {
            hostPort_ = port_;
            return Action::Host;
        } else {
            error_ = "Enter a port from 1 to 65535.";
        }
        break;
    case Page::Join:
        if (selected_ == 1) main();
        else if (parseAddress(field_, address_, port_)) return Action::Join;
        else error_ = "Enter an IPv4 address with an optional port.";
        break;
    case Page::Connecting:
        return Action::Leave;
    case Page::Pause:
        return selected_ == 0 ? Action::Resume : Action::Leave;
    }
    return Action::None;
}

Menu::Action Menu::update(const Input& input) {
    const auto pressed = [&](const char* key) { return input.pressed.contains(key); };
    if (pressed("escape")) {
        if (page_ == Page::Pause) return Action::Resume;
        if (page_ == Page::Connecting) return Action::Leave;
        if (page_ != Page::Main) main();
        return Action::None;
    }

    const Layout layout(input.width, input.height);
    const float x = (input.mouseX - layout.x) / layout.scale;
    const float y = (input.mouseY - layout.y) / layout.scale;
    const bool withinColumn = x >= contentLeft && x < contentLeft + buttonWidth;
    if (page_ == Page::Host || page_ == Page::Join) {
        const bool host = page_ == Page::Host;
        if ((pressed("a") && input.down.contains("ctrl")) ||
            (pressed("mouse1") && withinColumn && y >= fieldTop && y < fieldTop + fieldHeight)) {
            fieldSelected_ = true;
            selected_ = 0;
        }
        const auto edit = [&](char character) {
            const bool digit = character >= '0' && character <= '9';
            const bool separator = !host && (character == '.' || character == ':');
            if (!digit && !separator && character != '\b') return;
            if (std::exchange(fieldSelected_, false)) field_.clear();
            if (character == '\b' && !field_.empty()) {
                field_.pop_back();
            } else if ((digit || separator) && field_.size() < (host ? 5 : 21)) {
                field_.push_back(character);
            }
            error_.clear();
        };
        if (pressed("backspace") && input.text.find('\b') == std::string::npos) edit('\b');
        for (const char character : input.text) edit(character);
    }

    const int count = itemCount();
    if (pressed("up") || (pressed("tab") && input.down.contains("shift"))) {
        selected_ = (selected_ + count - 1) % count;
    } else if (pressed("down") || pressed("tab")) {
        selected_ = (selected_ + 1) % count;
    }

    hovered_ = -1;
    for (int i = 0; i < count; ++i) {
        const float top = buttonTop() + i * buttonPitch;
        if (withinColumn && y >= top && y < top + buttonHeight) {
            hovered_ = i;
            break;
        }
    }
    if (hovered_ >= 0 && pressed("mouse1")) {
        selected_ = hovered_;
        return activate();
    }
    if (pressed("enter")) return activate();
    return Action::None;
}

void Menu::draw(std::vector<Draw>& draws, int width, int height) const {
    const Layout layout(width, height);
    Painter paint{layout, draws};
    draws.push_back({Draw::Rect, 0, 0, float(width), float(height), 1,
                     {0.018f, 0.025f, 0.038f, 0.82f}, {}});
    paint.rect(0, 0, panelWidth, panelHeight, panel);
    paint.rect(0, 0, panelWidth, 2, edge);
    paint.rect(0, 0, 116, 2, accent);
    paint.rect(0, panelHeight - 1, panelWidth, 1, edge);
    paint.text(contentLeft, 39, 3.4f, primary, "RELAY ARENA");
    paint.rect(contentLeft, 94, 760, 1, edge);

    std::array<std::string_view, 4> labels{};
    std::string_view title;
    switch (page_) {
    case Page::Main:
        labels = {"Single Player", "Host Game", "Join Game", "Exit"};
        break;
    case Page::Host:
        title = "HOST GAME";
        labels = {"Start Hosting", "Back"};
        break;
    case Page::Join:
        title = "JOIN GAME";
        labels = {"Connect", "Back"};
        break;
    case Page::Connecting:
        title = "CONNECTING";
        labels = {"Cancel"};
        break;
    case Page::Pause:
        title = "MATCH LIVE";
        labels = {"Resume Game", "Leave Game"};
        break;
    }
    if (!title.empty()) paint.text(contentLeft, 122, 1.45f, accent, title);

    if (page_ == Page::Host || page_ == Page::Join) {
        const bool host = page_ == Page::Host;
        paint.text(contentLeft, 161, 1.25f, secondary, host ? "UDP PORT" : "HOST IPV4 ADDRESS");
        paint.rect(contentLeft, fieldTop, buttonWidth, fieldHeight, surface);
        paint.rect(contentLeft, fieldTop + fieldHeight - 1, buttonWidth, 1, accent);
        const float textWidth = float(field_.size()) * fieldTextScale * 8;
        if (fieldSelected_ && !field_.empty()) {
            paint.rect(fieldTextLeft - 1, 196, textWidth + 2, 19, {0.14f, 0.35f, 0.37f, 1});
        } else if (!field_.empty()) {
            paint.rect(fieldTextLeft + textWidth, 197, 1, 16, accent);
        }
        paint.text(fieldTextLeft, 199, fieldTextScale, field_.empty() ? secondary : primary,
                   field_.empty() && !host ? "192.168.1.25:7777" : field_);
    }

    for (int i = 0; i < itemCount(); ++i) {
        const float top = buttonTop() + i * buttonPitch;
        const bool selected = i == selected_;
        const bool hovered = i == hovered_;
        Color background = surface;
        if (selected) background = {0.10f, 0.23f, 0.26f, 1};
        if (hovered) background = {0.12f, 0.28f, 0.30f, 1};
        paint.rect(contentLeft, top, buttonWidth, buttonHeight, background);
        paint.rect(contentLeft, top, 2, buttonHeight, selected || hovered ? accent : edge);
        paint.text(contentLeft + 16, top + 14, 1.75f, primary, labels[i]);
        if (selected || hovered) paint.text(contentLeft + buttonWidth - 27, top + 15, 1.4f, accent, ">");
    }

    if (page_ == Page::Pause && hosting_) {
        paint.text(contentLeft, 294, 1.15f, warning, "Leaving ends the match for everyone.");
        paint.rect(414, 120, 382, 292, surface);
        paint.text(434, 145, 1.45f, accent, "HOST ADDRESSES");
        if (hostAddresses_.empty()) paint.text(434, 181, 1.3f, secondary, "No local network address");
        const auto count = std::min<size_t>(hostAddresses_.size(), 8);
        for (size_t i = 0; i < count; ++i) {
            paint.text(434, 181 + 26 * float(i), 1.6f, primary,
                       hostAddresses_[i] + ":" + std::to_string(port_));
        }
    } else {
        drawRelay(paint);
    }
    if (page_ == Page::Connecting) paint.text(contentLeft, 232, 1.45f, secondary, connectingTo_);

    if (!error_.empty()) {
        const std::string_view message = error_;
        constexpr size_t columns = 89;
        const size_t split = message.size() > columns ? message.rfind(' ', columns) : message.size();
        const size_t first = split == std::string::npos || split == 0 ? columns : split;
        paint.text(contentLeft, 421, 1, warning, message.substr(0, first));
        if (first < message.size()) {
            const size_t next = first + (message[first] == ' ' ? 1 : 0);
            paint.text(contentLeft, 433, 1, warning, message.substr(next, columns));
        }
    }
    paint.rect(contentLeft, 456, 760, 1, edge);
    paint.text(contentLeft, 473, 1.12f, secondary,
               page_ == Page::Main ? "UP / DOWN  SELECT      ENTER  CONFIRM"
                                   : "UP / DOWN  SELECT      ENTER  CONFIRM      ESC  BACK");
}

}
