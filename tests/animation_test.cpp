#include "Engine.hpp"

#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace ge;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool near(float actual, float expected) {
    return std::abs(actual - expected) < 0.0005f;
}

bool near(Vec actual, Vec expected) {
    return near(actual.x, expected.x) && near(actual.y, expected.y) && near(actual.z, expected.z);
}

Track translation(unsigned node, Float4 from, Float4 to) {
    return {Track::Translation, Track::Linear, node, {0, 2}, {from, to}};
}

std::shared_ptr<Mesh> rig() {
    auto mesh = std::make_shared<Mesh>();
    mesh->nodes = {{"Root"}, {"Arm", 0, {0, 1, 0}}, {"Hand", 1, {0, 0, 1}},
                   {"Leg", 0, {0, -1, 0}}};
    auto handInverseBind = identity4;
    handInverseBind[13] = -1;
    handInverseBind[14] = -1;
    mesh->skins.push_back({{2}, {handInverseBind}});
    mesh->clips.push_back({"Move", 2, {translation(0, {0, 0, 0}, {0, 0, 4})}});
    mesh->clips.push_back({"Still", 2, {translation(0, {0, 0, 10}, {0, 0, 10})}});
    mesh->clips.push_back({"Reach", 2, {translation(1, {0, 5, 0}, {0, 5, 0}),
                                        translation(3, {0, 9, 0}, {0, 9, 0})}});
    return mesh;
}

void playback() {
    Animator animator(rig());
    Entity actor;
    check(near(animator.bonePosition(actor, "Hand"), {1, 0, 1}), "rest joints include their parents");
    const auto& rest = animator.palette(0).at(0);
    check(rest == identity4, "inverse bind cancels the rest joint global transform");

    animator.play({"Move"});
    animator.advance(0.5f);
    animator.play({"Move"});
    check(near(animator.bonePosition(actor, "Root"), {1, 0, 0}), "same clip preserves phase");
    animator.pause(true);
    animator.advance(1);
    check(near(animator.bonePosition(actor, "Root"), {1, 0, 0}), "pause freezes animation");
    animator.pause(false);
    animator.setSpeed(2);
    animator.advance(1);
    check(near(animator.bonePosition(actor, "Root"), {1, 0, 0}) && !animator.finished(),
          "loop wraps with speed applied to the elapsed time");

    animator.play({"Move", false, 0, 1, true});
    check(near(animator.bonePosition(actor, "Root"), {}), "restart immediately evaluates time zero");
    animator.advance(3);
    animator.advance(3);
    check(animator.current() == "Move" && animator.finished() &&
          near(animator.bonePosition(actor, "Root"), {4, 0, 0}), "one-shot retains the endpoint");
    check(near(animator.palette(0).at(0)[12], 4), "palette maps joint motion to engine X");

    actor.position = {2, 3, 5};
    actor.size = {2, 3, 4};
    actor.rotation.y = 90;
    check(near(animator.bonePosition(actor, "Hand"), {2, 13, 9}), "bone query applies world translation, yaw and scale");
    animator.stop();
    check(animator.current().empty() && near(animator.palette(0).at(0)[12], 0), "stop restores bind pose");
}

void interpolation() {
    auto mesh = rig();
    auto step = translation(0, {}, {0, 0, 8});
    step.interpolation = Track::Step;
    const Track cubic{Track::Translation, Track::Cubic, 1, {0, 2},
                      {{}, {0, 1, 0}, {0, 4, 0}, {}, {0, 1, 0}, {}}};
    constexpr float angle = std::numbers::pi_v<float> / 3;
    const Track rotation{Track::Rotation, Track::Linear, 1, {0, 2},
                         {{0, 0, 0, 1}, {0, -std::sin(angle), 0, -std::cos(angle)}}};
    mesh->clips.push_back({"Interpolate", 2, {step, cubic, rotation}});
    Animator animator(mesh);
    Entity actor;
    animator.play({"Interpolate", false});
    animator.advance(0.5f);
    check(near(animator.bonePosition(actor, "Root"), {}), "STEP holds its preceding key");
    check(near(animator.bonePosition(actor, "Arm"), {0, 0, 2.125f}), "CUBICSPLINE scales tangents by key spacing");
    check(near(animator.bonePosition(actor, "Hand"), {std::cos(angle / 2), -0.5f, 2.125f}),
          "LINEAR quaternion sampling uses shortest-path slerp");
    animator.advance(1.5f);
    check(near(animator.bonePosition(actor, "Root"), {8, 0, 0}), "STEP takes the key at its time");
}

void layers() {
    Animator animator(rig());
    Entity actor;
    animator.play({"Move"});
    animator.advance(0.25f);
    animator.play({"Still", true, 1});
    check(near(animator.bonePosition(actor, "Root"), {0.5f, 0, 0}), "fade starts from the active pose");
    animator.advance(0.5f);
    check(near(animator.bonePosition(actor, "Root"), {5.75f, 0, 0}), "crossfade advances outgoing and incoming clips");
    animator.play({"Move", true, 1});
    check(near(animator.bonePosition(actor, "Root"), {5.75f, 0, 0}), "interrupting a crossfade preserves its current pose");
    animator.advance(1);
    check(near(animator.bonePosition(actor, "Root"), {2, 0, 0}), "crossfade reaches the incoming clip");

    animator.overlay("Reach", "Arm", 0.5f);
    animator.advance(0.25f);
    check(near(animator.bonePosition(actor, "Hand"), {3.5f, 0, 3}) &&
          near(animator.bonePosition(actor, "Leg"), {2.5f, 0, -1}), "overlay fades over only the selected subtree");
    animator.advance(2);
    check(near(animator.bonePosition(actor, "Hand"), {3.5f, 0, 3}), "overlay fades out after its endpoint");
    animator.advance(0.25f);
    check(near(animator.bonePosition(actor, "Hand"), {4, 0, 1}), "overlay releases back to the advancing base clip");

    animator.setSpeed(0);
    animator.overlay("Reach", "Arm", 0.25f);
    animator.pause(true);
    animator.advance(1);
    check(near(animator.bonePosition(actor, "Hand"), {4, 0, 1}), "pause also freezes the overlay");
    animator.pause(false);
    animator.advance(0.25f);
    check(near(animator.bonePosition(actor, "Hand"), {4, 0, 5}), "overlay has its own playback speed");
    animator.advance(2);
    check(near(animator.bonePosition(actor, "Hand"), {4, 0, 1}), "overlay expires while the base stays frozen");
}

void hierarchy() {
    auto mesh = std::make_shared<Mesh>();
    mesh->nodes = {{"Hand", 2, {0, 0, 1}}, {"Root"}, {"Arm", 1, {0, 1, 0}}};
    mesh->nodes[1].matrix[13] = 3;
    Animator animator(mesh);
    Entity actor;
    check(near(animator.bonePosition(actor, "Hand"), {1, 0, 4}),
          "parent nodes may follow children and use matrix transforms");

    auto ambiguous = std::make_shared<Mesh>(*mesh);
    ambiguous->nodes.push_back({"Hand"});
    Animator duplicate(ambiguous);
    bool rejected = false;
    try { duplicate.bonePosition(actor, "Hand"); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "duplicate bone names are ambiguous");
}
} // namespace

int main() {
    try {
        playback();
        interpolation();
        layers();
        hierarchy();
        std::cout << "Skeletal playback, interpolation, crossfade, overlay and palette checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
