// CharacterController demo.
//
// Builds a small level out of hand-made geometry (ground, stairs, a ramp and
// some boxes), bakes it into a TriangleOctree and drops a capsule-shaped
// CharacterController on a player GameObject. WASD moves the player on the
// level, Space jumps, Shift runs, RIGHT mouse looks around, R resets.
//
// The camera is a smoothed third-person follow: it eases toward its target
// position instead of being rigidly attached to the player transform. That is
// what stops the view "bouncing" every time the controller climbs a step -
// the step-up in CharacterController::move() raises the collider by the step
// height in one frame (correct for collision, jarring for a rigid follow), so
// the camera does the smoothing instead.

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
#include "character/CharacterBody.h"
#include "collision/CollisionShape.h"

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <vector>

using namespace Radion;

namespace
{

// ----------------------------------------------------------- level geometry
// Every triangle's normal is derived from its winding, so the octree's face
// normal and the rendered one always agree (a flipped triangle would push the
// character into the surface instead of off it).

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

// Quad (a,b,c,d) wound so cross(b-a, c-a) is the outward normal.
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
    addQuad(m, A, B, C, D); // -Y
    addQuad(m, H, G, F, E); // +Y
    addQuad(m, A, E, F, B); // -Z
    addQuad(m, D, G, H, C); // +Z
    addQuad(m, A, D, H, E); // -X
    addQuad(m, B, F, G, C); // +X
}

void buildLevel(MeshData& out)
{
    // Ground.
    addQuad(out, glm::vec3(-60, 0, -60), glm::vec3(-60, 0, 60), glm::vec3(60, 0, 60),
            glm::vec3(60, 0, -60));

    // Stairs climbing +X from x = 10, six 0.3-high steps the controller can
    // step up one at a time.
    const f32 stepRise = 0.3f;
    const f32 stepDepth = 0.5f;
    for (u32 i = 0; i < 6; ++i)
    {
        const f32 x0 = 10.0f + static_cast<f32>(i) * stepDepth;
        const f32 y0 = static_cast<f32>(i) * stepRise;
        addBox(out, glm::vec3(x0, y0, -2.5f), glm::vec3(x0 + stepDepth, y0 + stepRise, 2.5f));
    }

    // Ramp: gentle slope (atan(4/20) ~ 11 degrees, well under the 45 slope
    // limit) so the controller walks up it without sliding.
    const glm::vec3 r0(-30, 0, 12), r1(-10, 4, 12), r2(-10, 4, 16), r3(-30, 0, 16);
    addQuad(out, r0, r3, r2, r1);

    // Obstacles: a few boxes of different heights.
    addBox(out, glm::vec3(-20, 0, -15), glm::vec3(-17, 3, -12));
    addBox(out, glm::vec3(0, 0, -20), glm::vec3(4, 5, -16));
    addBox(out, glm::vec3(25, 0, 0), glm::vec3(27, 2, 2));
    addBox(out, glm::vec3(-5, 0, 25), glm::vec3(0, 1, 30));

    // A low platform reachable with a jump.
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

// Wireframe of the controller's rounded capsule, drawn with DebugDraw.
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
    // Ground normal (yellow), when the character is standing on something.
}

} // namespace

