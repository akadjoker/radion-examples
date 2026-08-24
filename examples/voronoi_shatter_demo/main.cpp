// VoronoiShatterDemo - visual check for Radion::Geometry::VoronoiShatter.
//
// Not a physics demo: the shards are drawn with DebugDraw3D only, exploded
// outward from the source box's centre so the individual convex cells are
// readable. It exists to see the cell decomposition with our own eyes before
// anything spawns a RigidBody per shard.

#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "VoronoiShatter.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/RigidBody.h"

#include "common.h"

#include <cstdlib>
#include <deque>
#include <random>

using namespace Radion;
using namespace Radion::Geometry;
using namespace Radion::Physics;

namespace
{

constexpr f32 kSceneRadius = 20.0f;

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = 0.0f;
    material.paramsDirty = true;
    return material;
}

// The 8 corners of a box with the given half-extents, centred at the
// origin - the shape VoronoiShatter is asked to shatter.
void buildBoxCorners(const glm::vec3& halfExtents, std::vector<glm::vec3>& outCorners)
{
    outCorners.clear();
    for (int sx = -1; sx <= 1; sx += 2)
        for (int sy = -1; sy <= 1; sy += 2)
            for (int sz = -1; sz <= 1; sz += 2)
                outCorners.push_back(glm::vec3(sx * halfExtents.x, sy * halfExtents.y,
                                               sz * halfExtents.z));
}

void generateVoronoiPoints(const glm::vec3& halfExtents, int count, std::mt19937& rng,
                           std::vector<glm::vec3>& outPoints)
{
    std::uniform_real_distribution<f32> distX(-halfExtents.x, halfExtents.x);
    std::uniform_real_distribution<f32> distY(-halfExtents.y, halfExtents.y);
    std::uniform_real_distribution<f32> distZ(-halfExtents.z, halfExtents.z);
    outPoints.clear();
    outPoints.reserve(static_cast<usize>(count));
    for (int i = 0; i < count; i++)
        outPoints.push_back(glm::vec3(distX(rng), distY(rng), distZ(rng)));
}

// Walks one shard's half-edge faces as a triangle fan and draws each
// triangle, offset by `origin` (the box's world position plus the explode
// displacement already folded in).
void drawShard(DebugDraw3D& debug, const Shard& shard, const glm::vec3& origin, Color color,
              bool filled)
{
    const int faceCount = static_cast<int>(shard.faces.size());
    for (int f = 0; f < faceCount; f++)
    {
        const ConvexHullComputer::Edge* edge = &shard.edges[static_cast<usize>(shard.faces[f])];
        int v0 = edge->getSourceVertex();
        int v1 = edge->getTargetVertex();
        edge = edge->getNextEdgeOfFace();
        int v2 = edge->getTargetVertex();
        while (v2 != v0)
        {
            const glm::vec3 a = origin + shard.vertices[static_cast<usize>(v0)];
            const glm::vec3 b = origin + shard.vertices[static_cast<usize>(v1)];
            const glm::vec3 c = origin + shard.vertices[static_cast<usize>(v2)];
            debug.triangle(a, b, c, color, filled);
            if (!filled)
            {
                debug.line(a, b, color);
                debug.line(b, c, color);
                debug.line(c, a, color);
            }
            edge = edge->getNextEdgeOfFace();
            v1 = v2;
            v2 = edge->getTargetVertex();
        }
    }
}

// Points to seed a shatter with: `count` uniform in the box, plus `extra`
// clustered close to `impactPoint` (box-local space) so the crack pattern
// reads as centred on where the ball actually hit, not purely random.
void generateImpactVoronoiPoints(const glm::vec3& halfExtents, int count, int extra,
                                 const glm::vec3& impactPoint, std::mt19937& rng,
                                 std::vector<glm::vec3>& outPoints)
{
    generateVoronoiPoints(halfExtents, count, rng, outPoints);
    const f32 clusterRadius = 0.25f * glm::min(halfExtents.x, glm::min(halfExtents.y, halfExtents.z));
    std::normal_distribution<f32> jitter(0.0f, clusterRadius);
    for (int i = 0; i < extra; i++)
    {
        glm::vec3 point = impactPoint + glm::vec3(jitter(rng), jitter(rng), jitter(rng));
        point = glm::clamp(point, -halfExtents, halfExtents);
        outPoints.push_back(point);
    }
}

