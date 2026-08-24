#include "PCH.h"

#include "AssetManager.h"
#include "Camera.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Log.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "character/CharacterRigidBody.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/RigidBody.h"

#include <cmath>
#include <deque>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <vector>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

void addTri(MeshData& m, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
{
    const glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a));
    const u32 base = static_cast<u32>(m.positions.size());
    m.positions.push_back(a);
    m.positions.push_back(b);
    m.positions.push_back(c);
    m.normals.push_back(normal);
    m.normals.push_back(normal);
    m.normals.push_back(normal);
    m.uvs.push_back(glm::vec2(0.0f, 0.0f));
    m.uvs.push_back(glm::vec2(1.0f, 0.0f));
    m.uvs.push_back(glm::vec2(0.0f, 1.0f));
    m.indices.push_back(base + 0);
    m.indices.push_back(base + 1);
    m.indices.push_back(base + 2);
}

void addQuad(MeshData& m, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c,
             const glm::vec3& d)
{
    addTri(m, a, b, c);
    addTri(m, a, c, d);
}

void addBox(MeshData& m, const glm::vec3& min, const glm::vec3& max)
{
    const glm::vec3 A(min.x, min.y, min.z), B(max.x, min.y, min.z);
    const glm::vec3 C(max.x, min.y, max.z), D(min.x, min.y, max.z);
    const glm::vec3 E(min.x, max.y, min.z), F(max.x, max.y, min.z);
    const glm::vec3 G(max.x, max.y, max.z), H(min.x, max.y, max.z);
    addQuad(m, A, B, C, D);
    addQuad(m, H, G, F, E);
    addQuad(m, A, E, F, B);
    addQuad(m, D, G, H, C);
    addQuad(m, A, D, H, E);
    addQuad(m, B, F, G, C);
}

void buildLevel(MeshData& out)
{
    addQuad(out, glm::vec3(-60, 0, -60), glm::vec3(-60, 0, 60), glm::vec3(60, 0, 60),
            glm::vec3(60, 0, -60));

    const f32 stepRise = 0.3f;
    const f32 stepDepth = 0.5f;
    for (u32 i = 0; i < 6; ++i)
    {
        const f32 x0 = 10.0f + static_cast<f32>(i) * stepDepth;
        const f32 y0 = static_cast<f32>(i) * stepRise;
        addBox(out, glm::vec3(x0, y0, -2.5f), glm::vec3(x0 + stepDepth, y0 + stepRise, 2.5f));
    }

    const glm::vec3 r0(-30, 0, 12), r1(-10, 4, 12), r2(-10, 4, 16), r3(-30, 0, 16);
    addQuad(out, r0, r3, r2, r1);

    addBox(out, glm::vec3(-20, 0, -15), glm::vec3(-17, 3, -12));
    addBox(out, glm::vec3(0, 0, -20), glm::vec3(4, 5, -16));
    addBox(out, glm::vec3(25, 0, 0), glm::vec3(27, 2, 2));
    addBox(out, glm::vec3(-5, 0, 25), glm::vec3(0, 1, 30));

    addBox(out, glm::vec3(15, 0, 20), glm::vec3(19, 1.5f, 24));
}

Material makeLit(const glm::vec3& color, f32 roughness, f32 metallic)
{
    Material material;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = metallic;
    material.flags |= MaterialCastShadow | MaterialReceiveShadow | MaterialLit;
    return material;
}

void applyMaterial(MeshRenderer* renderer, Material material)
{
    MaterialManager& materials = MaterialManager::getSingleton();
    materials.resolvePipeline(material, Assets().getMesh(renderer->mesh())->colorLayout);
    materials.sync(material);
    renderer->setMaterialOverride(0, material);
}

void drawCapsule(DebugDraw3D& debug, const glm::vec3& feet, f32 radius, f32 height, Color color)
{
    const glm::vec3 top = feet + glm::vec3(0, height, 0);
    debug.line(feet + glm::vec3(0, radius, 0), top - glm::vec3(0, radius, 0), color);
    const f32 pi = 3.14159265358979323846f;
    const u32 segments = 20;
    for (f32 cy : {feet.y + radius, top.y - radius})
    {
        for (u32 i = 0; i < segments; ++i)
        {
            const f32 a0 = static_cast<f32>(i) / segments * 2.0f * pi;
            const f32 a1 = static_cast<f32>(i + 1) / segments * 2.0f * pi;
            debug.line(
                glm::vec3(feet.x + std::cos(a0) * radius, cy, feet.z + std::sin(a0) * radius),
                glm::vec3(feet.x + std::cos(a1) * radius, cy, feet.z + std::sin(a1) * radius),
                color);
        }
    }
}

