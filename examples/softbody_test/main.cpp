#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Lighting.h"
#include "MeshRenderer.h"
#include "Scene.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "softbody/SoftBody.h"

#include <imgui.h>

using namespace Radion;

namespace
{

constexpr f32 kSceneRadius = 25.0f;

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

// One simulated sheet with the mesh that draws it. The solver reads and
// writes the same positions the GPU mesh is built from, so there is no second
// copy of the topology to keep in step.
struct Sheet
{
    Physics::SoftBody body;
    MeshData mesh;
    MeshHandle handle;
    GameObject* object = nullptr;
};

void uploadSheet(AssetManager& assets, Sheet& sheet)
{
    for (u32 i = 0; i < sheet.body.particleCount(); ++i)
        sheet.mesh.positions[i] = sheet.body.particle(i).position;
    assets.computeNormals(sheet.mesh);
    assets.updateMeshVertices(sheet.handle, sheet.mesh);
    assets.computeBounds(sheet.mesh);
    assets.computeSubMeshBounds(sheet.mesh);
    for (u32 i = 0; i < sheet.mesh.submeshes.size(); ++i)
        assets.updateSubMeshBounds(sheet.handle, i, sheet.mesh.submeshes[i].bounds);
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Soft Body - XPBD cloth";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/sponza/textures");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(8.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 6.0f, -9.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 3.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 55.0f;
    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kSceneRadius);

    // The sheet is a plane mesh, and the same positions and indices are what
    // the solver runs on. Nothing rebuilds a second grid: the topology a
    // SoftBody wants is a triangle list, so an ordinary mesh is already it -
    // which is the whole reason it will take a garment later.
    constexpr f32 kSheetSize = 6.0f;
    constexpr u32 kSegments = 44;
    constexpr f32 kSheetHeight = 6.0f;

    MeshData sheet;
    if (!assets.buildMeshData(MeshDesc::plane(kSheetSize, kSheetSize, kSegments, kSegments, 1.0f),
                              sheet))
    {
        Log::error("SoftBodyTest: could not build the sheet");
        return 1;
    }
    for (glm::vec3& position : sheet.positions)
        position.y += kSheetHeight;

    Physics::SoftBody body;

    f32 complianceStructural = 0.0f;
    f32 complianceBend = 1.0e-4f;
    int iterations = 8;
    bool useAttachments = false;
    bool pinCorners = false;
    f32 lraMultiplier = 1.02f;
    f32 totalMass = 4.0f;

    auto rebuild = [&]()
    {
        MeshData rest;
        assets.buildMeshData(MeshDesc::plane(kSheetSize, kSheetSize, kSegments, kSegments, 1.0f),
                             rest);
        for (glm::vec3& position : rest.positions)
            position.y += kSheetHeight;
        sheet.positions = rest.positions;

        body.setParticles(sheet.positions.data(), static_cast<u32>(sheet.positions.size()),
                          totalMass);
        body.buildFromMesh(sheet.indices.data(), static_cast<u32>(sheet.indices.size()),
                           complianceStructural, complianceBend);
        if (pinCorners)
        {
            const u32 side = kSegments + 1;
            body.setPinned(0, true);
            body.setPinned(side - 1, true);
            body.setPinned(side * (side - 1), true);
            body.setPinned(side * side - 1, true);
        }
        if (useAttachments)
            body.buildAttachments(lraMultiplier);
        body.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
        body.setMaxLinearVelocity(20.0f);
        body.setCollisionMargin(0.02f);
    };
    rebuild();

    assets.computeNormals(sheet);
    assets.computeBounds(sheet);
    const MeshHandle sheetHandle = assets.createDynamicMesh(sheet);
    if (!sheetHandle.valid())
    {
        Log::error("SoftBodyTest: could not upload the sheet");
        return 1;
    }

    // Sponza's own curtain fabric. The normal map is what makes the weave
    // read at all - a flat colour on a sheet this size looks like plastic
    // however well it drapes.
    const TextureHandle fabricRed =
        assets.loadTexture("sponza_curtain_diff.png", ColorSpace::sRGB);
    const TextureHandle fabricBlue =
        assets.loadTexture("sponza_curtain_blue_diff.png", ColorSpace::sRGB);
    const TextureHandle fabricNormal =
        assets.loadTexture("sponza_curtain_ddn.tga", ColorSpace::Linear);

