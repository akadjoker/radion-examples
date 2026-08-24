#include "AI.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace Radion;
using namespace Radion::AI;

namespace
{
bool finite(const glm::vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite(const glm::quat& q)
{
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) &&
           std::isfinite(q.z);
}

bool validBasis(const Entity& entity)
{
    const glm::vec3 f = entity.forward();
    const glm::vec3 s = entity.side();
    const glm::vec3 u = entity.up();
    constexpr float epsilon = 2e-3f;
    return finite(f) && finite(s) && finite(u) && finite(entity.orientation()) &&
           std::abs(glm::length(f) - 1.0f) < epsilon &&
           std::abs(glm::length(s) - 1.0f) < epsilon &&
           std::abs(glm::length(u) - 1.0f) < epsilon &&
           std::abs(glm::dot(f, s)) < epsilon && std::abs(glm::dot(f, u)) < epsilon &&
           std::abs(glm::dot(s, u)) < epsilon;
}

[[noreturn]] void fail(const char* message, int frame, int agent)
{
    std::cerr << "AI math stress FAILED: " << message << " (frame=" << frame
              << ", agent=" << agent << ")\n";
    std::exit(EXIT_FAILURE);
}
} // namespace

int main()
{
    World world;
    auto* group = new Group(world);
    world.add(*group);

    Entity::Settings settings;
    settings.type = 1;
    settings.maxSpeed = 8.0f;
    settings.maxVelocityChange = 1.5f;
    settings.moveYScalar = 1.0f;
    settings.senseRange = 1000.0f;

    constexpr int agentCount = 64;
    for (int i = 0; i < agentCount; ++i)
    {
        auto* agent = new Entity(world, settings);
        agent->setPosition(glm::vec3(static_cast<float>(i % 8) * 3.0f,
                                     static_cast<float>(i / 8) * 3.0f, 0.0f));
        group->add(*agent);
    }

    // Coincident targets have no direction and therefore must not be
    // classified as ahead, aside or behind.
    SteerLibrary steer(*group->entities().front());
    const glm::vec3 samePosition = group->entities().front()->position();
    if (steer.isAhead(samePosition) || steer.isAside(samePosition) ||
        steer.isBehind(samePosition))
    {
        std::cerr << "AI math stress FAILED: coincident target classification\n";
        return EXIT_FAILURE;
    }

    constexpr int frameCount = 2400;
    constexpr float dt = 1.0f / 60.0f;
    for (int frame = 0; frame < frameCount; ++frame)
    {
        for (int i = 0; i < agentCount; ++i)
        {
            Entity& agent = *group->entities()[static_cast<std::size_t>(i)];
            const float t = static_cast<float>(frame) * dt;
            const float phase = static_cast<float>(i) * 0.37f;

            // Includes horizontal turns, reversals and vertical alignment,
            // the cases most likely to expose a bad cross/normalize operation.
            glm::vec3 velocity(std::sin(t * 3.1f + phase),
                               std::sin(t * 5.7f + phase * 2.0f),
                               std::cos(t * 2.3f - phase));
            if ((frame + i) % 97 == 0)
                velocity = glm::vec3(0.0f, 1.0f, 0.0f);
            agent.setVelocity(glm::normalize(velocity) * 4.0f);
            agent.alignWithVelocity();
            if (!validBasis(agent))
                fail("invalid orientation basis", frame, i);
        }

        world.iterate(dt);
        for (int i = 0; i < agentCount; ++i)
        {
            const Entity& agent = *group->entities()[static_cast<std::size_t>(i)];
            if (!finite(agent.position()) || !finite(agent.velocity()) ||
                !validBasis(agent) || agent.speed() > settings.maxSpeed + 1e-3f)
                fail("non-finite state or speed limit exceeded", frame, i);
        }
    }

    std::cout << "AI math stress passed: " << agentCount << " agents x " << frameCount
              << " frames\n";
    return EXIT_SUCCESS;
}