const char* groundStateName(CharacterRigidBody::GroundState state)
{
    switch (state)
    {
    case CharacterRigidBody::GroundState::OnGround:      return "OnGround";
    case CharacterRigidBody::GroundState::OnSteepGround: return "OnSteepGround";
    case CharacterRigidBody::GroundState::NotSupported:  return "NotSupported";
    case CharacterRigidBody::GroundState::InAir:         return "InAir";
    }
    return "Unknown";
}

struct DynamicBox
{
    RigidBody body;
    GameObject* object = nullptr;
};

void spawnDynamicBox(PhysicsWorld& world, Scene& scene, MeshHandle mesh,
                     const glm::vec3& halfExtents, const glm::vec3& position, f32 mass,
                     const glm::vec3& color, std::deque<BoxShape>& shapes,
                     std::deque<DynamicBox>& boxes)
{
    shapes.emplace_back(halfExtents);
    BoxShape& shape = shapes.back();

    boxes.emplace_back();
    DynamicBox& box = boxes.back();
    box.body.setMass(mass);
    box.body.setInertiaTensor(shape.inertia(mass));
    box.body.setPosition(position);
    box.body.setDamping(0.999f, 0.999f);

    BodyEntry entry;
    entry.body = &box.body;
    entry.shape = &shape;
    entry.friction = 0.6f;
    entry.restitution = 0.05f;
    world.addBody(entry);

    box.object = scene.createGameObject("Box");
    if (MeshRenderer* renderer = box.object->addComponent<MeshRenderer>(mesh))
        renderer->setMaterialOverride(0, makeLit(color, 0.6f, 0.0f));
}

}

int main(int argc, char** argv)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Dynamic Character";
    if (!engine.initialize(config))
        return 1;