int main(int argc, char** argv)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion CharacterController";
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

    // ----------------------------------------------------------------- level
    //
    // Two levels, chosen at startup with --procedural. The point is being
    // able to change ONE thing at a time: the procedural one is clean,
    // consistently wound, closed geometry, so a controller that misbehaves
    // there is the controller's fault, and one that only misbehaves on the
    // castle is reading a mesh with 23 flipped triangles and mostly open
    // surfaces. Comparing a different controller on a different level says
    // nothing about either.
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
        Log::error("CastleCharacter: could not load castel.b3d");
        return 1;
    }
    assets.computeBounds(levelData);

    // The model is authored 1792 x 1288 x 1920 units across - a character two
    // units tall is 0.16% of that, an ant in a castle. Every doorway becomes
    // a cliff and the far plane cuts the building in half.
    //
    // Brought to human units on load rather than by scaling the character:
    // the collider, the sweep and the solver all run at sane magnitudes, and
    // the demo matches every other one in the repo.
    constexpr f32 kTargetHeight = 26.0f;
    const glm::vec3 rawSize = levelData.bounds.max - levelData.bounds.min;
    // The procedural level is already authored in human units; only an
    // imported model needs rescuing.
    const f32 levelScale = (!useProcedural && rawSize.y > 0.01f) ? kTargetHeight / rawSize.y : 1.0f;
    for (glm::vec3& position : levelData.positions)
        position *= levelScale;
    // Both, and in this order. computeBounds only refreshes the whole-mesh
    // box; every submesh keeps the one the importer gave it, and frustum
    // culling then throws away pieces whose stale box sits where the geometry
    // no longer is - parts of the model vanish depending on where you look.
    assets.computeBounds(levelData);
    assets.computeSubMeshBounds(levelData);
    // Uniform scale leaves normal directions alone, but the model may have
    // arrived without any; without them everything lights flat.
    if (levelData.normals.size() != levelData.positions.size())
        assets.computeNormals(levelData);
    if (levelData.tangents.size() != levelData.positions.size())
        assets.computeTangents(levelData);
    {
        const glm::vec3 size = levelData.bounds.max - levelData.bounds.min;
        Log::info("CastleCharacter: %zu triangles, authored %.0f x %.0f x %.0f, scaled by %.4f "
                  "to %.1f x %.1f x %.1f",
                  levelData.indices.size() / 3, static_cast<f64>(rawSize.x),
                  static_cast<f64>(rawSize.y), static_cast<f64>(rawSize.z),
                  static_cast<f64>(levelScale), static_cast<f64>(size.x), static_cast<f64>(size.y),
                  static_cast<f64>(size.z));
    }

    // The collider is built from the same triangles that are drawn, so what
    // the character walks on and what is on screen cannot disagree.
    Physics::TrimeshShape level(
        levelData.positions.data(), static_cast<u32>(levelData.positions.size()),
        levelData.indices.data(), static_cast<u32>(levelData.indices.size()));
    const glm::mat4 levelTransform(1.0f);

    const MeshHandle levelMesh = assets.createMesh(levelData);
    if (!levelMesh.valid())
        return 1;

    Scene scene;
    GameObject* levelObject = scene.createGameObject("Level");
    MeshRenderer* levelRenderer = levelObject->addComponent<MeshRenderer>(levelMesh);
    levelObject->setStatic(true);
    scene.rebuildStaticIndex();
    (void)levelRenderer;

    // ---------------------------------------------------------------- player
    GameObject* playerObject = scene.createGameObject("Player");
    MeshRenderer* playerRenderer = playerObject->addComponent<MeshRenderer>(MeshHandle());

    Physics::CharacterBody character;
    character.setShape(0.5f, 1.0f);
    character.setStepOffset(0.35f);
    character.setSlopeLimit(45.0f);
    character.setGravity(-20.0f);
    character.setMaxFallSpeed(-50.0f);
    // Dropped in from above the castle's own bounds, so it lands wherever the
    // model actually is rather than at a guessed height.
    const glm::vec3 spawn(levelData.bounds.center().x, levelData.bounds.max.y + 8.0f,
                          levelData.bounds.center().z);
    character.teleport(spawn);

    // The visual capsule follows the controller's radius/height; rebuilt when
    // the panel sliders change them.
    MeshHandle capsuleMesh;
    f32 capsuleRadius = 0.5f;
    f32 capsuleHeight = 4.0f;
    const auto rebuildCapsule = [&]()
    {
        if (capsuleMesh.valid())
            assets.destroyMesh(capsuleMesh);
        // createCapsule's height is the cylindrical body centre-to-centre;
        // the controller's height is the whole ellipsoid including the caps.
        const f32 body = glm::max(0.05f, capsuleHeight - 2.0f * capsuleRadius);
        capsuleMesh = assets.createCapsule(capsuleRadius, body, 8, 16);
        playerRenderer->setMesh(capsuleMesh);
        applyMaterial(playerRenderer, makeLit(glm::vec3(0.2f, 0.75f, 0.55f), 0.5f, 0.0f));
    };
    rebuildCapsule();

    // ------------------------------------------------------------------ sun
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    sunObject->lookAt(glm::vec3(-0.4f, -0.8f, -0.35f));

    // ----------------------------------------------------------------- camera
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    // Far plane from the model, not a constant: a world larger than it gets
    // cut in half and what shows through the cut is the sky.
    const f32 worldRadius = glm::length(levelData.bounds.max - levelData.bounds.min);
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, glm::max(worldRadius * 4.0f, 100.0f));
    scene.setActiveCamera(camera);

    // ------------------------------------------------------------ panel state
    bool showCapsule = true;
    f32 moveSpeed = 6.0f;
    f32 runSpeed = 12.0f;
    f32 jumpSpeed = 8.0f;
    f32 cameraDistance = 6.0f;
    f32 cameraHeight = 1.6f;
    // The swept sphere the third-person camera is moved as: a wall on the way
    // to the desired position pulls the camera back so it never clips through.
    f32 cameraRadius = 0.25f;
    f32 cameraSmoothing = 10.0f; // higher = tighter follow, more bounce visible
    bool cameraCollide = true;   // pull the camera in when a wall blocks it
    bool firstPerson = false;    // the camera is the character's eyes (F toggles)
    bool dynamicCulling = false; // dynamic BVH on/off (opt-in, falls back to the scan)
    bool showDynamicIndex = false;
    bool dynamicLeavesOnly = false;
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    glm::vec3 smoothEye =
        spawn + glm::vec3(0.0f, cameraHeight, 0.0f) - glm::vec3(0.0f, 0.0f, cameraDistance);
    // First-person eye height, eased vertically so a step does not bounce the
    // view (the collider still snaps to the true position).
    f32 smoothEyeY = spawn.y + 1.8f;

    scene.update(0.0f);

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Look (RIGHT mouse), so the ImGui panel is not hijacked by the mouse.
        if (Input::isMouseDown(RIGHT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const glm::vec2 md = Input::getMouseDelta();
            yaw -= md.x * 0.0035f;
            pitch -= md.y * 0.0035f;
            pitch = glm::clamp(pitch, -1.3f, 1.3f);
        }

        // Move relative to the camera's yaw.
        const glm::vec3 forward(std::sin(yaw), 0.0f, std::cos(yaw));
        const glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0.0f, 1.0f, 0.0f)));
        glm::vec3 input(0.0f);
        if (Input::isKeyDown(KEY_W))
            input += forward;
        if (Input::isKeyDown(KEY_S))
            input -= forward;
        if (Input::isKeyDown(KEY_D))
            input += right;
        if (Input::isKeyDown(KEY_A))
            input -= right;
        const f32 speed = Input::isKeyDown(KEY_LEFT_SHIFT) ? runSpeed : moveSpeed;
        if (glm::dot(input, input) > 0.0f)
            input = glm::normalize(input) * speed;
        character.setMoveInput(input);

        if (Input::isKeyPressed(KEY_SPACE))
            character.jump(jumpSpeed);
        if (Input::isKeyPressed(KEY_F))
            firstPerson = !firstPerson;
        if (Input::isKeyPressed(KEY_R))
        {
            character.teleport(spawn);
            smoothEyeY = spawn.y + 1.8f;
            smoothEye =
                spawn + glm::vec3(0.0f, cameraHeight, 0.0f) - glm::vec3(0.0f, 0.0f, cameraDistance);
        }

        // Panel sliders that change the controller shape also rebuild the
        // visual capsule so the two never disagree.
        const f32 newRadius = glm::max(0.1f, character.radius());
        const f32 newHeight = glm::max(0.2f, character.height());
        if (newRadius != capsuleRadius || newHeight != capsuleHeight)
        {
            capsuleRadius = newRadius;
            capsuleHeight = newHeight;
            rebuildCapsule();
        }

        character.update(dt, level, levelTransform);
        // CharacterBody keeps its CENTRE; the scene object sits at the feet.
        const f32 halfHeight = character.height() * 0.5f + character.radius();
        playerObject->setPosition(character.position() - glm::vec3(0.0f, halfHeight, 0.0f));

        scene.update(dt);

        // The character's transform jumps up a step in one frame (correct for
        // collision); the camera eases instead of following rigidly, which is
        // what hides the step "bounce". Third person smooths the whole eye
        // position; first person keeps XZ locked to the player and smooths
        // only the eye height.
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
            // The camera is a swept sphere anchored at the player's eye: a wall
            // between the two pulls it back so it hugs the wall instead of
            // clipping through - and because the anchor is the player, he is
            // never lost, the camera only gets closer.
            const glm::vec3 collided =
                cameraCollide ? level.slideCamera(anchor, desired, cameraRadius) : desired;
            smoothEye += (collided - smoothEye) * k;
            cameraObject->setPosition(smoothEye);
            cameraObject->lookAt(feet + glm::vec3(0.0f, 1.0f, 0.0f));
            playerObject->setVisible(true);
        }

        // Debug draw before render (Engine::update() clears the list first).
        if (showDynamicIndex)
            scene.debugDrawDynamicIndex(dynamicLeavesOnly, true);
        if (showCapsule && !firstPerson)
        {
            const glm::vec3 feet = playerObject->position();
            drawCapsule(DebugDraw(), feet, character.radius(), character.height(), Color::Cyan);
            if (character.grounded())
                DebugDraw().line(feet + glm::vec3(0.0f, 0.05f, 0.0f),
                                 feet + character.groundNormal() * 0.8f, Color::Yellow);
        }

        engine.render(scene);

        // ----------------------------------------------------------------- panel
        ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(360, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Character Controller");
        ImGui::TextWrapped(
            "WASD move, SHIFT run, SPACE jump, RIGHT drag look, F first/third person, R reset.");
        ImGui::Separator();

        if (ImGui::CollapsingHeader("Collider (trimesh)"))
        {
            const glm::vec3 size = levelData.bounds.max - levelData.bounds.min;
            ImGui::Text("triangles %u", level.triangleCount());
            ImGui::Text("world size %.1f x %.1f x %.1f", static_cast<f64>(size.x),
                        static_cast<f64>(size.y), static_cast<f64>(size.z));
            ImGui::Text("character %.2f tall, %.1f%% of world height",
                        static_cast<f64>(character.height() + 2.0f * character.radius()),
                        static_cast<f64>(100.0f * (character.height() + 2.0f * character.radius()) /
                                         glm::max(size.y, 0.001f)));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("A human is roughly 2 units against a building of 10 to 30. If "
                                  "this reads a fraction of a percent the model is in different "
                                  "units and the character has to be scaled to match, or he "
                                  "walks a world where every step is a cliff.");
            u32 shared = 0;
            for (u32 i = 0; i < level.triangleCount(); ++i)
                for (u32 e = 0; e < 3; ++e)
                    if (level.triangle(i).edgeIsShared(e))
                        ++shared;
            ImGui::Text("seam edges %u", shared);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Edges two triangles share AND that are flat or concave. A "
                                  "contact there is pushed along the face instead of along the "
                                  "edge, which is what stops the character catching on a seam. "
                                  "Convex edges - the lip of a ledge - are excluded, or he would "
                                  "be lifted up any wall built from two surfaces.");
        }

        if (ImGui::CollapsingHeader("Dynamic culling (BVH)"))
        {
            if (ImGui::Checkbox("use octree for dynamic objects", &dynamicCulling))
                scene.setDynamicCullingEnabled(dynamicCulling);
            const Scene::DynamicIndexStats stats = scene.dynamicIndexStats();
            ImGui::Text("entries %u  nodes %u  depth %u", stats.entryCount, stats.nodeCount,
                        stats.depth);
            ImGui::Text("last query: %u nodes visited, %u accepted", stats.nodesVisited,
                        stats.entriesAccepted);
            ImGui::Checkbox("draw dynamic octree", &showDynamicIndex);
            ImGui::Checkbox("leaves only", &dynamicLeavesOnly);
        }

        if (ImGui::CollapsingHeader("Controller", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::Text("grounded %s   slope %.1f deg", character.grounded() ? "yes" : "no",
                        character.slopeAngle());
            ImGui::Text("velocity (%.2f, %.2f, %.2f)", character.velocity().x,
                        character.velocity().y, character.velocity().z);
            const glm::vec3 pos = playerObject->position();
            ImGui::Text("position (%.2f, %.2f, %.2f)", pos.x, pos.y, pos.z);

            bool changed = false;
            f32 radius = character.radius();
            f32 height = character.height();
            f32 stepOffset = character.stepOffset();
            f32 slopeLimit = character.slopeLimit();
            changed |= ImGui::SliderFloat("radius", &radius, 0.1f, 1.5f);
            changed |= ImGui::SliderFloat("height", &height, 0.4f, 3.0f);
            changed |= ImGui::SliderFloat("step offset", &stepOffset, 0.0f, 0.8f);
            changed |= ImGui::SliderFloat("slope limit", &slopeLimit, 5.0f, 75.0f);
            if (changed)
            {
                // setShape takes the INNER segment, the panel shows the whole
                // capsule - the caps are the radius at each end.
                character.setShape(radius, glm::max(0.05f, height - 2.0f * radius));
                character.setStepOffset(stepOffset);
                character.setSlopeLimit(slopeLimit);
            }
            ImGui::Checkbox("draw capsule", &showCapsule);
        }

        if (ImGui::CollapsingHeader("Settings"))
        {
            ImGui::SliderFloat("move speed", &moveSpeed, 1.0f, 20.0f);
            ImGui::SliderFloat("run speed", &runSpeed, 1.0f, 30.0f);
            ImGui::SliderFloat("jump speed", &jumpSpeed, 1.0f, 15.0f);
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
        ImGui::End();

        engine.flip();
    }

    if (capsuleMesh.valid())
        assets.destroyMesh(capsuleMesh);

    return 0;
}
