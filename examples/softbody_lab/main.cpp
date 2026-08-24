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

constexpr f32 kSceneRadius = 30.0f;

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

// The reference lab uses a deterministic perturbation so the compared cloths
// start from identical wrinkles; a fixed-seed LCG gives the same guarantee
// without dragging <random> in.
struct Rng
{
    u32 state = 1234;
    f32 range(f32 minimum, f32 maximum)
    {
        state = state * 1664525u + 1013904223u;
        const f32 unit = static_cast<f32>(state >> 8) / static_cast<f32>(1u << 24);
        return minimum + unit * (maximum - minimum);
    }
};

struct Cloth
{
    Physics::SoftBody body;
    MeshData mesh;
    MeshHandle handle;
    GameObject* object = nullptr;
    std::vector<glm::vec3> restPositions;
    u32 rows = 0;
    u32 cols = 0;
    Physics::SoftBody::BendType bendType = Physics::SoftBody::BendType::Distance;
    f32 structuralCompliance = 0.0f;
    f32 bendCompliance = 0.0f;
    f32 massPerParticle = 1.0f;
    bool pinTwoRows = false;
    bool pinTopRow = false;
    bool attachments = false;
    glm::vec3 initialVelocity{0.0f};
};

// A rows x cols grid in the XZ plane centred on the origin, spacing apart,
// as a triangle mesh - the same layout the reference's cloth creator builds.
void buildGrid(MeshData& mesh, u32 rows, u32 cols, f32 spacing, const glm::vec3& color)
{
    mesh.clear();
    const f32 offsetX = -0.5f * spacing * static_cast<f32>(cols - 1);
    const f32 offsetZ = -0.5f * spacing * static_cast<f32>(rows - 1);
    mesh.positions.resize(static_cast<usize>(rows) * cols);
    mesh.uvs.resize(static_cast<usize>(rows) * cols);
    for (u32 r = 0; r < rows; ++r)
        for (u32 c = 0; c < cols; ++c)
        {
            const u32 index = r * cols + c;
            mesh.positions[index] = glm::vec3(offsetX + static_cast<f32>(c) * spacing, 0.0f,
                                              offsetZ + static_cast<f32>(r) * spacing);
            mesh.uvs[index] = glm::vec2(static_cast<f32>(c) / static_cast<f32>(cols - 1),
                                        static_cast<f32>(r) / static_cast<f32>(rows - 1));
        }
    for (u32 r = 0; r + 1 < rows; ++r)
        for (u32 c = 0; c + 1 < cols; ++c)
        {
            const u32 i0 = r * cols + c;
            const u32 i1 = i0 + 1;
            const u32 i2 = i0 + cols;
            const u32 i3 = i2 + 1;
            mesh.indices.insert(mesh.indices.end(), {i0, i2, i1, i1, i2, i3});
        }

    SubMesh sub;
    sub.indexOffset = 0;
    sub.indexCount = static_cast<u32>(mesh.indices.size());
    sub.materialSlot = 0;
    mesh.submeshes.push_back(sub);
    mesh.materials.push_back(makeLit(color, 0.7f));
}

void seedCloth(Cloth& cloth)
{
    cloth.body.setParticles(cloth.restPositions.data(),
                            static_cast<u32>(cloth.restPositions.size()),
                            cloth.massPerParticle * static_cast<f32>(cloth.restPositions.size()));
    cloth.body.buildFromMesh(cloth.mesh.indices.data(),
                             static_cast<u32>(cloth.mesh.indices.size()),
                             cloth.structuralCompliance, cloth.bendCompliance, cloth.bendType);
    for (u32 r = 0; r < cloth.rows; ++r)
        for (u32 c = 0; c < cloth.cols; ++c)
        {
            const bool pinned = (cloth.pinTwoRows && r < 2) || (cloth.pinTopRow && r == 0);
            if (pinned)
                cloth.body.setPinned(r * cloth.cols + c, true);
        }
    if (cloth.attachments)
        cloth.body.buildAttachments(1.0f);
    for (u32 i = 0; i < cloth.body.particleCount(); ++i)
        cloth.body.particle(i).velocity = cloth.initialVelocity;
    cloth.body.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    cloth.body.setMaxLinearVelocity(20.0f);
    cloth.body.setCollisionMargin(0.02f);
}

