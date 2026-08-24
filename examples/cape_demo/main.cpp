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

// A grid, top row pinned to the shoulder line so it swings from the neck,
// widening towards the hem the way a cloak flares as it hangs. `backAxis`
// points away from the chest - the fabric is authored already behind the
// back, not draped there by the solver, since nothing pushes it out from
// inside the torso otherwise.
void buildCapeMesh(MeshData& mesh, u32 cols, u32 rows, const glm::vec3& leftAnchor,
                   const glm::vec3& neckAnchor, const glm::vec3& rightAnchor, f32 drop,
                   f32 widthTaper, f32 setback, const glm::vec3& backAxis)
{
    mesh.clear();
    mesh.positions.resize(cols * rows);
    mesh.uvs.resize(cols * rows);

    const glm::vec3 centre = (leftAnchor + rightAnchor) * 0.5f;

    for (u32 r = 0; r < rows; ++r)
    {
        const f32 t = rows > 1 ? static_cast<f32>(r) / static_cast<f32>(rows - 1) : 0.0f;
        const f32 scale = glm::mix(1.0f, widthTaper, t);
        const f32 depth = t * drop;
        const f32 back = setback * glm::mix(0.35f, 1.0f, t);

        for (u32 c = 0; c < cols; ++c)
        {
            const f32 u = cols > 1 ? static_cast<f32>(c) / static_cast<f32>(cols - 1) : 0.0f;
            const glm::vec3 top = u < 0.5f
                                      ? glm::mix(leftAnchor, neckAnchor, u * 2.0f)
                                      : glm::mix(neckAnchor, rightAnchor, (u - 0.5f) * 2.0f);
            const glm::vec3 flared = centre + (top - centre) * scale;
            const glm::vec3 position =
                flared + glm::vec3(0.0f, -depth, 0.0f) + backAxis * back;

            const u32 index = r * cols + c;
            mesh.positions[index] = position;
            mesh.uvs[index] = glm::vec2(u, t);
        }
    }

    mesh.indices.reserve(static_cast<usize>(cols - 1) * (rows - 1) * 6);
    for (u32 r = 0; r + 1 < rows; ++r)
    {
        for (u32 c = 0; c + 1 < cols; ++c)
        {
            const u32 i0 = r * cols + c;
            const u32 i1 = i0 + 1;
            const u32 i2 = i0 + cols;
            const u32 i3 = i2 + 1;
            mesh.indices.push_back(i0);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i1);
            mesh.indices.push_back(i2);
            mesh.indices.push_back(i3);
        }
    }

    SubMesh sub;
    sub.indexOffset = 0;
    sub.indexCount = static_cast<u32>(mesh.indices.size());
    sub.materialSlot = 0;
    mesh.submeshes.push_back(sub);
    mesh.materials.push_back(makeLit(glm::vec3(0.12f, 0.16f, 0.42f), 0.55f));
}

struct Cape
{
    Physics::SoftBody body;
    MeshData mesh;
    MeshHandle handle;
    GameObject* object = nullptr;
    u32 cols = 0;
    u32 rows = 0;
};

void uploadCape(AssetManager& assets, Cape& cape)
{
    for (u32 i = 0; i < cape.body.particleCount(); ++i)
        cape.mesh.positions[i] = cape.body.particle(i).position;
    assets.computeNormals(cape.mesh);
    assets.updateMeshVertices(cape.handle, cape.mesh);
    assets.computeBounds(cape.mesh);
    assets.computeSubMeshBounds(cape.mesh);
    for (u32 i = 0; i < cape.mesh.submeshes.size(); ++i)
        assets.updateSubMeshBounds(cape.handle, i, cape.mesh.submeshes[i].bounds);
}

} // namespace

#if RADION_ENABLE_FBX_LOADER