    GameObject* sheetObject = scene.createGameObject("Sheet");
    if (MeshRenderer* renderer = sheetObject->addComponent<MeshRenderer>(sheetHandle))
    {
        Material material = makeLit(glm::vec3(1.0f), 0.75f);
        material.flags |= MaterialTwoSided;
        if (fabricRed.valid())
            material.textures[SlotAlbedo].texture = fabricRed;
        if (fabricNormal.valid())
            material.textures[SlotNormal].texture = fabricNormal;
        renderer->setMaterialOverride(0, material);
    }

    const MeshHandle groundMesh = assets.createPlane(30.0f, 30.0f, 8, 8, 6.0f);
    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* renderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.40f, 0.42f, 0.45f), 0.9f));
    groundObject->setStatic(true);

    f32 sphereRadius = 1.4f;
    glm::vec3 spherePosition(0.0f, 3.0f, 0.0f);
    const MeshHandle sphereMesh = assets.createSphere(1.0f, 20, 28);
    GameObject* sphereObject = scene.createGameObject("Sphere");
    if (MeshRenderer* renderer = sphereObject->addComponent<MeshRenderer>(sphereMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.20f, 0.60f, 0.90f), 0.25f));

    constexpr f32 kCapsuleRadius = 0.55f;
    constexpr f32 kCapsuleHeight = 2.4f;
    glm::vec3 capsuleBase(2.4f, 1.2f, 0.0f);
    const MeshHandle capsuleMesh = assets.createCapsule(kCapsuleRadius, kCapsuleHeight, 10, 20);
    GameObject* capsuleObject = scene.createGameObject("Capsule");
    if (MeshRenderer* renderer = capsuleObject->addComponent<MeshRenderer>(capsuleMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.25f, 0.85f, 0.35f), 0.25f));
    capsuleObject->setPosition(capsuleBase - glm::vec3(0.0f, kCapsuleRadius, 0.0f));

    // The engine's own collision world drives the cloth contacts: the same
    // CollisionShape instances the rigid side uses, queried by the SoftBody.
    Physics::RigidBody groundCollisionBody;
    groundCollisionBody.setBodyType(Physics::BodyType::Static);
    groundCollisionBody.setPosition(glm::vec3(0.0f, -0.5f, 0.0f));
    Physics::BoxShape groundCollisionShape(glm::vec3(15.0f, 0.5f, 15.0f));
    Physics::RigidBody sphereCollisionBody;
    sphereCollisionBody.setBodyType(Physics::BodyType::Kinematic);
    sphereCollisionBody.setPosition(spherePosition);
    Physics::SphereShape sphereCollisionShape(sphereRadius);
    Physics::RigidBody capsuleCollisionBody;
    capsuleCollisionBody.setBodyType(Physics::BodyType::Kinematic);
    capsuleCollisionBody.setPosition(capsuleBase - glm::vec3(0.0f, kCapsuleRadius, 0.0f));
    Physics::CapsuleShape capsuleCollisionShape(kCapsuleRadius, kCapsuleHeight * 0.5f);

    Physics::PhysicsWorld collisionWorld;
    Physics::BodyEntry groundEntry;
    groundEntry.body = &groundCollisionBody;
    groundEntry.shape = &groundCollisionShape;
    groundEntry.friction = 0.6f;
    collisionWorld.addBody(groundEntry);
    Physics::BodyEntry sphereEntry;
    sphereEntry.body = &sphereCollisionBody;
    sphereEntry.shape = &sphereCollisionShape;
    sphereEntry.friction = 0.6f;
    collisionWorld.addBody(sphereEntry);
    Physics::BodyEntry capsuleEntry;
    capsuleEntry.body = &capsuleCollisionBody;
    capsuleEntry.shape = &capsuleCollisionShape;
    capsuleEntry.friction = 0.6f;
    collisionWorld.addBody(capsuleEntry);
    body.setCollisionWorld(&collisionWorld);

    // A second sheet, hanging. Built on the XZ plane like the first and then
    // stood up, so the same builder serves both: the solver has no idea which
    // way up a sheet is.
    constexpr f32 kCurtainSize = 4.0f;
    constexpr u32 kCurtainSegments = 36;
    Sheet curtain;
    f32 curtainCompliance = 2.0e-6f;
    bool curtainAttachments = true;

    auto rebuildCurtain = [&]()
    {
        MeshData rest;
        assets.buildMeshData(
            MeshDesc::plane(kCurtainSize, kCurtainSize, kCurtainSegments, kCurtainSegments, 1.0f),
            rest);
        curtain.mesh.indices = rest.indices;
        curtain.mesh.submeshes = rest.submeshes;
        curtain.mesh.materials = rest.materials;
        curtain.mesh.uvs = rest.uvs;
        curtain.mesh.positions.resize(rest.positions.size());
        for (usize i = 0; i < rest.positions.size(); ++i)
        {
            // (x, 0, z) becomes (x, -z, 0): the sheet stands in XY with its
            // far edge at the top. Hung just behind the sphere, so sliding
            // the sphere back on Z presses it into the fabric - the same
            // colliders drive both sheets.
            const glm::vec3& p = rest.positions[i];
            curtain.mesh.positions[i] =
                glm::vec3(p.x, kCurtainSize * 0.5f + 4.0f - p.z, -2.6f);
        }

        curtain.body.setParticles(curtain.mesh.positions.data(),
                                  static_cast<u32>(curtain.mesh.positions.size()), 2.0f);
        curtain.body.buildFromMesh(curtain.mesh.indices.data(),
                                   static_cast<u32>(curtain.mesh.indices.size()),
                                   curtainCompliance, 1.0e-4f);

        // Pinned by position rather than by index: the top row is whatever is
        // highest, and that stays true however buildPlane happens to order
        // its vertices.
        f32 highest = -std::numeric_limits<f32>::max();
        for (const glm::vec3& p : curtain.mesh.positions)
            highest = glm::max(highest, p.y);
        for (u32 i = 0; i < curtain.body.particleCount(); ++i)
            if (curtain.mesh.positions[i].y > highest - 1.0e-3f)
                curtain.body.setPinned(i, true);

        if (curtainAttachments)
            curtain.body.buildAttachments(1.02f);
        curtain.body.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
        curtain.body.setMaxLinearVelocity(20.0f);
        curtain.body.setCollisionMargin(0.02f);
        curtain.body.setCollisionWorld(&collisionWorld);
    };
    rebuildCurtain();

    assets.computeNormals(curtain.mesh);
    assets.computeBounds(curtain.mesh);
    curtain.handle = assets.createDynamicMesh(curtain.mesh);
    if (!curtain.handle.valid())
    {
        Log::error("SoftBodyTest: could not upload the curtain");
        return 1;
    }
    curtain.object = scene.createGameObject("Curtain");
    if (MeshRenderer* renderer = curtain.object->addComponent<MeshRenderer>(curtain.handle))
    {
        Material material = makeLit(glm::vec3(1.0f), 0.75f);
        material.flags |= MaterialTwoSided;
        if (fabricBlue.valid())
            material.textures[SlotAlbedo].texture = fabricBlue;
        if (fabricNormal.valid())
            material.textures[SlotNormal].texture = fabricNormal;
        renderer->setMaterialOverride(0, material);
    }

    scene.rebuildStaticIndex();

    bool paused = true;
    f32 windStrength = 0.0f;
    f32 simulationTime = 0.0f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        sphereObject->setPosition(spherePosition);
        sphereObject->setScale(glm::vec3(sphereRadius));
        sphereCollisionBody.setPosition(spherePosition);
        sphereCollisionShape = Physics::SphereShape(sphereRadius);

        const glm::vec3 wind(windStrength, 0.0f, windStrength * 0.3f);
        body.setWind(wind);
        curtain.body.setWind(wind);

        if (!paused)
        {
            // A fixed step, not the frame's: the solver is stable at any step,
            // but the drape still depends on how much time each one covers.
            constexpr f32 kFixedStep = 1.0f / 120.0f;
            simulationTime += deltaTime;
            u32 steps = 0;
            while (simulationTime >= kFixedStep && steps < 8)
            {
                body.step(kFixedStep, static_cast<u32>(iterations));
                curtain.body.step(kFixedStep, static_cast<u32>(iterations));
                simulationTime -= kFixedStep;
                ++steps;
            }

            for (u32 i = 0; i < body.particleCount(); ++i)
                sheet.positions[i] = body.particle(i).position;
            assets.computeNormals(sheet);
            assets.updateMeshVertices(sheetHandle, sheet);
            assets.computeBounds(sheet);
            assets.computeSubMeshBounds(sheet);
            for (u32 i = 0; i < sheet.submeshes.size(); ++i)
                assets.updateSubMeshBounds(sheetHandle, i, sheet.submeshes[i].bounds);

            uploadSheet(assets, curtain);
        }

        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);
        engine.render(scene);

        ImGui::Begin("Soft body (XPBD)");
        ImGui::TextUnformatted("Space starts and stops the simulation.");
        ImGui::Checkbox("Paused", &paused);
        ImGui::Text("%u particles, %u constraints, %u attachments", body.particleCount(),
                    body.constraintCount(), body.attachmentCount());
        ImGui::Separator();

        ImGui::Text("worst stretch: %.3f", static_cast<f64>(body.worstStretch()));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Longest constraint over its rest length. 1.000 is inextensible; "
                              "1.4 means the sheet is 40%% longer than it should be and looks "
                              "like rubber. Drop the iterations to 2 and watch it climb, then "
                              "turn attachments on and watch it come back down.");
        ImGui::Separator();

        bool dirty = false;
        dirty |= ImGui::SliderFloat("structural compliance", &complianceStructural, 0.0f, 1.0e-4f,
                                    "%.7f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Metres per newton - the inverse of stiffness. Zero is "
                              "inextensible and does NOT blow up, which is the whole point: a "
                              "spring solver cannot be given infinite stiffness at any usable "
                              "step. It also means the same number at 60 and 120 Hz.");
        dirty |= ImGui::SliderFloat("bend compliance", &complianceBend, 0.0f, 1.0e-2f, "%.6f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Resistance to folding, as a distance between the two vertices "
                              "opposite each shared edge. Cheaper than a real dihedral angle "
                              "and enough to stop the sheet folding flat on itself.");
        dirty |= ImGui::SliderFloat("total mass", &totalMass, 0.5f, 40.0f);

        ImGui::SliderInt("substeps", &iterations, 1, 32);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Slices the step is split into, each solved once - NOT passes "
                              "over one whole step, which is measurably worse for the same "
                              "work. On a hanging strip: 1 substep leaves it 69%% longer than "
                              "it should be, 8 leaves 7.5%%, 32 leaves 1%%. Watch 'worst "
                              "stretch' as you drag this.");

        dirty |= ImGui::Checkbox("pin corners", &pinCorners);
        dirty |= ImGui::Checkbox("long range attachments", &useAttachments);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Caps each particle's distance from the pinned particle nearest "
                              "it. A chain of constraints only carries a correction one link "
                              "per iteration, so without this a pinned sheet stretches before "
                              "the pull reaches the far corner. Needs pinned corners to do "
                              "anything.");
        dirty |= ImGui::SliderFloat("attachment slack", &lraMultiplier, 1.0f, 1.2f);
        ImGui::Separator();

        bool curtainDirty = false;
        curtainDirty |=
            ImGui::SliderFloat("curtain compliance", &curtainCompliance, 0.0f, 2.0e-5f, "%.8f");
        curtainDirty |= ImGui::Checkbox("curtain attachments", &curtainAttachments);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The hanging sheet is pinned along its top edge, which is what LRA "
                              "needs to work at all. Turn it off, drop the iterations, and blow "
                              "wind at it: the bottom stretches away from the rail.");
        if (ImGui::Button("Reset curtain") || curtainDirty)
        {
            rebuildCurtain();
            uploadSheet(assets, curtain);
        }
        ImGui::Separator();

        ImGui::SliderFloat("wind", &windStrength, 0.0f, 40.0f);
        ImGui::SliderFloat("sphere radius", &sphereRadius, 0.3f, 3.0f);
        ImGui::SliderFloat3("sphere position", &spherePosition.x, -4.0f, 8.0f);
        ImGui::Separator();

        if (ImGui::Button("Reset sheet") || dirty)
        {
            rebuild();
            for (u32 i = 0; i < body.particleCount(); ++i)
                sheet.positions[i] = body.particle(i).position;
            assets.computeNormals(sheet);
            assets.updateMeshVertices(sheetHandle, sheet);
        }
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
