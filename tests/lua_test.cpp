#include "Engine.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "usage: lua_test <fixture directory>");
        ge::Context ctx;
        ctx.root = std::filesystem::absolute(argv[1]);
        ctx.headless = true;
        ctx.input.down.insert("w");
        ctx.input.pressed.insert("w");
        ctx.input.dx = 3;
        ctx.input.dy = -2;

        auto rig = std::make_shared<ge::Mesh>();
        rig->nodes.push_back({"Spine"});
        rig->skins.push_back({{0}, {ge::identity4}});
        rig->clips.push_back({"Idle", 1, {}});
        ge::Track motion;
        motion.times = {0, 1};
        motion.values = {{0, 0, 0, 0}, {0, 0, 4, 0}};
        rig->clips.push_back({"Move", 1, {motion}});
        ge::Entity actor;
        actor.name = "animated";
        actor.solid = false;
        actor.position = {0, 10, 0};
        actor.animator = std::make_shared<ge::Animator>(rig);
        actor.animation.clip = "Idle";
        ctx.world.spawn(std::move(actor));

        ge::Scripts scripts;
        scripts.start(ctx, ctx.root / "main.lua");

        constexpr float dt = 1.0f / 60;
        for (int step = 0; step < 2; ++step) {
            ctx.time += dt;
            scripts.update(dt);
            ctx.world.step(dt);
            const auto contacts = ctx.world.contacts;
            for (const auto& [a, b] : contacts) scripts.collision(a, b);
        }
        require(ctx.restart, "script did not request restart");
        require(ctx.nextScene.empty(), "restart did not supersede the requested scene change");
        require(ctx.world.camera.yaw == 30 && ctx.world.camera.pitch == 15, "camera rotation was not updated");
        require(ctx.world.camera.position.z == 5, "camera position was not updated");
        scripts.draw();
        require(ctx.ui.size() == 2, "draw callback did not queue two commands");
        require(ctx.ui[0].kind == ge::Draw::Text && ctx.ui[0].text == "lua test", "text command was not preserved");
        require(ctx.ui[1].kind == ge::Draw::Rect && ctx.ui[1].h == 5, "rectangle height was not preserved");
        scripts.stop();
        require(ctx.quit, "stop callback did not run");

        std::string error;
        try {
            scripts.start(ctx, ctx.root / "error.lua");
        } catch (const std::runtime_error& exception) {
            error = exception.what();
        }
        require(error.find("OnStart") != std::string::npos, "exception omitted the failing callback");
        require(error.find("error.lua:2") != std::string::npos, "exception omitted source location");
        require(error.find("intentional Lua failure") != std::string::npos, "exception omitted the Lua error message");
        require(error.find("stack traceback") != std::string::npos, "exception omitted the Lua traceback");
        scripts.stop();
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << exception.what() << '\n';
        return 1;
    }
}