// Same triangle-fan walk as drawShard(), but under a full rigid-body
// transform instead of a plain offset - what a fallen shard needs once it
// has rotated away from its assembled orientation.
void drawShardTransformed(DebugDraw3D& debug, const Shard& shard, const glm::mat4& transform,
                          Color color, bool filled)
{
    const int faceCount = static_cast<int>(shard.faces.size());
    for (int f = 0; f < faceCount; f++)
    {
        const ConvexHullComputer::Edge* edge = &shard.edges[static_cast<usize>(shard.faces[f])];
        int v0 = edge->getSourceVertex();
        int v1 = edge->getTargetVertex();
        edge = edge->getNextEdgeOfFace();
        int v2 = edge->getTargetVertex();
        while (v2 != v0)
        {
            const glm::vec3 a = glm::vec3(transform * glm::vec4(shard.vertices[static_cast<usize>(v0)], 1.0f));
            const glm::vec3 b = glm::vec3(transform * glm::vec4(shard.vertices[static_cast<usize>(v1)], 1.0f));
            const glm::vec3 c = glm::vec3(transform * glm::vec4(shard.vertices[static_cast<usize>(v2)], 1.0f));
            debug.triangle(a, b, c, color, filled);
            if (!filled)
            {
                debug.line(a, b, color);
                debug.line(b, c, color);
                debug.line(c, a, color);
            }
            edge = edge->getNextEdgeOfFace();
            v1 = v2;
            v2 = edge->getTargetVertex();
        }
    }
}

f32 boxVolume(const glm::vec3& halfExtents)
{
    return 8.0f * halfExtents.x * halfExtents.y * halfExtents.z;
}

// Filled in by onSolidBoxContact() during world.update(), read by the main
// loop right after - the callback only records, the loop is where spawning
// and removing bodies happens, same split box_physics's EventCounts uses.
struct ImpactRecord
{
    u32 targetId = 0;
    bool hit = false;
    glm::vec3 point{0.0f};
};

void onSolidBoxContact(const ContactEventInfo& info, void* userData)
{
    ImpactRecord& record = *static_cast<ImpactRecord*>(userData);
    if (record.hit || info.event != ContactEvent::Enter)
        return;
    if (info.bodyA != record.targetId && info.bodyB != record.targetId)
        return;
    record.hit = true;
    record.point = info.point;
}

// Preview: static shard preview, editing shape/point count, nothing in the
// physics world yet. Solid: one intact BoxShape body, waiting to be shot.
// Shattered: the solid body is gone, its shards are falling ConvexHullShape
// bodies (whether that happened from a ball impact or the manual Drop!).
enum class DemoState
{
    Preview,
    Solid,
    Shattered
};

// One dynamic body per shard, spawned assembled at the source box's world
// position - no explode displacement, so Drop! lets gravity and collision do
// the separating instead of starting pre-exploded.
struct ShardBody
{
    ConvexHullShape* shape = nullptr;
    RigidBody* body = nullptr;
};

