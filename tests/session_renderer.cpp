#include "Engine.hpp"
#include <chrono>
#include <iostream>
#include <thread>

namespace ge {
struct Renderer::Impl {
    std::string scenario;
    int step = 0;
    float x = 0, y = 0;
};
Renderer::Renderer() : p(std::make_unique<Impl>()) {}
Renderer::~Renderer() = default;
void Renderer::open(const Path&, const std::string& title, int, int, bool) { p->scenario = title; }
bool Renderer::captureBmp(const Path&) const { return false; }

bool Renderer::poll(Input& input) {
    std::this_thread::sleep_for(std::chrono::milliseconds(18));
    if (p->scenario == "Resume") {
        const auto step = ++p->step;
        if (step == 1) input.pressed.insert("escape");
        if (step == 2 || step == 7) {
            input.mouseX = p->x;
            input.mouseY = p->y;
            input.pressed.insert("mouse1");
            if (step == 2) input.down.insert("mouse1");
            else input.released.insert("mouse1"); // fresh tap, even on a multi-tick frame
        }
        if (step == 6) {
            input.down.erase("mouse1");
            input.released.insert("mouse1");
        }
    }
    return true;
}

void Renderer::draw(const World&, const std::vector<Draw>& draws) {
    for (const auto& draw : draws) {
        if (draw.kind != Draw::Text) continue;
        if (draw.text == "Resume Game") {
            p->x = draw.x + 1;
            p->y = draw.y + 1;
            std::cout << "resume visible\n";
        }
        if (draw.text == "CONNECTING") std::cout << "connecting visible\n";
        if (draw.text == "Single Player") std::cout << "main visible\n";
    }
}
}