#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "assets"
#endif
    FileSystem& files = FileSystem::getSingleton();
    files.addSearchPath(RADION_ASSET_DIR);
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/castel");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/models/castel/textures");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/shaders");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/textures");

    AssetManager& assets = Assets();

    bool useProcedural = false;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--procedural")
            useProcedural = true;

    MeshData levelData;
    if (useProcedural)
    {
        buildLevel(levelData);
        SubMesh sub;
        sub.indexOffset = 0;
        sub.indexCount = static_cast<u32>(levelData.indices.size());
        sub.materialSlot = 0;
        levelData.submeshes.push_back(sub);
    }
    else if (!assets.importMesh("castel.b3d", levelData) || levelData.indices.size() < 3)
    {
        Log::error("CharacterDynamic: could not load castel.b3d");
        return 1;
    }
    assets.computeBounds(levelData);

    constexpr f32 kTargetHeight = 26.0f;
    const glm::vec3 rawSize = levelData.bounds.max - levelData.bounds.min;
    const f32 levelScale = (!useProcedural && rawSize.y > 0.01f) ? kTargetHeight / rawSize.y : 1.0f;
    for (glm::vec3& position : levelData.positions)
        position *= levelScale;
    assets.computeBounds(levelData);
    assets.computeSubMeshBounds(levelData);
    if (levelData.normals.size() != levelData.positions.size())
        assets.computeNormals(levelData);
    if (levelData.tangents.size() != levelData.positions.size())
        assets.computeTangents(levelData);
    {
        const glm::vec3 size = levelData.bounds.max - levelData.bounds.min;
        Log::info("CharacterDynamic: %zu triangles, authored %.0f x %.0f x %.0f, scaled by %.4f "
                  "to %.1f x %.1f x %.1f",
                  levelData.indices.size() / 3, static_cast<f64>(rawSize.x),
                  static_cast<f64>(rawSize.y), static_cast<f64>(rawSize.z),
                  static_cast<f64>(levelScale), static_cast<f64>(size.x), static_cast<f64>(size.y),
                  static_cast<f64>(size.z));
    }

    TrimeshShape level(levelData.positions.data(), static_cast<u32>(levelData.positions.size()),
                       levelData.indices.data(), static_cast<u32>(levelData.indices.size()));

    const MeshHandle levelMesh = assets.createMesh(levelData);
    if (!levelMesh.valid())
        return 1;

    Scene scene;
    GameObject* levelObject = scene.createGameObject("Level");
    MeshRenderer* levelRenderer = levelObject->addComponent<MeshRenderer>(levelMesh);
    levelObject->setStatic(true);
    (void)levelRenderer;

    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -20.0f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);

    RigidBody levelBody;
    levelBody.setBodyType(BodyType::Static);
    levelBody.setPosition(glm::vec3(0.0f));

    BodyEntry levelEntry;
    levelEntry.body = &levelBody;
    levelEntry.shape = &level;
    levelEntry.friction = 0.8f;
    world.addBody(levelEntry);

    GameObject* playerObject = scene.createGameObject("Player");
    MeshRenderer* playerRenderer = playerObject->addComponent<MeshRenderer>(MeshHandle());

    CharacterRigidBody character;
    character.setShape(0.5f, 1.0f);
    character.setMaxSlopeAngle(45.0f);
    character.setFriction(0.5f);
    character.setMass(80.0f);

    const glm::vec3 spawn(levelData.bounds.center().x, levelData.bounds.max.y + 8.0f,
                          levelData.bounds.center().z);
    character.addToWorld(world, spawn);

    const f32 capsuleRadius = character.radius();
    const f32 capsuleHeight = character.height() + 2.0f * capsuleRadius;
    const MeshHandle capsuleMesh =
        assets.createCapsule(capsuleRadius, capsuleHeight - 2.0f * capsuleRadius, 8, 16);
    playerRenderer->setMesh(capsuleMesh);
    applyMaterial(playerRenderer, makeLit(glm::vec3(0.2f, 0.75f, 0.55f), 0.5f, 0.0f));

    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    std::deque<BoxShape> boxShapes;
    std::deque<DynamicBox> boxes;
    const glm::vec3 boxPalette[6] = {
        glm::vec3(0.85f, 0.32f, 0.24f), glm::vec3(0.30f, 0.58f, 0.85f),
        glm::vec3(0.42f, 0.78f, 0.35f), glm::vec3(0.95f, 0.72f, 0.22f),
        glm::vec3(0.70f, 0.45f, 0.82f), glm::vec3(0.35f, 0.80f, 0.78f)};
    const glm::vec3 boxOffsets[6] = {
        glm::vec3(2.0f, 0.0f, 0.0f),  glm::vec3(3.0f, 0.2f, 1.5f),  glm::vec3(3.0f, 0.4f, -1.5f),
        glm::vec3(4.5f, 0.6f, 0.0f),  glm::vec3(1.0f, 0.8f, 3.0f),  glm::vec3(1.0f, 1.0f, -3.0f)};
    for (u32 i = 0; i < 6; ++i)
        spawnDynamicBox(world, scene, boxMesh, glm::vec3(0.4f), spawn + boxOffsets[i], 4.0f,
                        boxPalette[i], boxShapes, boxes);

    scene.rebuildStaticIndex();

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    sunObject->lookAt(glm::vec3(-0.4f, -0.8f, -0.35f));

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    const f32 worldRadius = glm::length(levelData.bounds.max - levelData.bounds.min);
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, glm::max(worldRadius * 4.0f, 100.0f));
    scene.setActiveCamera(camera);

    bool showCapsule = true;
    bool showGroundNormal = true;
    bool showColliders = false;
    f32 moveSpeed = 6.0f;
    f32 runSpeed = 12.0f;
    f32 jumpSpeed = 8.0f;
    f32 characterMass = 80.0f;
    f32 characterFriction = 0.5f;
    f32 maxSlopeAngle = 45.0f;
    f32 maxSeparation = 0.05f;
    f32 cameraDistance = 6.0f;
    f32 cameraHeight = 1.6f;
    f32 cameraRadius = 0.25f;
    f32 cameraSmoothing = 10.0f;
    bool cameraCollide = true;
    bool firstPerson = false;
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    glm::vec3 smoothEye =
        spawn + glm::vec3(0.0f, cameraHeight, 0.0f) - glm::vec3(0.0f, 0.0f, cameraDistance);
    f32 smoothEyeY = spawn.y + 1.8f;

    scene.update(0.0f);

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        if (Input::isMouseDown(RIGHT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const glm::vec2 md = Input::getMouseDelta();
            yaw -= md.x * 0.0035f;
            pitch -= md.y * 0.0035f;
            pitch = glm::clamp(pitch, -1.3f, 1.3f);
        }

        const glm::vec3 forward(std::sin(yaw), 0.0f, std::cos(yaw));
        const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
        glm::vec3 direction(0.0f);
        if (Input::isKeyDown(KEY_W))
            direction += forward;
        if (Input::isKeyDown(KEY_S))
            direction -= forward;
        if (Input::isKeyDown(KEY_D))
            direction += right;
        if (Input::isKeyDown(KEY_A))
            direction -= right;
        if (glm::dot(direction, direction) > 0.0f)
            direction = glm::normalize(direction);
        const f32 speed = Input::isKeyDown(KEY_LEFT_SHIFT) ? runSpeed : moveSpeed;
        const bool jumpPressed = Input::isKeyPressed(KEY_SPACE);

        if (Input::isKeyPressed(KEY_F))
            firstPerson = !firstPerson;
        if (Input::isKeyPressed(KEY_R))
        {
            character.removeFromWorld();
            character.addToWorld(world, spawn);
            character.setMaxSlopeAngle(maxSlopeAngle);
            character.setFriction(characterFriction);
            character.setMass(characterMass);
            character.setLinearVelocity(glm::vec3(0.0f));
            smoothEyeY = spawn.y + 1.8f;
            smoothEye =
                spawn + glm::vec3(0.0f, cameraHeight, 0.0f) - glm::vec3(0.0f, 0.0f, cameraDistance);
        }

        glm::vec3 desiredVelocity = speed * direction;
        const glm::vec3 currentVelocity = character.linearVelocity();
        if (glm::dot(desiredVelocity, desiredVelocity) < 1.0e-8f || currentVelocity.y < 0.0f ||
            !character.isSupported())
            desiredVelocity.y = currentVelocity.y;
        glm::vec3 newVelocity = 0.75f * currentVelocity + 0.25f * desiredVelocity;
        if (jumpPressed && character.groundState() == CharacterRigidBody::GroundState::OnGround)
            newVelocity.y += jumpSpeed;
        character.setLinearVelocity(newVelocity);

        world.update(dt);
        character.postSimulation(maxSeparation);

        const f32 halfHeight = character.height() * 0.5f + character.radius();
        playerObject->setPosition(character.position() - glm::vec3(0.0f, halfHeight, 0.0f));

        for (DynamicBox& box : boxes)
        {
            box.object->setPosition(box.body.position());
            box.object->setRotation(box.body.orientation());
        }

        scene.update(dt);

        const glm::vec3 feet = playerObject->position();
        const f32 k = 1.0f - std::exp(-cameraSmoothing * dt);
        if (firstPerson)
        {
            const glm::vec3 viewDir(std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                                    std::cos(yaw) * std::cos(pitch));
            const f32 targetEyeY = feet.y + character.height() * 0.9f;
            smoothEyeY += (targetEyeY - smoothEyeY) * k;
            const glm::vec3 eye(feet.x, smoothEyeY, feet.z);
            cameraObject->setPosition(eye);
            cameraObject->lookAt(eye + viewDir);
            playerObject->setVisible(false);
        }
        else
        {
            const glm::vec3 camDir(std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                                   std::cos(yaw) * std::cos(pitch));
            const glm::vec3 anchor = feet + glm::vec3(0.0f, cameraHeight, 0.0f);
            const glm::vec3 desired = anchor - camDir * cameraDistance;
            const glm::vec3 collided =
                cameraCollide ? level.slideCamera(anchor, desired, cameraRadius) : desired;
            smoothEye += (collided - smoothEye) * k;
            cameraObject->setPosition(smoothEye);
            cameraObject->lookAt(feet + glm::vec3(0.0f, 1.0f, 0.0f));
            playerObject->setVisible(true);
        }

        if (showColliders)
            world.debugDraw();
        if (showCapsule && !firstPerson)
            drawCapsule(DebugDraw(), feet, character.radius(), character.height(), Color::Cyan);
        if (showGroundNormal && character.isSupported())
            DebugDraw().line(feet + glm::vec3(0.0f, 0.05f, 0.0f),
                             feet + character.groundNormal() * 0.8f, Color::Yellow);

        engine.render(scene);

        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(380, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Dynamic Character");
        ImGui::TextWrapped(
            "WASD move, SHIFT run, SPACE jump, RIGHT drag look, F first/third person, R reset.");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Character (rigid body)", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("ground state: %s", groundStateName(character.groundState()));
            const glm::vec3 normal = character.groundNormal();
            ImGui::Text("ground normal (%.2f, %.2f, %.2f)", static_cast<f64>(normal.x),
                        static_cast<f64>(normal.y), static_cast<f64>(normal.z));
            const glm::vec3 velocity = character.linearVelocity();
            ImGui::Text("velocity (%.2f, %.2f, %.2f)", static_cast<f64>(velocity.x),
                        static_cast<f64>(velocity.y), static_cast<f64>(velocity.z));
            const glm::vec3 pos = character.position();
            ImGui::Text("position (%.2f, %.2f, %.2f)", static_cast<f64>(pos.x),
                        static_cast<f64>(pos.y), static_cast<f64>(pos.z));
            ImGui::Separator();

            ImGui::SliderFloat("move speed", &moveSpeed, 1.0f, 20.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Target horizontal speed while walking, world units per second.");
            ImGui::SliderFloat("run speed", &runSpeed, 1.0f, 30.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Target horizontal speed while holding SHIFT.");
            ImGui::SliderFloat("jump speed", &jumpSpeed, 1.0f, 15.0f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Vertical speed added on jump. Only applies while OnGround.");
            if (ImGui::SliderFloat("mass", &characterMass, 10.0f, 200.0f))
                character.setMass(characterMass);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Mass of the character's rigid body. A heavier character pushes "
                                  "light boxes further and is harder for them to push back.");
            if (ImGui::SliderFloat("friction", &characterFriction, 0.0f, 1.0f))
                character.setFriction(characterFriction);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Friction of the character's capsule against everything it "
                                  "touches.");
            if (ImGui::SliderFloat("max slope angle", &maxSlopeAngle, 5.0f, 89.0f))
                character.setMaxSlopeAngle(maxSlopeAngle);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Ground steeper than this reports OnSteepGround instead of "
                                  "OnGround.");
            ImGui::SliderFloat("max separation", &maxSeparation, 0.0f, 0.5f);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("How far postSimulation() reaches past the capsule surface to "
                                  "still count a contact as ground.");
            ImGui::Separator();

            ImGui::Checkbox("draw capsule", &showCapsule);
            ImGui::SameLine();
            ImGui::Checkbox("draw ground normal", &showGroundNormal);
            ImGui::Checkbox("draw physics colliders", &showColliders);
        }

        if (ImGui::CollapsingHeader("Camera"))
        {
            ImGui::SliderFloat("camera distance", &cameraDistance, 2.0f, 15.0f);
            ImGui::SliderFloat("camera height", &cameraHeight, 0.5f, 4.0f);
            ImGui::SliderFloat("camera smoothing", &cameraSmoothing, 1.0f, 30.0f);
            ImGui::Checkbox("camera collide", &cameraCollide);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The camera is a swept sphere from the player's eye to the "
                                  "desired position. A wall on the way pulls it back so it never "
                                  "clips through.");
            ImGui::SliderFloat("camera radius", &cameraRadius, 0.05f, 1.0f);
            ImGui::Checkbox("first person (F)", &firstPerson);
        }

        if (ImGui::CollapsingHeader("World"))
        {
            ImGui::Text("bodies %zu   contacts %zu", world.bodyCount(), world.contactCount());
            ImGui::Text("level triangles %u", level.triangleCount());
        }

        ImGui::End();

        engine.flip();
    }

    character.removeFromWorld();
    if (capsuleMesh.valid())
        assets.destroyMesh(capsuleMesh);

    return 0;
}
