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
#include "Skeleton.h"
#include "collision/CollisionShape.h"
#include "dynamics/PhysicsWorld.h"
#include "softbody/SoftBody.h"

#if RADION_ENABLE_FBX_LOADER
#include "FbxImporter.h"
#endif

#include <cstdio>
#include <filesystem>
#include <imgui.h>

using namespace Radion;

namespace
{

constexpr f32 kSceneRadius = 25.0f;
constexpr f32 kTwoPi = 6.28318530718f;

glm::quat rotationBetween(const glm::vec3& from, const glm::vec3& to)
{
    const f32 cosine = glm::clamp(glm::dot(from, to), -1.0f, 1.0f);
    if (cosine > 0.9999f)
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (cosine < -0.9999f)
        return glm::angleAxis(glm::pi<f32>(), glm::vec3(1.0f, 0.0f, 0.0f));
    const glm::vec3 axis = glm::cross(from, to);
    const f32 scale = std::sqrt((1.0f + cosine) * 2.0f);
    return glm::normalize(glm::quat(scale * 0.5f, axis / scale));
}

glm::vec3 angularVelocityBetween(const glm::quat& previous, const glm::quat& current, f32 dt)
{
    if (dt <= 0.0f)
        return glm::vec3(0.0f);
    glm::quat delta = glm::normalize(current * glm::conjugate(previous));
    if (delta.w < 0.0f)
        delta = -delta;
    const f32 angle = 2.0f * std::acos(glm::clamp(delta.w, -1.0f, 1.0f));
    const f32 sine = std::sqrt(glm::max(1.0f - delta.w * delta.w, 0.0f));
    if (sine < 1.0e-6f)
        return glm::vec3(0.0f);
    return glm::vec3(delta.x, delta.y, delta.z) * (angle / (sine * dt));
}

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

// A-line skirt as a triangle list: a waist ring and a hem ring, `slices`
// segments between them, no caps. Authored around `origin` with the waist at
// `origin` and the hem `drop` below it, in world units - the doll it hangs on
// is scaled 0.01 from an FBX authored in centimetres, and the SoftBody solver
// lives in world space.
void buildSkirtMesh(MeshData& mesh, u32 slices, const glm::vec3& origin, f32 waistRadius,
                    f32 hemRadius, f32 drop)
{
    mesh.clear();
    mesh.positions.resize(slices * 2);
    mesh.uvs.resize(slices * 2);
    for (u32 i = 0; i < slices; ++i)
    {
        const f32 a = static_cast<f32>(i) / static_cast<f32>(slices) * kTwoPi;
        const f32 c = std::cos(a);
        const f32 s = std::sin(a);
        mesh.positions[i] = origin + glm::vec3(c * waistRadius, 0.0f, s * waistRadius);
        mesh.positions[i + slices] = origin + glm::vec3(c * hemRadius, -drop, s * hemRadius);
        mesh.uvs[i] = glm::vec2(static_cast<f32>(i) / static_cast<f32>(slices), 0.0f);
        mesh.uvs[i + slices] = glm::vec2(static_cast<f32>(i) / static_cast<f32>(slices), 1.0f);
    }
    mesh.indices.reserve(slices * 6);
    for (u32 i = 0; i < slices; ++i)
    {
        const u32 next = (i + 1) % slices;
        mesh.indices.push_back(i);
        mesh.indices.push_back(next);
        mesh.indices.push_back(i + slices);
        mesh.indices.push_back(next);
        mesh.indices.push_back(next + slices);
        mesh.indices.push_back(i + slices);
    }

    SubMesh sub;
    sub.indexOffset = 0;
    sub.indexCount = static_cast<u32>(mesh.indices.size());
    sub.materialSlot = 0;
    mesh.submeshes.push_back(sub);
    mesh.materials.push_back(makeLit(glm::vec3(0.72f, 0.16f, 0.24f), 0.6f));
}

// The solver reads and writes the same positions the GPU mesh is built from,
// so there is no second copy of the topology to keep in step - the same
// arrangement as the softbody demo's Sheet.
struct Skirt
{
    Physics::SoftBody body;
    MeshData mesh;
    MeshHandle handle;
    GameObject* object = nullptr;
    u32 slices = 0;
};

void uploadSkirt(AssetManager& assets, Skirt& skirt)
{
    for (u32 i = 0; i < skirt.body.particleCount(); ++i)
        skirt.mesh.positions[i] = skirt.body.particle(i).position;
    assets.computeNormals(skirt.mesh);
    assets.updateMeshVertices(skirt.handle, skirt.mesh);
    assets.computeBounds(skirt.mesh);
    assets.computeSubMeshBounds(skirt.mesh);
    for (u32 i = 0; i < skirt.mesh.submeshes.size(); ++i)
        assets.updateSubMeshBounds(skirt.handle, i, skirt.mesh.submeshes[i].bounds);
}

} // namespace