void uploadCloth(AssetManager& assets, Cloth& cloth)
{
    for (u32 i = 0; i < cloth.body.particleCount(); ++i)
        cloth.mesh.positions[i] = cloth.body.particle(i).position;
    assets.computeNormals(cloth.mesh);
    assets.updateMeshVertices(cloth.handle, cloth.mesh);
    assets.computeBounds(cloth.mesh);
    assets.computeSubMeshBounds(cloth.mesh);
    for (u32 i = 0; i < cloth.mesh.submeshes.size(); ++i)
        assets.updateSubMeshBounds(cloth.handle, i, cloth.mesh.submeshes[i].bounds);
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Soft Body Lab - the reference's cloth scenes";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();
    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(8.0f);
    controller->setLookButton(RIGHT);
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

    const MeshHandle groundMesh = assets.createPlane(90.0f, 60.0f, 8, 8, 12.0f);
    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* renderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.40f, 0.42f, 0.45f), 0.9f));
    groundObject->setStatic(true);

    // One collision world for every scene: the shared ground plane, and one
    // strip per friction step for the friction row.
    Physics::PhysicsWorld collisionWorld;
    Physics::RigidBody groundBody;
    groundBody.setBodyType(Physics::BodyType::Static);
    Physics::PlaneShape groundShape(glm::vec3(0.0f, 1.0f, 0.0f));
    Physics::BodyEntry groundEntry;
    groundEntry.body = &groundBody;
    groundEntry.shape = &groundShape;
    groundEntry.friction = 0.6f;
    collisionWorld.addBody(groundEntry);

    constexpr u32 kFrictionSteps = 6;
    std::array<Physics::RigidBody, kFrictionSteps> stripBodies;
    std::array<Physics::BoxShape, kFrictionSteps> stripShapes = {
        Physics::BoxShape(glm::vec3(1.6f, 0.25f, 5.0f)), Physics::BoxShape(glm::vec3(1.6f, 0.25f, 5.0f)),
        Physics::BoxShape(glm::vec3(1.6f, 0.25f, 5.0f)), Physics::BoxShape(glm::vec3(1.6f, 0.25f, 5.0f)),
        Physics::BoxShape(glm::vec3(1.6f, 0.25f, 5.0f)), Physics::BoxShape(glm::vec3(1.6f, 0.25f, 5.0f))};
    const MeshHandle stripMesh = assets.createBox(glm::vec3(3.2f, 0.5f, 10.0f));
    for (u32 i = 0; i < kFrictionSteps; ++i)
    {
        const f32 x = -9.0f + 3.6f * static_cast<f32>(i);
        stripBodies[i].setBodyType(Physics::BodyType::Static);
        stripBodies[i].setPosition(glm::vec3(x, 0.25f, 18.0f));
        Physics::BodyEntry entry;
        entry.body = &stripBodies[i];
        entry.shape = &stripShapes[i];
        entry.friction = 0.2f * static_cast<f32>(i);
        collisionWorld.addBody(entry);

        GameObject* strip = scene.createGameObject("Strip");
        if (MeshRenderer* renderer = strip->addComponent<MeshRenderer>(stripMesh))
            renderer->setMaterialOverride(
                0, makeLit(glm::mix(glm::vec3(0.75f, 0.75f, 0.78f), glm::vec3(0.15f, 0.15f, 0.18f),
                                    static_cast<f32>(i) / static_cast<f32>(kFrictionSteps - 1)),
                           0.85f));
        strip->setPosition(glm::vec3(x, 0.25f, 18.0f));
        strip->setStatic(true);
    }

    std::vector<Cloth> cloths;

    // ------------------------------------------------- scene A: bend types
    // The reference's bend comparison: identical pre-wrinkled cloths pinned
    // along their top two rows, one per bend type, dropped side by side. The
    // wrinkles are the whole point - without them every bend type looks the
    // same.
    {
        const Physics::SoftBody::BendType types[] = {Physics::SoftBody::BendType::None,
                                                     Physics::SoftBody::BendType::Distance,
                                                     Physics::SoftBody::BendType::Dihedral};
        const glm::vec3 colors[] = {glm::vec3(0.55f, 0.55f, 0.58f), glm::vec3(0.20f, 0.45f, 0.85f),
                                    glm::vec3(0.85f, 0.25f, 0.25f)};
        for (u32 variant = 0; variant < 3; ++variant)
        {
            Cloth cloth;
            cloth.rows = 10;
            cloth.cols = 10;
            buildGrid(cloth.mesh, 10, 10, 0.5f, colors[variant]);
            Rng random;
            for (u32 r = 0; r < 10; ++r)
                for (u32 c = 0; c < 10; ++c)
                {
                    glm::vec3& p = cloth.mesh.positions[r * 10 + c];
                    p += glm::vec3(random.range(-0.1f, 0.1f), (r & 1) ? 0.1f : -0.1f,
                                   random.range(-0.1f, 0.1f));
                    p += glm::vec3(-5.0f + 5.0f * static_cast<f32>(variant), 5.0f, 0.0f);
                }
            cloth.restPositions = cloth.mesh.positions;
            cloth.bendType = types[variant];
            cloth.structuralCompliance = 1.0e-5f;
            cloth.bendCompliance = 1.0e-5f;
            cloth.massPerParticle = 1.0f;
            cloth.pinTwoRows = true;
            cloths.push_back(std::move(cloth));
        }
    }

    // ---------------------------------------------------- scene B: the LRA
    // The reference's LRA comparison: softened edges so the stretch is
    // obvious, top row pinned, one cloth free and one leashed.
    {
        for (u32 variant = 0; variant < 2; ++variant)
        {
            Cloth cloth;
            cloth.rows = 10;
            cloth.cols = 10;
            buildGrid(cloth.mesh, 10, 10, 0.5f,
                      variant == 0 ? glm::vec3(0.75f, 0.55f, 0.20f) : glm::vec3(0.30f, 0.70f, 0.35f));
            for (glm::vec3& p : cloth.mesh.positions)
                p += glm::vec3(-4.0f + 8.0f * static_cast<f32>(variant), 8.0f, -18.0f);
            cloth.restPositions = cloth.mesh.positions;
            cloth.bendType = Physics::SoftBody::BendType::None;
            cloth.structuralCompliance = 1.0e-3f;
            cloth.bendCompliance = -1.0f;
            cloth.massPerParticle = 1.0f;
            cloth.pinTopRow = true;
            cloth.attachments = variant == 1;
            cloths.push_back(std::move(cloth));
        }
    }

    // ------------------------------------------------ scene C: friction row
    // The reference launches soft bodies across the floor with increasing
    // friction; here each strip has its own friction and its own cloth shot
    // along it at the same speed.
    {
        for (u32 i = 0; i < kFrictionSteps; ++i)
        {
            Cloth cloth;
            cloth.rows = 8;
            cloth.cols = 8;
            buildGrid(cloth.mesh, 8, 8, 0.3f,
                      glm::mix(glm::vec3(0.90f, 0.80f, 0.30f), glm::vec3(0.60f, 0.20f, 0.60f),
                               static_cast<f32>(i) / static_cast<f32>(kFrictionSteps - 1)));
            for (glm::vec3& p : cloth.mesh.positions)
                p += glm::vec3(-9.0f + 3.6f * static_cast<f32>(i), 0.54f, 14.0f);
            cloth.restPositions = cloth.mesh.positions;
            cloth.bendType = Physics::SoftBody::BendType::Distance;
            cloth.structuralCompliance = 1.0e-5f;
            cloth.bendCompliance = 1.0e-5f;
            cloth.massPerParticle = 0.05f;
            cloth.initialVelocity = glm::vec3(0.0f, 0.0f, 5.0f);
            cloths.push_back(std::move(cloth));
        }
    }

    for (Cloth& cloth : cloths)
    {
        seedCloth(cloth);
        cloth.body.setCollisionWorld(&collisionWorld);
        assets.computeNormals(cloth.mesh);
        assets.computeBounds(cloth.mesh);
        cloth.handle = assets.createDynamicMesh(cloth.mesh);
        if (!cloth.handle.valid())
        {
            Log::error("SoftBodyLab: could not upload a cloth");
            return 1;
        }
        cloth.object = scene.createGameObject("Cloth");
        if (MeshRenderer* renderer = cloth.object->addComponent<MeshRenderer>(cloth.handle))
        {
            Material material = cloth.mesh.materials[0];
            material.flags |= MaterialTwoSided;
            renderer->setMaterialOverride(0, material);
        }
    }

    scene.rebuildStaticIndex();

    int activeScene = 0;
    auto frameScene = [&](int which)
    {
        switch (which)
        {
        case 0:
            cameraObject->setPosition(glm::vec3(0.0f, 4.5f, 9.0f));
            cameraObject->lookAt(glm::vec3(0.0f, 3.0f, 0.0f));
            break;
        case 1:
            cameraObject->setPosition(glm::vec3(0.0f, 6.0f, -9.0f));
            cameraObject->lookAt(glm::vec3(0.0f, 5.0f, -18.0f));
            break;
        default:
            cameraObject->setPosition(glm::vec3(0.0f, 6.0f, 8.0f));
            cameraObject->lookAt(glm::vec3(0.0f, 0.5f, 18.0f));
            break;
        }
    };
    frameScene(activeScene);

    auto resetAll = [&]()
    {
        for (Cloth& cloth : cloths)
        {
            cloth.mesh.positions = cloth.restPositions;
            seedCloth(cloth);
            cloth.body.setCollisionWorld(&collisionWorld);
            uploadCloth(assets, cloth);
        }
    };

    bool paused = false;
    int substeps = 8;
    f32 windStrength = 0.0f;
    f32 simulationTime = 0.0f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        if (!paused)
        {
            const glm::vec3 wind(windStrength, 0.0f, windStrength * 0.3f);
            for (Cloth& cloth : cloths)
                cloth.body.setWind(wind);

            constexpr f32 kFixedStep = 1.0f / 120.0f;
            simulationTime += deltaTime;
            u32 steps = 0;
            while (simulationTime >= kFixedStep && steps < 8)
            {
                for (Cloth& cloth : cloths)
                    cloth.body.step(kFixedStep, static_cast<u32>(substeps));
                simulationTime -= kFixedStep;
                ++steps;
            }

            for (Cloth& cloth : cloths)
                uploadCloth(assets, cloth);
        }

        scene.update(deltaTime);
        engine.render(scene);

        ImGui::Begin("Soft Body Lab");
        ImGui::TextUnformatted("Space starts and stops the simulation.");
        ImGui::Checkbox("paused", &paused);
        ImGui::SliderInt("substeps", &substeps, 1, 16);
        ImGui::SliderFloat("wind", &windStrength, 0.0f, 20.0f);
        if (ImGui::Button("Reset"))
            resetAll();
        ImGui::Separator();

        bool sceneChanged = false;
        sceneChanged |= ImGui::RadioButton("bend types", &activeScene, 0);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Tres panos enrugados identicos, presos pelas duas filas de cima.\n"
                              "Cinzento: sem bend - fica enrugado.\n"
                              "Azul: bend por distancia (o default da referencia).\n"
                              "Vermelho: bend dihedral - alisa as rugas pelo angulo real.");
        sceneChanged |= ImGui::RadioButton("long range attachments", &activeScene, 1);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Arestas amolecidas de proposito.\n"
                              "Laranja: sem LRA - estica como elastico.\n"
                              "Verde: com LRA - a trela segura o comprimento.");
        sceneChanged |= ImGui::RadioButton("friction row", &activeScene, 2);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Panos lancados a 5 m/s sobre tiras com friccao 0.0 a 1.0\n"
                              "(claro = escorregadio). Quanto mais escura a tira,\n"
                              "mais cedo o pano para.");
        if (sceneChanged)
            frameScene(activeScene);
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