int runDemo()
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Cloth Cape - XPBD cloth pinned to the shoulder line";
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
        Log::error("CapeDemo: missing %s", fbxFile);
        return 1;
    }
    FbxImporter fbxImporter;
    MeshData meshData;
    Skeleton modelSkeleton;
    if (!fbxImporter.import(fbxFile, fbxBytes, files, meshData) ||
        !loadFbxSkeleton(fbxFile, files, modelSkeleton))
    {
        Log::error("CapeDemo: could not load %s", fbxFile);
        return 1;
    }
    std::vector<AnimationClip> modelAnimations;
    {
        AnimationClip clip;
        if (!loadFbxAnimation("Idle.fbx", files, modelSkeleton, clip, false))
        {
            Log::error("CapeDemo: could not load Idle.fbx");
            return 1;
        }
        modelAnimations.push_back(std::move(clip));
    }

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
        Log::error("CapeDemo: could not upload the doll");
        return 1;
    }

    const AnimationSetHandle animationSet = Animations().create(modelSkeleton, modelAnimations);
    if (!animationSet.valid())
    {
        Log::error("CapeDemo: could not create the animation set");
        return 1;
    }

    Scene scene;

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(3.0f);
    controller->setLookButton(RIGHT);
    constexpr f32 kFieldOfView = 55.0f;
    camera->setPerspective(kFieldOfView, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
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

    const MeshHandle groundMesh = assets.createPlane(30.0f, 30.0f, 8, 8, 6.0f);
    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* renderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.40f, 0.42f, 0.45f), 0.9f));
    groundObject->setStatic(true);

    // First pose, so the bone positions read below are real.
    scene.update(0.0f);

    const Skeleton* skeleton = animator->skeleton();
    if (skeleton)
    {
        std::fprintf(stderr, "[CapeDemo] skeleton bones (%u):\n",
                     static_cast<unsigned>(skeleton->boneCount()));
        for (u32 b = 0; b < skeleton->boneCount(); ++b)
            std::fprintf(stderr, "  [%u] parent=%d name=%s\n", static_cast<unsigned>(b),
                         skeleton->bone(b).parent, skeleton->bone(b).name.c_str());
    }
    const s32 leftShoulder = skeleton ? skeleton->findBone("mixamorig:LeftShoulder") : -1;
    const s32 rightShoulder = skeleton ? skeleton->findBone("mixamorig:RightShoulder") : -1;
    const s32 neck = skeleton ? skeleton->findBone("mixamorig:Neck") : -1;
    const s32 spine2 = skeleton ? skeleton->findBone("mixamorig:Spine2") : -1;
    const s32 hips = skeleton ? skeleton->findBone("mixamorig:Hips") : -1;
    const s32 leftArm = skeleton ? skeleton->findBone("mixamorig:LeftArm") : -1;
    const s32 rightArm = skeleton ? skeleton->findBone("mixamorig:RightArm") : -1;
    const s32 leftForeArm = skeleton ? skeleton->findBone("mixamorig:LeftForeArm") : -1;
    const s32 rightForeArm = skeleton ? skeleton->findBone("mixamorig:RightForeArm") : -1;
    const s32 headTop = skeleton ? skeleton->findBone("mixamorig:HeadTop_End") : -1;
    if (leftShoulder < 0 || rightShoulder < 0 || neck < 0 || spine2 < 0 || hips < 0)
    {
        Log::error("CapeDemo: missing an expected bone in the skeleton");
        return 1;
    }

    auto boneWorld = [&](s32 bone) -> glm::vec3
    {
        glm::vec3 model{0.0f};
        if (bone < 0 || !animator->boneGlobalPosition(bone, model))
            return glm::vec3(0.0f);
        return glm::vec3(doll->globalTransform() * glm::vec4(model, 1.0f));
    };

    // The doll's actual scale isn't known ahead of time - some FBX exports
    // are centimetres, some are already metres - so the camera is framed
    // from the measured bone heights instead of a guessed constant. Without
    // this the cape (near the top of the rig) is the first thing to fall
    // outside the frame if the guess is wrong.
    const f32 headHeight = headTop >= 0 ? boneWorld(headTop).y : boneWorld(neck).y * 1.15f;
    const f32 lookHeight = headHeight * 0.55f;
    const f32 cameraDistance = glm::max(headHeight * 1.5f, 1.5f);
    cameraObject->setPosition(glm::vec3(0.0f, lookHeight, cameraDistance));
    cameraObject->lookAt(glm::vec3(0.0f, lookHeight, 0.0f));

    constexpr u32 kCols = 22;
    constexpr u32 kRows = 16;

    f32 drop = 0.62f;
    f32 widthTaper = 1.35f;
    f32 setback = 0.08f;
    bool flipSetback = false;

    Cape cape;
    cape.cols = kCols;
    cape.rows = kRows;

    f32 structuralCompliance = 0.0f;
    f32 bendCompliance = 3.0e-4f;
    int iterations = 8;
    bool useAttachments = true;
    bool bodyColliders = true;
    f32 lraMultiplier = 1.05f;
    f32 collisionMargin = 0.02f;

    // Perpendicular to the shoulder line and to world up - one of the two
    // directions is "behind the back". `flipSetback` corrects it once the
    // demo is on screen instead of guessing the model's forward axis blind.
    auto backAxis = [&]() -> glm::vec3
    {
        const glm::vec3 shoulderLine =
            glm::normalize(boneWorld(rightShoulder) - boneWorld(leftShoulder));
        glm::vec3 axis = glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), shoulderLine));
        return flipSetback ? -axis : axis;
    };

    Physics::PhysicsWorld collisionWorld;
    struct Collider
    {
        Physics::CapsuleShape shape{0.1f, 0.2f};
        Physics::RigidBody body;
        u32 id = 0;
        s32 boneFrom = -1;
        s32 boneTo = -1;
        f32 radius = 0.1f;
        glm::vec3 previousCentre{0.0f};
        glm::quat previousRotation{1.0f, 0.0f, 0.0f, 0.0f};
        bool initialized = false;
    };
    std::array<Collider, 3> colliders = {Collider{Physics::CapsuleShape(0.14f, 0.16f), {}, 0,
                                                   hips, spine2, 0.14f},
                                         Collider{Physics::CapsuleShape(0.06f, 0.13f), {}, 0,
                                                   leftArm, leftForeArm, 0.06f},
                                         Collider{Physics::CapsuleShape(0.06f, 0.13f), {}, 0,
                                                   rightArm, rightForeArm, 0.06f}};
    for (Collider& collider : colliders)
    {
        collider.body.setBodyType(Physics::BodyType::Kinematic);
        Physics::BodyEntry entry;
        entry.body = &collider.body;
        entry.shape = &collider.shape;
        entry.friction = 0.5f;
        collider.id = collisionWorld.addBody(entry);
    }

    auto seedSolver = [&]()
    {
        cape.body.setParticles(cape.mesh.positions.data(),
                               static_cast<u32>(cape.mesh.positions.size()), 0.25f);
        cape.body.buildFromMesh(cape.mesh.indices.data(),
                                static_cast<u32>(cape.mesh.indices.size()), structuralCompliance,
                                bendCompliance);
        for (u32 i = 0; i < kCols; ++i)
            cape.body.setPinned(i, true);
        if (useAttachments)
            cape.body.buildAttachments(lraMultiplier);
        cape.body.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
        cape.body.setMaxLinearVelocity(20.0f);
        cape.body.setCollisionMargin(collisionMargin);
        cape.body.setCollisionWorld(&collisionWorld);
    };

    auto reshape = [&]()
    {
        buildCapeMesh(cape.mesh, kCols, kRows, boneWorld(leftShoulder), boneWorld(neck),
                     boneWorld(rightShoulder), drop, widthTaper, setback, backAxis());
        seedSolver();
        assets.computeNormals(cape.mesh);
        assets.computeBounds(cape.mesh);
        assets.computeSubMeshBounds(cape.mesh);
        assets.updateMeshVertices(cape.handle, cape.mesh);
        for (u32 i = 0; i < cape.mesh.submeshes.size(); ++i)
            assets.updateSubMeshBounds(cape.handle, i, cape.mesh.submeshes[i].bounds);
    };

    buildCapeMesh(cape.mesh, kCols, kRows, boneWorld(leftShoulder), boneWorld(neck),
                 boneWorld(rightShoulder), drop, widthTaper, setback, backAxis());
    seedSolver();

    assets.computeNormals(cape.mesh);
    assets.computeBounds(cape.mesh);
    assets.computeSubMeshBounds(cape.mesh);
    cape.handle = assets.createDynamicMesh(cape.mesh);
    if (!cape.handle.valid())
    {
        Log::error("CapeDemo: could not upload the cape");
        return 1;
    }
    cape.object = scene.createGameObject("Cape");
    if (MeshRenderer* renderer = cape.object->addComponent<MeshRenderer>(cape.handle))
    {
        Material material = makeLit(glm::vec3(0.12f, 0.16f, 0.42f), 0.55f);
        material.flags |= MaterialTwoSided;
        renderer->setMaterialOverride(0, material);
    }

    scene.rebuildStaticIndex();

    bool paused = false;
    bool showSkeleton = false;
    f32 windStrength = 0.0f;
    f32 simulationTime = 0.0f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        scene.update(deltaTime);

        if (!paused)
        {
            const glm::vec3 axis = backAxis();
            const glm::vec3 left = boneWorld(leftShoulder);
            const glm::vec3 right = boneWorld(rightShoulder);
            const glm::vec3 neckPos = boneWorld(neck);
            const glm::vec3 centre = (left + right) * 0.5f;
            for (u32 c = 0; c < kCols; ++c)
            {
                const f32 u = kCols > 1 ? static_cast<f32>(c) / static_cast<f32>(kCols - 1) : 0.0f;
                const glm::vec3 top = u < 0.5f ? glm::mix(left, neckPos, u * 2.0f)
                                               : glm::mix(neckPos, right, (u - 0.5f) * 2.0f);
                cape.body.particle(c).position = top + axis * (setback * 0.35f);
            }
            (void)centre;

            for (Collider& collider : colliders)
            {
                const glm::vec3 from = boneWorld(collider.boneFrom);
                const glm::vec3 to = boneWorld(collider.boneTo);
                const glm::vec3 segment = to - from;
                const f32 length = glm::length(segment);
                const glm::vec3 boneAxis =
                    length > 1.0e-6f ? segment / length : glm::vec3(0.0f, 1.0f, 0.0f);
                const glm::vec3 centreBone = (from + to) * 0.5f;
                collider.shape = Physics::CapsuleShape(collider.radius, length * 0.5f);
                const glm::quat rotation =
                    rotationBetween(glm::vec3(0.0f, 1.0f, 0.0f), boneAxis);
                collider.body.setPosition(centreBone);
                collider.body.setOrientation(rotation);
                collider.body.setVelocity(collider.initialized
                                              ? (centreBone - collider.previousCentre) /
                                                    glm::max(deltaTime, 1.0e-6f)
                                              : glm::vec3(0.0f));
                collider.body.setAngularVelocity(
                    collider.initialized
                        ? angularVelocityBetween(collider.previousRotation, rotation,
                                                 glm::max(deltaTime, 1.0e-6f))
                        : glm::vec3(0.0f));
                collider.previousCentre = centreBone;
                collider.previousRotation = rotation;
                collider.initialized = true;
                if (Physics::BodyEntry* entry = collisionWorld.body(collider.id))
                    entry->enabled = bodyColliders;
            }
            cape.body.setWind(glm::vec3(windStrength, 0.0f, windStrength * 0.3f));

            constexpr f32 kFixedStep = 1.0f / 120.0f;
            simulationTime += deltaTime;
            u32 steps = 0;
            while (simulationTime >= kFixedStep && steps < 8)
            {
                cape.body.step(kFixedStep, static_cast<u32>(iterations));
                simulationTime -= kFixedStep;
                ++steps;
            }

            uploadCape(assets, cape);
        }

        doll->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);
        engine.render(scene);

        ImGui::Begin("Cloth Cape");
        ImGui::Checkbox("paused (space)", &paused);
        ImGui::SliderFloat("wind", &windStrength, 0.0f, 3.0f, "%.2f");
        ImGui::SliderInt("substeps", &iterations, 1, 16);
        ImGui::Checkbox("body colliders", &bodyColliders);
        ImGui::Checkbox("skeleton", &showSkeleton);
        ImGui::Separator();

        bool shapeDirty = false;
        shapeDirty |= ImGui::SliderFloat("length", &drop, 0.20f, 1.20f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Comprimento da capa a partir da linha dos ombros.");
        shapeDirty |= ImGui::SliderFloat("hem flare", &widthTaper, 1.0f, 2.2f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Alargamento da bainha em relacao aos ombros.");
        shapeDirty |= ImGui::SliderFloat("setback", &setback, 0.0f, 0.30f, "%.2f");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Distancia inicial da capa por detras das costas.");
        if (ImGui::Checkbox("flip setback", &flipSetback))
            shapeDirty = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Inverte o lado se a capa nascer virada para o peito.");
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
                    static_cast<double>(cape.body.worstStretch()));
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}

#else

int main(int, char**)
{
    std::fprintf(stderr, "radion_demo_cape needs RADION_ENABLE_FBX_LOADER=ON at configure "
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
