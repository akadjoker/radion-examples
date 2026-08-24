// ============================================================================
// tutorial4.cpp — Física: TriangleOctree + CharacterController
//
// Constrói um pequeno nível (chão, escada, caixas) à mão num MeshData, bakes
// a geometria numa TriangleOctree e deixa cair uma cápsula controlada por um
// CharacterController:
//   * WASD move, Shift corre, Espaço salta, botão direito olha em volta.
//   * A octree acelera a colisão (sweep do elipsóide contra os triângulos).
//
// Ver tutorials/README.md. Não faz parte do build.
// ============================================================================

#include "PCH.h"

#include "AssetManager.h"
#include "CharacterController.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Material.h"
#include "MeshRenderer.h"
#include "Octree.h"
#include "Scene.h"

#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <vector>

#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "/media/projectos/projects/cpp/Radion/assets"
#endif

using namespace Radion;

Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.paramsDirty = true;
    return material;
}

// --- nível: triângulos/quads/caixas (a normal vem do winding). ---------------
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
    addQuad(m, A, B, C, D); // -Y
    addQuad(m, H, G, F, E); // +Y
    addQuad(m, A, E, F, B); // -Z
    addQuad(m, D, G, H, C); // +Z
    addQuad(m, A, D, H, E); // -X
    addQuad(m, B, F, G, C); // +X
}

void buildLevel(MeshData& out)
{
    // Chão.
    addQuad(out, glm::vec3(-40, 0, -40), glm::vec3(-40, 0, 40), glm::vec3(40, 0, 40),
            glm::vec3(40, 0, -40));
    // Três degraus de 0.3 a subir em +X (o controller sobe um de cada vez).
    for (u32 i = 0; i < 3; ++i)
        addBox(out, glm::vec3(6.0f + static_cast<f32>(i) * 0.5f, static_cast<f32>(i) * 0.3f, -1.5f),
               glm::vec3(6.5f + static_cast<f32>(i) * 0.5f, (static_cast<f32>(i) + 1.0f) * 0.3f,
                         1.5f));
    // Obstáculos.
    addBox(out, glm::vec3(-8, 0, -6), glm::vec3(-5, 2.5f, -4));
    addBox(out, glm::vec3(2, 0, -10), glm::vec3(4, 1.5f, -8));
}

// Cápsula wireframe do controller (pés + corpo + tampas).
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

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Tutorial 4 - CharacterController + octree";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    // --- nível + octree --------------------------------------------------------
    MeshData levelData;
    buildLevel(levelData);
    SubMesh sub;
    sub.indexOffset = 0;
    sub.indexCount = static_cast<u32>(levelData.indices.size());
    sub.materialSlot = 0;
    levelData.submeshes.push_back(sub);
    assets.computeSubMeshBounds(levelData);
    assets.computeBounds(levelData);

    // A octree trabalha sobre uma CollisionMesh (posições + índices + bounds).
    CollisionMesh levelCollision;
    assets.buildCollisionMesh(levelData, levelCollision);
    TriangleOctree octree;
    octree.addCollisionMesh(levelCollision, glm::mat4(1.0f));
    octree.build();

    const MeshHandle levelMesh = assets.createMesh(levelData);
    if (!levelMesh.valid())
        return 1;
    GameObject* levelObject = scene.createGameObject("Level");
    levelObject->addComponent<MeshRenderer>(levelMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.62f, 0.60f, 0.56f), 0.9f));
    levelObject->setStatic(true);
    scene.rebuildStaticIndex();

    // --- player + CharacterController -------------------------------------------
    GameObject* playerObject = scene.createGameObject("Player");
    MeshRenderer* playerRenderer = playerObject->addComponent<MeshRenderer>(MeshHandle());
    CharacterController* cc = playerObject->addComponent<CharacterController>();
    cc->setOctree(&octree);   // onde colidir
    cc->setRadius(0.5f);      // raio do elipsóide
    cc->setHeight(2.0f);      // altura total
    cc->setStepOffset(0.35f); // altura de degrau que sobe sozinho
    cc->setSlopeLimit(45.0f); // inclinação máxima que aceita andar
    cc->setGravity(-20.0f);
    cc->setMaxFallSpeed(-50.0f);
    cc->teleport(glm::vec3(0.0f, 5.0f, 0.0f));

    // Cápsula visual (a do createCapsule é corpo entre centros dos topos).
    const f32 body = glm::max(0.05f, 2.0f - 2.0f * 0.5f);
    const MeshHandle capsuleMesh = assets.createCapsule(0.5f, body, 8, 16);
    playerRenderer->setMesh(capsuleMesh);
    playerRenderer->setMaterialOverride(0, makeLit(glm::vec3(0.2f, 0.75f, 0.55f), 0.5f));

    // --- sol + câmara (third-person simples) -----------------------------------
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunElevation = 50.0f;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 400.0f);
    scene.setActiveCamera(camera);

    // --- estado ---------------------------------------------------------------
    f32 yaw = 0.0f;
    f32 pitch = 0.0f;
    f32 moveSpeed = 6.0f;
    f32 runSpeed = 12.0f;
    f32 jumpSpeed = 8.0f;
    f32 cameraDistance = 6.0f;
    bool showOctree = false;
    bool leavesOnly = false;
    bool showCapsule = true;

    while (engine.update())
    {
        const f32 dt = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Olhar (botão direito) - sem roubar o rato do ImGui.
        if (Input::isMouseDown(RIGHT) && !ImGui::GetIO().WantCaptureMouse)
        {
            const glm::vec2 md = Input::getMouseDelta();
            yaw -= md.x * 0.0035f;
            pitch = glm::clamp(pitch - md.y * 0.0035f, -1.3f, 1.3f);
        }

        // Movimento relativo ao yaw da câmara.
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
        cc->setMoveInput(input); // a gravidade e a colisão tratam do resto

        if (Input::isKeyPressed(KEY_SPACE) && cc->isGrounded())
            cc->jump(jumpSpeed);

        scene.update(dt);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        // Câmara segue o player por trás.
        const glm::vec3 feet = cc->owner()->position();
        cameraObject->setPosition(feet - forward * cameraDistance + glm::vec3(0.0f, 3.0f, 0.0f));
        cameraObject->lookAt(feet + glm::vec3(0.0f, 1.5f, 0.0f));

        // Debug: octree e cápsula (emitir ANTES do render).
        if (showOctree)
            octree.drawDebug(DebugDraw(), 8u, leavesOnly);
        if (showCapsule)
            drawCapsule(DebugDraw(), feet, cc->radius(), cc->height(), Color::Cyan);
        if (cc->isGrounded())
            DebugDraw().line(feet, feet + cc->groundNormal() * 1.5f, Color::Yellow);

        engine.render(scene);

        ImGui::Begin("Tutorial 4");
        ImGui::TextWrapped("WASD move, Shift corre, Espaco salta, botao direito olha.");
        ImGui::Checkbox("desenhar octree", &showOctree);
        ImGui::Checkbox("octree so folhas", &leavesOnly);
        ImGui::Checkbox("cápsula", &showCapsule);
        ImGui::SliderFloat("velocidade", &moveSpeed, 2.0f, 20.0f);
        const TriangleOctree::Stats& stats = octree.stats();
        ImGui::Text("octree: %u nos, %u triangulos", stats.nodeCount, stats.triangleCount);
        ImGui::Text("grounded %s, slope %.1f", cc->isGrounded() ? "sim" : "nao", cc->slopeAngle());
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