void regenerateShards(const glm::vec3& halfExtents, const std::vector<glm::vec3>& boxCorners,
                      int pointCount, std::mt19937& rng, std::vector<glm::vec3>& voronoiPoints,
                      std::vector<Shard>& shards)
{
    generateVoronoiPoints(halfExtents, pointCount, rng, voronoiPoints);
    VoronoiShatter::shatter(boxCorners, voronoiPoints, shards);
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Voronoi Shatter";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(kSceneRadius * 0.5f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, kSceneRadius * 0.4f, kSceneRadius * 1.2f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.5f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kSceneRadius);

    const MeshHandle groundMesh = assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f,
                                                      16, 16, 8.0f);
    if (!groundMesh.valid())
    {
        Log::error("VoronoiShatterDemo: ground mesh failed to upload");
        return 1;
    }
    GameObject* groundObject = scene.createGameObject("Ground");
    MeshRenderer* groundRenderer = groundObject->addComponent<MeshRenderer>(groundMesh);
    groundRenderer->setMaterialOverride(0, makeLit(glm::vec3(0.62f, 0.63f, 0.66f), 0.9f));
    groundObject->setStatic(true);

    scene.rebuildStaticIndex();

    const glm::vec3 boxOrigin(0.0f, 4.0f, 0.0f);
    // A cube gives chunky, block-like shards; a pane (small z) gives glass-
    // like slivers. Same algorithm both times - only the source proportions
    // change, so this slider is here to make that visible rather than told.
    glm::vec3 boxHalfExtents(2.0f, 2.0f, 2.0f);

    std::vector<glm::vec3> boxCorners;
    buildBoxCorners(boxHalfExtents, boxCorners);

    std::mt19937 rng(1);
    int pointCount = 12;
    f32 explodeAmount = 1.5f;
    bool filled = true;
    bool showWireBox = true;

    std::vector<glm::vec3> voronoiPoints;
    std::vector<Shard> shards;
    regenerateShards(boxHalfExtents, boxCorners, pointCount, rng, voronoiPoints, shards);

    // Drop! hands the assembled preview to physics: one ConvexHullShape and
    // one dynamic RigidBody per shard, spawned at its assembled position with
    // no explode displacement, so they start touching and fall apart under
    // gravity and collision rather than starting pre-exploded.
    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);

    BoxShape groundShape(glm::vec3(kSceneRadius, 0.5f, kSceneRadius));
    RigidBody groundBody;
    groundBody.setBodyType(BodyType::Static);
    groundBody.setPosition(glm::vec3(0.0f, -0.5f, 0.0f));
    {
        BodyEntry entry;
        entry.body = &groundBody;
        entry.shape = &groundShape;
        entry.friction = 0.7f;
        world.addBody(entry);
    }

    // Deques, not vectors: PhysicsWorld holds raw pointers to these, and a
    // vector that reallocates on the next Drop!/Fire would leave every one
    // of them dangling.
    std::deque<ConvexHullShape> shardShapes;
    std::deque<RigidBody> shardRigidBodies;
    std::vector<u32> shardBodyIds;
    DemoState state = DemoState::Preview;

    BoxShape solidBoxShape(boxHalfExtents);
    RigidBody solidBoxBody;
    u32 solidBoxBodyId = 0;
    bool solidBoxBodyValid = false;

    ImpactRecord impactRecord;
    world.setEventCallback(&onSolidBoxContact, &impactRecord);

    std::deque<SphereShape> ballShapes;
    std::deque<RigidBody> ballRigidBodies;
    std::vector<u32> ballBodyIds;
    f32 ballRadius = 0.35f;
    f32 ballSpeed = 18.0f;
    f32 shatterImpulse = 6.0f;
    int impactPointCount = 6;

    // Spawns the shards already flying apart from `impactPoint` (box-local),
    // inheriting `sourceVelocity` (the solid box's velocity at the moment of
    // impact) plus a radial impulse per shard scaled by distance from the
    // impact - the same "push outward from a point" idea a plain explosion
    // debris spawn would use, just triggered by a real collision here.
    auto spawnShards = [&](const glm::vec3& impactPoint, const glm::vec3& sourceVelocity)
    {
        shardShapes.clear();
        shardRigidBodies.clear();
        shardBodyIds.clear();
        for (const Shard& shard : shards)
        {
            shardShapes.emplace_back(shard);
            ConvexHullShape& shape = shardShapes.back();

            const f32 mass = glm::max(shard.volume, 0.01f);
            shardRigidBodies.emplace_back();
            RigidBody& body = shardRigidBodies.back();
            body.setMass(mass);
            body.setInertiaTensor(shape.inertia(mass));
            body.setPosition(boxOrigin + shard.centroid);
            body.setDamping(0.999f, 0.999f);
            body.setVelocity(sourceVelocity);

            BodyEntry entry;
            entry.body = &body;
            entry.shape = &shape;
            entry.friction = 0.6f;
            entry.restitution = 0.05f;
            shardBodyIds.push_back(world.addBody(entry));

            const glm::vec3 away = shard.centroid - impactPoint;
            const f32 distance = glm::length(away);
            if (distance > 1e-4f && shatterImpulse > 0.0f)
                body.applyImpulseAtPoint((away / distance) * shatterImpulse * mass,
                                         body.position());
        }
        state = DemoState::Shattered;
    };

    // Manual Drop! - the whole box shatters at once, centred on itself, no
    // ball involved.
    auto dropShards = [&]()
    {
        spawnShards(glm::vec3(0.0f), glm::vec3(0.0f));
    };

    auto armSolidBox = [&]()
    {
        solidBoxBody = RigidBody();
        solidBoxBody.setBodyType(BodyType::Dynamic);
        solidBoxBody.setMass(boxVolume(boxHalfExtents));
        solidBoxBody.setInertiaTensor(solidBoxShape.inertia(solidBoxBody.mass()));
        solidBoxBody.setPosition(boxOrigin);
        solidBoxBody.setDamping(0.999f, 0.999f);

        BodyEntry entry;
        entry.body = &solidBoxBody;
        entry.shape = &solidBoxShape;
        entry.friction = 0.6f;
        entry.restitution = 0.1f;
        solidBoxBodyId = world.addBody(entry);
        solidBoxBodyValid = true;
        impactRecord.targetId = solidBoxBodyId;
        impactRecord.hit = false;
        state = DemoState::Solid;
    };

    auto fireBall = [&](const glm::vec3& origin, const glm::vec3& velocity)
    {
        ballShapes.emplace_back(ballRadius);
        ballRigidBodies.emplace_back();
        RigidBody& body = ballRigidBodies.back();
        body.setMass(4.0f / 3.0f * 3.1415927f * ballRadius * ballRadius * ballRadius);
        body.setInertiaTensor(ballShapes.back().inertia(body.mass()));
        body.setPosition(origin);
        body.setVelocity(velocity);
        body.setDamping(0.999f, 0.999f);

        BodyEntry entry;
        entry.body = &body;
        entry.shape = &ballShapes.back();
        entry.friction = 0.4f;
        entry.restitution = 0.3f;
        ballBodyIds.push_back(world.addBody(entry));
    };

    auto resetAll = [&]()
    {
        for (u32 id : shardBodyIds)
            world.removeBody(id);
        shardBodyIds.clear();
        shardRigidBodies.clear();
        shardShapes.clear();

        if (solidBoxBodyValid)
        {
            world.removeBody(solidBoxBodyId);
            solidBoxBodyValid = false;
        }

        for (u32 id : ballBodyIds)
            world.removeBody(id);
        ballBodyIds.clear();
        ballRigidBodies.clear();
        ballShapes.clear();

        impactRecord.hit = false;
        state = DemoState::Preview;
    };

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        if (Input::isKeyPressed(KEY_R) && state == DemoState::Preview)
            regenerateShards(boxHalfExtents, boxCorners, pointCount, rng, voronoiPoints, shards);

        if (state == DemoState::Solid && Input::isKeyPressed(KEY_SPACE))
        {
            const glm::vec3 origin = cameraObject->globalPosition();
            fireBall(origin, cameraObject->forward() * ballSpeed);
        }

        if (state != DemoState::Preview)
            world.update(deltaTime);

        // onSolidBoxContact() only records the first touch during
        // world.update() above; spawning/removing bodies happens here,
        // outside the step, same as box_physics keeps its EventCounts read
        // separate from the callback that fills it.
        if (state == DemoState::Solid && solidBoxBodyValid && impactRecord.hit)
        {
            const glm::vec3 impactLocal = glm::clamp(impactRecord.point - solidBoxBody.position(),
                                                      -boxHalfExtents, boxHalfExtents);
            const glm::vec3 sourceVelocity = solidBoxBody.velocity();

            generateImpactVoronoiPoints(boxHalfExtents, pointCount, impactPointCount, impactLocal, rng,
                                        voronoiPoints);
            VoronoiShatter::shatter(boxCorners, voronoiPoints, shards);

            world.removeBody(solidBoxBodyId);
            solidBoxBodyValid = false;
            spawnShards(impactLocal, sourceVelocity);
        }

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        // Before render(), never after: Engine::update() clears the debug
        // draw list at the top of the frame.
        DebugDraw3D& debug = DebugDraw();

        f32 shardVolumeSum = 0.0f;
        for (usize i = 0; i < shards.size(); i++)
        {
            const Shard& shard = shards[i];
            shardVolumeSum += shard.volume;

            const Color color =
                Color::fromHSV(360.0f * static_cast<f32>(i) / glm::max<f32>(1.0f, static_cast<f32>(shards.size())),
                               0.65f, 0.95f);
            if (state == DemoState::Shattered)
            {
                drawShardTransformed(debug, shard, shardRigidBodies[i].transform(), color, filled);
            }
            else if (state == DemoState::Preview)
            {
                const glm::vec3 offsetDir = glm::length(shard.centroid) > 1e-5f
                                                ? glm::normalize(shard.centroid)
                                                : glm::vec3(0.0f);
                const glm::vec3 origin =
                    boxOrigin + shard.centroid + offsetDir * explodeAmount;
                drawShard(debug, shard, origin, color, filled);
            }
        }

        if (state == DemoState::Solid && solidBoxBodyValid)
            solidBoxShape.debugDraw(solidBoxBody.transform(), Color(220, 220, 230, 255));

        for (usize i = 0; i < ballRigidBodies.size(); i++)
            ballShapes[i].debugDraw(ballRigidBodies[i].transform(), Color(255, 210, 60, 255));

        if (showWireBox && state == DemoState::Preview)
        {
            AABB box;
            box.min = boxOrigin - boxHalfExtents;
            box.max = boxOrigin + boxHalfExtents;
            debug.box(box, Color::White);
        }

        engine.render(scene);

        const f32 sourceVolume = boxVolume(boxHalfExtents);

        ImGui::Begin("Voronoi Shatter");
        ImGui::Text("Box: %d shard(s) from %d Voronoi point(s)", static_cast<int>(shards.size()),
                    pointCount);
        ImGui::Text("Volume: source %.4f  shards %.4f  (delta %.5f)", static_cast<double>(sourceVolume),
                    static_cast<double>(shardVolumeSum),
                    static_cast<double>(shardVolumeSum - sourceVolume));
        ImGui::Separator();
        if (state == DemoState::Preview)
        {
            ImGui::TextUnformatted("Same algorithm, different source proportions:");
            bool shapeChanged = false;
            shapeChanged |= ImGui::SliderFloat3("box half-extents", &boxHalfExtents.x, 0.02f, 3.0f);
            if (ImGui::Button("Chunky cube"))
            {
                boxHalfExtents = glm::vec3(2.0f, 2.0f, 2.0f);
                shapeChanged = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Glass pane"))
            {
                boxHalfExtents = glm::vec3(2.0f, 2.0f, 0.05f);
                shapeChanged = true;
            }
            if (shapeChanged)
            {
                buildBoxCorners(boxHalfExtents, boxCorners);
                solidBoxShape = BoxShape(boxHalfExtents);
                regenerateShards(boxHalfExtents, boxCorners, pointCount, rng, voronoiPoints, shards);
            }
            ImGui::Separator();
            if (ImGui::SliderInt("voronoi points", &pointCount, 1, 40))
                regenerateShards(boxHalfExtents, boxCorners, pointCount, rng, voronoiPoints, shards);
            ImGui::SliderFloat("explode amount", &explodeAmount, 0.0f, 4.0f);
            ImGui::Checkbox("filled", &filled);
            ImGui::Checkbox("source box wireframe", &showWireBox);
            if (ImGui::Button("Regenerate (R)"))
                regenerateShards(boxHalfExtents, boxCorners, pointCount, rng, voronoiPoints, shards);
        }
        else
        {
            ImGui::Checkbox("filled", &filled);
            ImGui::Text("Bodies %zu   contacts %zu", world.bodyCount(), world.contactCount());
        }
        if (state == DemoState::Solid)
        {
            ImGui::Separator();
            ImGui::TextUnformatted("Aim with the camera, Space or Fire! throws the ball.");
            ImGui::SliderFloat("ball speed", &ballSpeed, 2.0f, 60.0f);
            ImGui::SliderFloat("ball radius", &ballRadius, 0.1f, 1.0f);
            ImGui::SliderInt("impact-clustered points", &impactPointCount, 0, 20);
            ImGui::SliderFloat("shatter impulse", &shatterImpulse, 0.0f, 30.0f);
            if (ImGui::Button("Fire! (Space)"))
                fireBall(cameraObject->globalPosition(), cameraObject->forward() * ballSpeed);
        }
        ImGui::Separator();
        if (state == DemoState::Preview)
        {
            if (ImGui::Button("Drop!"))
                dropShards();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Spawns one dynamic RigidBody + ConvexHullShape per shard, "
                                  "assembled - no explode - and hands control to physics.");
            ImGui::SameLine();
            if (ImGui::Button("Arm solid box"))
                armSolidBox();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Spawns ONE intact box body - shoot it with a ball and it "
                                  "shatters from the impact point instead of exploding evenly.");
        }
        else
        {
            if (ImGui::Button("Reset"))
                resetAll();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Removes every spawned body and returns to the static preview.");
        }
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