#if RADION_ENABLE_FBX_LOADER

int runDemo()
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Cloth Skirt - XPBD cloth pinned to a bone";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/andromeda");
    files.addSearchPath(assetDirectory + "/models/andromeda/textures");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    AssetManager& assets = Assets();

    // ----------------------------------------------------------- the doll
    const char* fbxFile = "Andromeda.fbx";
    ByteArray fbxBytes = files.readBinary(fbxFile);
    if (fbxBytes.empty())
    {
        Log::error("SkirtDemo: missing %s", fbxFile);
        return 1;
    }
    FbxImporter fbxImporter;
    MeshData meshData;
    Skeleton modelSkeleton;
    if (!fbxImporter.import(fbxFile, fbxBytes, files, meshData) ||
        !loadFbxSkeleton(fbxFile, files, modelSkeleton))
    {
        Log::error("SkirtDemo: could not load %s", fbxFile);
        return 1;
    }
    std::vector<AnimationClip> modelAnimations;
    {
        AnimationClip clip;
        if (!loadFbxAnimation("Sad.fbx", files, modelSkeleton, clip, false))
        {
            Log::error("SkirtDemo: could not load Sad.fbx");
            return 1;
        }
        modelAnimations.push_back(std::move(clip));
    }

    // The FBX's texture paths point at the exporting machine - keep just the
    // basename and let FileSystem's search paths resolve them.
    for (std::string& file : meshData.materialTextureFiles)
        if (!file.empty())
            file = std::filesystem::path(file).filename().string();
    for (std::string& file : meshData.materialNormalFiles)
        if (!file.empty())
            file = std::filesystem::path(file).filename().string();

    assets.recalculateTangents(meshData);
    assets.computeBounds(meshData);
    assets.computeSubMeshBounds(meshData);
    const MeshHandle dollMesh = assets.createMesh(meshData);
    if (!dollMesh.valid())
    {
        Log::error("SkirtDemo: could not upload the doll");
        return 1;
    }

    const AnimationSetHandle animationSet = Animations().create(modelSkeleton, modelAnimations);
    if (!animationSet.valid())
    {
        Log::error("SkirtDemo: could not create the animation set");
        return 1;
    }

    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(3.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 1.35f, 3.1f));
    cameraObject->lookAt(glm::vec3(0.0f, 0.95f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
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

    GameObject* doll = scene.createGameObject("Andromeda");
    doll->addComponent<MeshRenderer>(dollMesh);
    Animator* animator = doll->addComponent<Animator>();
    doll->setScale(glm::vec3(0.01f)); // FBX files are commonly centimetres.
    animator->bind(animationSet);
    animator->play(modelAnimations[0].name().c_str(), PlayMode::Loop, 0.0f);

    // Ground, so a hem that stretches past its rest length has something to
    // settle on.
    const MeshHandle groundMesh = assets.createPlane(30.0f, 30.0f, 8, 8, 6.0f);
    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* renderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.40f, 0.42f, 0.45f), 0.9f));
    groundObject->setStatic(true);

    // First pose, so the bone positions read below are real and the skirt is
    // authored where its pins will hold it - no first-frame drop.
    scene.update(0.0f);

    const Skeleton* skeleton = animator->skeleton();
    if (skeleton)
    {
        std::fprintf(stderr, "[SkirtDemo] skeleton bones (%u):\n",
                     static_cast<unsigned>(skeleton->boneCount()));
        for (u32 b = 0; b < skeleton->boneCount(); ++b)
            std::fprintf(stderr, "  [%u] parent=%d name=%s\n", static_cast<unsigned>(b),
                         skeleton->bone(b).parent, skeleton->bone(b).name.c_str());
    }
    // Mixamo exports these with a "mixamorig:" namespace prefix - the dump
    // above is the source of truth for whatever model replaces this one.
    const s32 hips = skeleton ? skeleton->findBone("mixamorig:Hips") : -1;
    const s32 leftThigh = skeleton ? skeleton->findBone("mixamorig:LeftUpLeg") : -1;
    const s32 leftKnee = skeleton ? skeleton->findBone("mixamorig:LeftLeg") : -1;
    const s32 leftAnkle = skeleton ? skeleton->findBone("mixamorig:LeftFoot") : -1;
    const s32 rightThigh = skeleton ? skeleton->findBone("mixamorig:RightUpLeg") : -1;
    const s32 rightKnee = skeleton ? skeleton->findBone("mixamorig:RightLeg") : -1;
    const s32 rightAnkle = skeleton ? skeleton->findBone("mixamorig:RightFoot") : -1;
    if (hips < 0)
    {
        Log::error("SkirtDemo: no Hips bone in the skeleton");
        return 1;
    }

    glm::vec3 hipsModel{0.0f};
    animator->boneGlobalPosition(hips, hipsModel);
    const glm::mat4 dollWorld = doll->globalTransform();
    const glm::vec3 hipsWorld = glm::vec3(dollWorld * glm::vec4(hipsModel, 1.0f));

    constexpr u32 kSlices = 40;

    // The shape sliders below edit these live. waist radius is the tightness
    // at the belt, hem radius the flare at the bottom, drop the length, waist
    // height lifts the whole garment up the body.
    f32 waistRadius = 0.30f;
    f32 hemRadius = 0.58f;
    f32 drop = 0.55f;
    f32 waistRaise = 0.0f;

    Skirt skirt;
    skirt.slices = kSlices;

    f32 structuralCompliance = 0.0f;
    f32 bendCompliance = 1.0e-4f;
    int iterations = 8;
    bool useAttachments = true;
    bool legColliders = true;
    f32 lraMultiplier = 1.02f;
    f32 collisionMargin = 0.02f;

    // Model-space bone position lifted to the doll's world transform.
    auto boneWorld = [&](s32 bone) -> glm::vec3
    {
        glm::vec3 model{0.0f};
        if (bone < 0 || !animator->boneGlobalPosition(bone, model))
            return glm::vec3(0.0f);
        return glm::vec3(doll->globalTransform() * glm::vec4(model, 1.0f));
    };

    constexpr f32 kLegRadius = 0.09f;
    std::array<Physics::CapsuleShape, 4> legShapes = {
        Physics::CapsuleShape(kLegRadius, 0.2f), Physics::CapsuleShape(kLegRadius, 0.2f),
        Physics::CapsuleShape(kLegRadius, 0.2f), Physics::CapsuleShape(kLegRadius, 0.2f)};
    std::array<Physics::RigidBody, 4> legBodies;
    std::array<u32, 4> legBodyIds{};
    Physics::PhysicsWorld collisionWorld;
    for (u32 i = 0; i < legBodies.size(); ++i)
    {
        legBodies[i].setBodyType(Physics::BodyType::Kinematic);
        Physics::BodyEntry entry;
        entry.body = &legBodies[i];
        entry.shape = &legShapes[i];
        entry.friction = 0.5f;
        legBodyIds[i] = collisionWorld.addBody(entry);
    }

    // Seeds the solver from the mesh as it stands: rest lengths come from the
    // current positions, the top ring is pinned, LRA optional. A re-seed after
    // the skirt has draped keeps the current shape instead of snapping back to
    // the authored cone.
    auto seedSolver = [&]()
    {
        skirt.body.setParticles(skirt.mesh.positions.data(),
                                static_cast<u32>(skirt.mesh.positions.size()), 0.4f);
        skirt.body.buildFromMesh(skirt.mesh.indices.data(),
                                 static_cast<u32>(skirt.mesh.indices.size()), structuralCompliance,
                                 bendCompliance);
        for (u32 i = 0; i < kSlices; ++i)
            skirt.body.setPinned(i, true);
        if (useAttachments)
            skirt.body.buildAttachments(lraMultiplier);
        skirt.body.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
        skirt.body.setMaxLinearVelocity(20.0f);
        skirt.body.setCollisionMargin(collisionMargin);
        skirt.body.setCollisionWorld(&collisionWorld);
    };

    // Shape rebuild: new geometry around the waist anchor, re-seed the solver
    // and push the new rest pose up immediately, so the change is visible even
    // while paused. Vertex/index counts are unchanged (same slices), so the
    // dynamic mesh buffers stay valid. Only called once the handle exists.
    auto reshape = [&]()
    {
        const glm::vec3 anchor = boneWorld(hips) + glm::vec3(0.0f, waistRaise, 0.0f);
        buildSkirtMesh(skirt.mesh, kSlices, anchor, waistRadius, hemRadius, drop);
        seedSolver();
        assets.computeNormals(skirt.mesh);
        assets.computeBounds(skirt.mesh);
        assets.computeSubMeshBounds(skirt.mesh);
        assets.updateMeshVertices(skirt.handle, skirt.mesh);
        for (u32 i = 0; i < skirt.mesh.submeshes.size(); ++i)
            assets.updateSubMeshBounds(skirt.handle, i, skirt.mesh.submeshes[i].bounds);
    };

    // First shape, seeded around where the hips are now.
    buildSkirtMesh(skirt.mesh, kSlices, hipsWorld, waistRadius, hemRadius, drop);
    seedSolver();

    assets.computeNormals(skirt.mesh);
    assets.computeBounds(skirt.mesh);
    assets.computeSubMeshBounds(skirt.mesh);
    skirt.handle = assets.createDynamicMesh(skirt.mesh);
    if (!skirt.handle.valid())
    {
        Log::error("SkirtDemo: could not upload the skirt");
        return 1;
    }
    skirt.object = scene.createGameObject("Skirt");
    if (MeshRenderer* renderer = skirt.object->addComponent<MeshRenderer>(skirt.handle))
    {
        Material material = makeLit(glm::vec3(0.72f, 0.16f, 0.24f), 0.6f);
        material.flags |= MaterialTwoSided;
        renderer->setMaterialOverride(0, material);
    }

    scene.rebuildStaticIndex();

    bool paused = false;
    bool showSkeleton = false;
    f32 windStrength = 0.0f;
    f32 simulationTime = 0.0f;
    std::array<glm::vec3, 4> previousLegCentres{};
    std::array<glm::quat, 4> previousLegRotations = {
        glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
        glm::quat(1.0f, 0.0f, 0.0f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)};
    bool legCollidersInitialized = false;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        scene.update(deltaTime); // animates the doll first, so the bone
                                 // positions read below are this frame's.

        if (!paused)
        {
            // The waist ring follows the Hips bone: pinned particles are
            // skipped by the solver's predict/collide, so writing their
            // position here is a kinematic drive - the ring sits where the
            // hip is and the fabric hangs off it.
            const glm::vec3 hipPos = boneWorld(hips) + glm::vec3(0.0f, waistRaise, 0.0f);
            for (u32 i = 0; i < kSlices; ++i)
            {
                const f32 a = static_cast<f32>(i) / static_cast<f32>(kSlices) * kTwoPi;
                skirt.body.particle(i).position =
                    hipPos + glm::vec3(std::cos(a) * waistRadius, 0.0f, std::sin(a) * waistRadius);
            }

            // Two engine capsule bodies per leg. SoftBody queries these same
            // CollisionShape instances through PhysicsWorld.
            u32 colliderIndex = 0;
            auto updateLegCollider = [&](const glm::vec3& from, const glm::vec3& to)
            {
                const glm::vec3 segment = to - from;
                const f32 length = glm::length(segment);
                const glm::vec3 axis = length > 1.0e-6f ? segment / length
                                                        : glm::vec3(0.0f, 1.0f, 0.0f);
                const glm::vec3 centre = (from + to) * 0.5f;
                legShapes[colliderIndex] =
                    Physics::CapsuleShape(kLegRadius, length * 0.5f);
                const glm::quat rotation =
                    rotationBetween(glm::vec3(0.0f, 1.0f, 0.0f), axis);
                legBodies[colliderIndex].setPosition(centre);
                legBodies[colliderIndex].setOrientation(rotation);
                legBodies[colliderIndex].setVelocity(
                    legCollidersInitialized
                        ? (centre - previousLegCentres[colliderIndex]) /
                              glm::max(deltaTime, 1.0e-6f)
                        : glm::vec3(0.0f));
                legBodies[colliderIndex].setAngularVelocity(
                    legCollidersInitialized
                        ? angularVelocityBetween(previousLegRotations[colliderIndex], rotation,
                                                 glm::max(deltaTime, 1.0e-6f))
                        : glm::vec3(0.0f));
                previousLegCentres[colliderIndex] = centre;
                previousLegRotations[colliderIndex] = rotation;
                ++colliderIndex;
            };
            const glm::vec3 leftThighPos = boneWorld(leftThigh);
            const glm::vec3 leftKneePos = boneWorld(leftKnee);
            const glm::vec3 leftAnklePos = boneWorld(leftAnkle);
            const glm::vec3 rightThighPos = boneWorld(rightThigh);
            const glm::vec3 rightKneePos = boneWorld(rightKnee);
            const glm::vec3 rightAnklePos = boneWorld(rightAnkle);
            updateLegCollider(leftThighPos, leftKneePos);
            updateLegCollider(leftKneePos, leftAnklePos);
            updateLegCollider(rightThighPos, rightKneePos);
            updateLegCollider(rightKneePos, rightAnklePos);
            legCollidersInitialized = true;
            for (u32 i = 0; i < legBodyIds.size(); ++i)
                if (Physics::BodyEntry* entry = collisionWorld.body(legBodyIds[i]))
                    entry->enabled = legColliders;
            skirt.body.setWind(glm::vec3(windStrength, 0.0f, windStrength * 0.3f));

            // A fixed step, not the frame's - same as the softbody demo: the
            // drape depends on how much time each step covers.
            constexpr f32 kFixedStep = 1.0f / 120.0f;
            simulationTime += deltaTime;
            u32 steps = 0;
            while (simulationTime >= kFixedStep && steps < 8)
            {
                skirt.body.step(kFixedStep, static_cast<u32>(iterations));
                simulationTime -= kFixedStep;
                ++steps;
            }

            uploadSkirt(assets, skirt);
        }

        doll->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);
        engine.render(scene);

        ImGui::Begin("Cloth Skirt");
        ImGui::Checkbox("paused (space)", &paused);
        ImGui::SliderFloat("wind", &windStrength, 0.0f, 3.0f, "%.2f");
        ImGui::SliderInt("substeps", &iterations, 1, 16);
        ImGui::Checkbox("leg colliders", &legColliders);
        ImGui::Checkbox("skeleton", &showSkeleton);
        ImGui::Separator();

        bool shapeDirty = false;
        shapeDirty |= ImGui::SliderFloat("waist height", &waistRaise, -0.25f, 0.50f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Sobe/desce a saia no corpo (m), em relacao ao osso Hips.");
        shapeDirty |= ImGui::SliderFloat("waist radius", &waistRadius, 0.12f, 0.55f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Aperto na cintura: mais pequeno = mais justa ao corpo.");
        shapeDirty |= ImGui::SliderFloat("hem width", &hemRadius, 0.25f, 1.20f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Largura da bainha: mais largo = mais rodada no fundo.");
        shapeDirty |= ImGui::SliderFloat("length", &drop, 0.15f, 1.00f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Comprimento: a bainha fica a esta distancia abaixo da cintura.");
        if (shapeDirty)
            reshape();
        ImGui::Separator();

        if (ImGui::Checkbox("LRA attachments", &useAttachments) ||
            ImGui::SliderFloat("structural compliance", &structuralCompliance, 0.0f, 2.0e-3f,
                               "%.5f") ||
            ImGui::SliderFloat("bend compliance", &bendCompliance, 0.0f, 2.0e-3f, "%.5f") ||
            ImGui::SliderFloat("collision margin", &collisionMargin, 0.0f, 0.1f, "%.3f"))
            seedSolver();
        ImGui::Text("worst stretch: %.2f (1 = inextensible)",
                    static_cast<double>(skirt.body.worstStretch()));
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

#else

int main(int, char**)
{
    std::fprintf(stderr, "radion_demo_skirt needs RADION_ENABLE_FBX_LOADER=ON at configure "
                         "time (the build-fbx tree has it).\n");
    return 1;
}

#endif

#if RADION_ENABLE_FBX_LOADER
int main(int, char**)
{
    return runDemo();
}
#endif
