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
#include "dynamics/HingeJoint.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/PointJoint.h"
#include "softbody/SoftBody.h"

#if RADION_ENABLE_FBX_LOADER
#include "FbxImporter.h"
#endif

#include <array>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <imgui.h>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

constexpr f32 kSceneRadius = 25.0f;

enum TrackedBone : u32
{
    TrackHips = 0,
    TrackSpine2,
    TrackNeck,
    TrackHead,
    TrackLeftArm,
    TrackLeftForeArm,
    TrackLeftHand,
    TrackRightArm,
    TrackRightForeArm,
    TrackRightHand,
    TrackLeftUpLeg,
    TrackLeftLeg,
    TrackLeftFoot,
    TrackRightUpLeg,
    TrackRightLeg,
    TrackRightFoot,
    TrackBoneCount
};

enum RagdollPart : u32
{
    PartTorso = 0,
    PartHead,
    PartLeftArmUpper,
    PartLeftArmLower,
    PartRightArmUpper,
    PartRightArmLower,
    PartLeftLegUpper,
    PartLeftLegLower,
    PartRightLegUpper,
    PartRightLegLower,
    PartCount
};

enum class DemoState : u8
{
    Animated,
    Ragdoll
};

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

// Perpendicular to both segments of a two-bone limb - the natural hinge axis
// for the elbow/knee in whatever pose the limb is caught in. A straight limb
// makes the two segments collinear, and the cross product degenerates to
// nothing useful, so the caller's lateral body axis stands in for it there.
glm::vec3 hingeAxisFromSegments(const glm::vec3& upperDirection, const glm::vec3& lowerDirection,
                                const glm::vec3& fallback)
{
    const glm::vec3 axis = glm::cross(upperDirection, lowerDirection);
    const f32 length = glm::length(axis);
    if (length < 1.0e-4f)
        return glm::normalize(fallback);
    return axis / length;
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

// A bone-following kinematic capsule the cape solver bounces off while the
// doll is animated. Retired (disabled) the moment the ragdoll takes over -
// see the report on why the cape goes uncollided against the body then.
struct BoneCollider
{
    CapsuleShape shape{0.1f, 0.2f};
    RigidBody body;
    u32 id = 0;
    s32 boneFrom = -1;
    s32 boneTo = -1;
    f32 radius = 0.1f;
    glm::vec3 previousCentre{0.0f};
    glm::quat previousRotation{1.0f, 0.0f, 0.0f, 0.0f};
    bool initialized = false;
};

// One rigid part of the ragdoll. Built once at start-up with a placeholder
// shape/mesh, and reconfigured in place - never recreated - every time the
// doll dies into a ragdoll, so the RigidBody/BodyEntry addresses the world
// and the joints hold stay valid across transitions.
struct RagdollBody
{
    RigidBody body;
    GameObject* object = nullptr;
    MeshRenderer* renderer = nullptr;
    MeshHandle mesh;
    glm::vec3 meshOffset{0.0f};
    u32 entryId = 0xFFFFFFFFu;
};

struct RagdollShapes
{
    BoxShape torso{glm::vec3(0.18f, 0.24f, 0.12f)};
    SphereShape head{0.12f};
    CapsuleShape leftArmUpper{0.06f, 0.10f};
    CapsuleShape leftArmLower{0.05f, 0.10f};
    CapsuleShape rightArmUpper{0.06f, 0.10f};
    CapsuleShape rightArmLower{0.05f, 0.10f};
    CapsuleShape leftLegUpper{0.07f, 0.15f};
    CapsuleShape leftLegLower{0.06f, 0.15f};
    CapsuleShape rightLegUpper{0.07f, 0.15f};
    CapsuleShape rightLegLower{0.06f, 0.15f};
};

} // namespace

#if RADION_ENABLE_FBX_LOADER

int runDemo()
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Ragdoll Character - animation dies into a physical ragdoll";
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
        Log::error("RagdollCharacter: missing %s", fbxFile);
        return 1;
    }
    FbxImporter fbxImporter;
    MeshData meshData;
    Skeleton modelSkeleton;
    if (!fbxImporter.import(fbxFile, fbxBytes, files, meshData) ||
        !loadFbxSkeleton(fbxFile, files, modelSkeleton))
    {
        Log::error("RagdollCharacter: could not load %s", fbxFile);
        return 1;
    }
    std::vector<AnimationClip> modelAnimations;
    {
        AnimationClip clip;
        if (!loadFbxAnimation("Idle.fbx", files, modelSkeleton, clip, false))
        {
            Log::error("RagdollCharacter: could not load Idle.fbx");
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
        Log::error("RagdollCharacter: could not upload the doll");
        return 1;
    }

    const AnimationSetHandle animationSet = Animations().create(modelSkeleton, modelAnimations);
    if (!animationSet.valid())
    {
        Log::error("RagdollCharacter: could not create the animation set");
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
    const s32 leftShoulder = skeleton ? skeleton->findBone("mixamorig:LeftShoulder") : -1;
    const s32 rightShoulder = skeleton ? skeleton->findBone("mixamorig:RightShoulder") : -1;
    const s32 neck = skeleton ? skeleton->findBone("mixamorig:Neck") : -1;
    const s32 headTop = skeleton ? skeleton->findBone("mixamorig:HeadTop_End") : -1;

    s32 trackBoneIndex[TrackBoneCount];
    trackBoneIndex[TrackHips] = skeleton ? skeleton->findBone("mixamorig:Hips") : -1;
    trackBoneIndex[TrackSpine2] = skeleton ? skeleton->findBone("mixamorig:Spine2") : -1;
    trackBoneIndex[TrackNeck] = neck;
    trackBoneIndex[TrackHead] = skeleton ? skeleton->findBone("mixamorig:Head") : -1;
    trackBoneIndex[TrackLeftArm] = skeleton ? skeleton->findBone("mixamorig:LeftArm") : -1;
    trackBoneIndex[TrackLeftForeArm] = skeleton ? skeleton->findBone("mixamorig:LeftForeArm") : -1;
    trackBoneIndex[TrackLeftHand] = skeleton ? skeleton->findBone("mixamorig:LeftHand") : -1;
    trackBoneIndex[TrackRightArm] = skeleton ? skeleton->findBone("mixamorig:RightArm") : -1;
    trackBoneIndex[TrackRightForeArm] =
        skeleton ? skeleton->findBone("mixamorig:RightForeArm") : -1;
    trackBoneIndex[TrackRightHand] = skeleton ? skeleton->findBone("mixamorig:RightHand") : -1;
    trackBoneIndex[TrackLeftUpLeg] = skeleton ? skeleton->findBone("mixamorig:LeftUpLeg") : -1;
    trackBoneIndex[TrackLeftLeg] = skeleton ? skeleton->findBone("mixamorig:LeftLeg") : -1;
    trackBoneIndex[TrackLeftFoot] = skeleton ? skeleton->findBone("mixamorig:LeftFoot") : -1;
    trackBoneIndex[TrackRightUpLeg] = skeleton ? skeleton->findBone("mixamorig:RightUpLeg") : -1;
    trackBoneIndex[TrackRightLeg] = skeleton ? skeleton->findBone("mixamorig:RightLeg") : -1;
    trackBoneIndex[TrackRightFoot] = skeleton ? skeleton->findBone("mixamorig:RightFoot") : -1;

    if (leftShoulder < 0 || rightShoulder < 0 || neck < 0 || trackBoneIndex[TrackHips] < 0 ||
        trackBoneIndex[TrackSpine2] < 0 || trackBoneIndex[TrackHead] < 0)
    {
        Log::error("RagdollCharacter: missing an expected bone in the skeleton");
        return 1;
    }
    for (u32 i = 0; i < TrackBoneCount; ++i)
        if (trackBoneIndex[i] < 0)
        {
            Log::error("RagdollCharacter: missing a tracked bone (index %u)", i);
            return 1;
        }

    auto boneWorld = [&](s32 bone) -> glm::vec3
    {
        glm::vec3 model{0.0f};
        if (bone < 0 || !animator->boneGlobalPosition(bone, model))
            return glm::vec3(0.0f);
        return glm::vec3(doll->globalTransform() * glm::vec4(model, 1.0f));
    };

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

    auto backAxis = [&]() -> glm::vec3
    {
        const glm::vec3 shoulderLine =
            glm::normalize(boneWorld(rightShoulder) - boneWorld(leftShoulder));
        glm::vec3 axis = glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), shoulderLine));
        return flipSetback ? -axis : axis;
    };

    // ------------------------------------------------- cape self-collision
    PhysicsWorld collisionWorld;
    std::array<BoneCollider, 7> colliders = {
        BoneCollider{CapsuleShape(0.14f, 0.16f), {}, 0, trackBoneIndex[TrackHips],
                     trackBoneIndex[TrackSpine2], 0.14f},
        BoneCollider{CapsuleShape(0.06f, 0.13f), {}, 0, trackBoneIndex[TrackLeftArm],
                     trackBoneIndex[TrackLeftForeArm], 0.06f},
        BoneCollider{CapsuleShape(0.06f, 0.13f), {}, 0, trackBoneIndex[TrackRightArm],
                     trackBoneIndex[TrackRightForeArm], 0.06f},
        BoneCollider{CapsuleShape(0.09f, 0.20f), {}, 0, trackBoneIndex[TrackLeftUpLeg],
                     trackBoneIndex[TrackLeftLeg], 0.09f},
        BoneCollider{CapsuleShape(0.07f, 0.20f), {}, 0, trackBoneIndex[TrackLeftLeg],
                     trackBoneIndex[TrackLeftFoot], 0.07f},
        BoneCollider{CapsuleShape(0.09f, 0.20f), {}, 0, trackBoneIndex[TrackRightUpLeg],
                     trackBoneIndex[TrackRightLeg], 0.09f},
        BoneCollider{CapsuleShape(0.07f, 0.20f), {}, 0, trackBoneIndex[TrackRightLeg],
                     trackBoneIndex[TrackRightFoot], 0.07f}};
    for (BoneCollider& collider : colliders)
    {
        collider.body.setBodyType(BodyType::Kinematic);
        BodyEntry entry;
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
        Log::error("RagdollCharacter: could not upload the cape");
        return 1;
    }
    cape.object = scene.createGameObject("Cape");
    if (MeshRenderer* renderer = cape.object->addComponent<MeshRenderer>(cape.handle))
    {
        Material material = makeLit(glm::vec3(0.12f, 0.16f, 0.42f), 0.55f);
        material.flags |= MaterialTwoSided;
        renderer->setMaterialOverride(0, material);
    }
    std::vector<glm::vec3> capeTorsoLocalOffset(kCols, glm::vec3(0.0f));

    // -------------------------------------------------------- the ragdoll
    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);
    ContactSolverSettings solverSettings;
    solverSettings.velocityIterations = 16;
    solverSettings.positionIterations = 6;
    world.setSolverSettings(solverSettings);

    RigidBody groundBody;
    groundBody.setBodyType(BodyType::Static);
    groundBody.setPosition(glm::vec3(0.0f, 0.0f, 0.0f));
    BoxShape groundShape(glm::vec3(kSceneRadius, 0.5f, kSceneRadius));
    {
        BodyEntry entry;
        entry.body = &groundBody;
        entry.shape = &groundShape;
        entry.friction = 0.8f;
        groundBody.setPosition(glm::vec3(0.0f, -0.5f, 0.0f));
        world.addBody(entry);
    }

    RagdollShapes shapes;
    std::array<RagdollBody, PartCount> parts;

    CollisionFilter ragdollFilter;
    ragdollFilter.group = 2;
    ragdollFilter.mask = ~2u;

    const glm::vec3 skinColor(0.85f, 0.65f, 0.55f);
    const glm::vec3 clothColor(0.22f, 0.26f, 0.32f);

    auto capsuleMeshOffset = [](const CapsuleShape& shape) -> glm::vec3
    {
        return glm::vec3(0.0f, -(shape.halfHeight() + shape.radius()), 0.0f);
    };

    auto addPart = [&](RagdollPart index, CollisionShape* shape, MeshHandle mesh,
                       const glm::vec3& meshOffset, const glm::vec3& color)
    {
        RagdollBody& part = parts[index];
        part.body.setBodyType(BodyType::Dynamic);
        part.body.setMass(1.0f);
        part.body.setDamping(0.999f, 0.995f);
        part.mesh = mesh;
        part.meshOffset = meshOffset;
        part.object = scene.createGameObject("RagdollPart");
        part.renderer = part.object->addComponent<MeshRenderer>(mesh);
        if (part.renderer)
            part.renderer->setMaterialOverride(0, makeLit(color, 0.6f));
        part.object->setVisible(false);

        BodyEntry entry;
        entry.body = &part.body;
        entry.shape = shape;
        entry.friction = 0.7f;
        entry.restitution = 0.05f;
        entry.filter = ragdollFilter;
        entry.enabled = false;
        part.entryId = world.addBody(entry);
    };

    addPart(PartTorso, &shapes.torso, assets.createBox(shapes.torso.halfExtents() * 2.0f),
           glm::vec3(0.0f), clothColor);
    addPart(PartHead, &shapes.head, assets.createSphere(shapes.head.radius(), 20, 14),
           glm::vec3(0.0f), skinColor);
    addPart(PartLeftArmUpper, &shapes.leftArmUpper,
           assets.createCapsule(shapes.leftArmUpper.radius(),
                                shapes.leftArmUpper.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.leftArmUpper), skinColor);
    addPart(PartLeftArmLower, &shapes.leftArmLower,
           assets.createCapsule(shapes.leftArmLower.radius(),
                                shapes.leftArmLower.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.leftArmLower), skinColor);
    addPart(PartRightArmUpper, &shapes.rightArmUpper,
           assets.createCapsule(shapes.rightArmUpper.radius(),
                                shapes.rightArmUpper.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.rightArmUpper), skinColor);
    addPart(PartRightArmLower, &shapes.rightArmLower,
           assets.createCapsule(shapes.rightArmLower.radius(),
                                shapes.rightArmLower.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.rightArmLower), skinColor);
    addPart(PartLeftLegUpper, &shapes.leftLegUpper,
           assets.createCapsule(shapes.leftLegUpper.radius(),
                                shapes.leftLegUpper.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.leftLegUpper), clothColor);
    addPart(PartLeftLegLower, &shapes.leftLegLower,
           assets.createCapsule(shapes.leftLegLower.radius(),
                                shapes.leftLegLower.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.leftLegLower), clothColor);
    addPart(PartRightLegUpper, &shapes.rightLegUpper,
           assets.createCapsule(shapes.rightLegUpper.radius(),
                                shapes.rightLegUpper.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.rightLegUpper), clothColor);
    addPart(PartRightLegLower, &shapes.rightLegLower,
           assets.createCapsule(shapes.rightLegLower.radius(),
                                shapes.rightLegLower.halfHeight() * 2.0f, 14, 10),
           capsuleMeshOffset(shapes.rightLegLower), clothColor);

    auto configureLimb = [&](RagdollBody& part, CapsuleShape& shape, f32 radius, f32 mass,
                             const glm::vec3& from, const glm::vec3& to,
                             const glm::vec3& velocityFrom, const glm::vec3& velocityTo)
    {
        const glm::vec3 segment = to - from;
        const f32 length = glm::length(segment);
        const glm::vec3 axis =
            length > 1.0e-5f ? segment / length : glm::vec3(0.0f, -1.0f, 0.0f);
        const f32 halfHeight = glm::max(length * 0.5f - radius, 0.03f);
        shape = CapsuleShape(radius, halfHeight);
        const glm::vec3 centre = (from + to) * 0.5f;
        const glm::quat rotation = rotationBetween(glm::vec3(0.0f, 1.0f, 0.0f), axis);

        part.body.setMass(mass);
        part.body.setInertiaTensor(shape.inertia(mass));
        part.body.setPosition(centre);
        part.body.setOrientation(rotation);
        part.body.setVelocity((velocityFrom + velocityTo) * 0.5f);
        part.body.setAngularVelocity(glm::vec3(0.0f));
        part.body.calculateDerivedData();
        part.body.setAwake(true);

        assets.destroyMesh(part.mesh);
        part.mesh = assets.createCapsule(radius, halfHeight * 2.0f, 14, 10);
        if (part.renderer)
            part.renderer->setMesh(part.mesh);
        part.meshOffset = capsuleMeshOffset(shape);

        if (BodyEntry* entry = world.body(part.entryId))
            entry->enabled = true;
        part.object->setVisible(true);
    };

    auto configureTorso = [&](RagdollBody& part, BoxShape& shape, f32 mass,
                              const glm::vec3& from, const glm::vec3& to,
                              const glm::vec3& velocityFrom, const glm::vec3& velocityTo)
    {
        const glm::vec3 segment = to - from;
        const f32 length = glm::length(segment);
        const glm::vec3 axis =
            length > 1.0e-5f ? segment / length : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 halfExtents(0.18f, glm::max(length * 0.5f, 0.10f), 0.12f);
        shape = BoxShape(halfExtents);
        const glm::vec3 centre = (from + to) * 0.5f;
        const glm::quat rotation = rotationBetween(glm::vec3(0.0f, 1.0f, 0.0f), axis);

        part.body.setMass(mass);
        part.body.setInertiaTensor(shape.inertia(mass));
        part.body.setPosition(centre);
        part.body.setOrientation(rotation);
        part.body.setVelocity((velocityFrom + velocityTo) * 0.5f);
        part.body.setAngularVelocity(glm::vec3(0.0f));
        part.body.calculateDerivedData();
        part.body.setAwake(true);

        assets.destroyMesh(part.mesh);
        part.mesh = assets.createBox(halfExtents * 2.0f);
        if (part.renderer)
            part.renderer->setMesh(part.mesh);
        part.meshOffset = glm::vec3(0.0f);

        if (BodyEntry* entry = world.body(part.entryId))
            entry->enabled = true;
        part.object->setVisible(true);
    };

    auto configureHead = [&](RagdollBody& part, SphereShape& shape, f32 mass,
                             const glm::vec3& position, const glm::vec3& velocity)
    {
        part.body.setMass(mass);
        part.body.setInertiaTensor(shape.inertia(mass));
        part.body.setPosition(position);
        part.body.setOrientation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        part.body.setVelocity(velocity);
        part.body.setAngularVelocity(glm::vec3(0.0f));
        part.body.calculateDerivedData();
        part.body.setAwake(true);

        if (BodyEntry* entry = world.body(part.entryId))
            entry->enabled = true;
        part.object->setVisible(true);
    };

    std::deque<PointJoint> pointJoints;
    std::deque<HingeJoint> hingeJoints;

    glm::vec3 bonePosition[TrackBoneCount];
    glm::vec3 bonePrevPosition[TrackBoneCount];
    glm::vec3 boneVelocity[TrackBoneCount];
    for (u32 i = 0; i < TrackBoneCount; ++i)
    {
        bonePosition[i] = boneWorld(trackBoneIndex[i]);
        bonePrevPosition[i] = bonePosition[i];
        boneVelocity[i] = glm::vec3(0.0f);
    }
    bool trackingInitialized = false;

    DemoState state = DemoState::Animated;

    // Kills the animation on the spot and spins the ragdoll up in the exact
    // pose it was caught in, inheriting the animated velocities so the
    // handoff carries momentum instead of dropping the doll from rest.
    auto becomeRagdoll = [&]()
    {
        configureTorso(parts[PartTorso], shapes.torso, 20.0f, bonePosition[TrackHips],
                       bonePosition[TrackNeck], boneVelocity[TrackHips], boneVelocity[TrackNeck]);
        configureHead(parts[PartHead], shapes.head, 4.0f, bonePosition[TrackHead],
                     (boneVelocity[TrackNeck] + boneVelocity[TrackHead]) * 0.5f);

        configureLimb(parts[PartLeftArmUpper], shapes.leftArmUpper, 0.06f, 2.5f,
                     bonePosition[TrackLeftArm], bonePosition[TrackLeftForeArm],
                     boneVelocity[TrackLeftArm], boneVelocity[TrackLeftForeArm]);
        configureLimb(parts[PartLeftArmLower], shapes.leftArmLower, 0.05f, 1.5f,
                     bonePosition[TrackLeftForeArm], bonePosition[TrackLeftHand],
                     boneVelocity[TrackLeftForeArm], boneVelocity[TrackLeftHand]);
        configureLimb(parts[PartRightArmUpper], shapes.rightArmUpper, 0.06f, 2.5f,
                     bonePosition[TrackRightArm], bonePosition[TrackRightForeArm],
                     boneVelocity[TrackRightArm], boneVelocity[TrackRightForeArm]);
        configureLimb(parts[PartRightArmLower], shapes.rightArmLower, 0.05f, 1.5f,
                     bonePosition[TrackRightForeArm], bonePosition[TrackRightHand],
                     boneVelocity[TrackRightForeArm], boneVelocity[TrackRightHand]);

        configureLimb(parts[PartLeftLegUpper], shapes.leftLegUpper, 0.07f, 6.0f,
                     bonePosition[TrackLeftUpLeg], bonePosition[TrackLeftLeg],
                     boneVelocity[TrackLeftUpLeg], boneVelocity[TrackLeftLeg]);
        configureLimb(parts[PartLeftLegLower], shapes.leftLegLower, 0.06f, 3.0f,
                     bonePosition[TrackLeftLeg], bonePosition[TrackLeftFoot],
                     boneVelocity[TrackLeftLeg], boneVelocity[TrackLeftFoot]);
        configureLimb(parts[PartRightLegUpper], shapes.rightLegUpper, 0.07f, 6.0f,
                     bonePosition[TrackRightUpLeg], bonePosition[TrackRightLeg],
                     boneVelocity[TrackRightUpLeg], boneVelocity[TrackRightLeg]);
        configureLimb(parts[PartRightLegLower], shapes.rightLegLower, 0.06f, 3.0f,
                     bonePosition[TrackRightLeg], bonePosition[TrackRightFoot],
                     boneVelocity[TrackRightLeg], boneVelocity[TrackRightFoot]);

        pointJoints.clear();
        hingeJoints.clear();

        pointJoints.emplace_back(parts[PartTorso].body, parts[PartHead].body,
                                 bonePosition[TrackNeck]);
        world.addJoint(&pointJoints.back());
        pointJoints.emplace_back(parts[PartTorso].body, parts[PartLeftArmUpper].body,
                                 bonePosition[TrackLeftArm]);
        world.addJoint(&pointJoints.back());
        pointJoints.emplace_back(parts[PartTorso].body, parts[PartRightArmUpper].body,
                                 bonePosition[TrackRightArm]);
        world.addJoint(&pointJoints.back());
        pointJoints.emplace_back(parts[PartTorso].body, parts[PartLeftLegUpper].body,
                                 bonePosition[TrackLeftUpLeg]);
        world.addJoint(&pointJoints.back());
        pointJoints.emplace_back(parts[PartTorso].body, parts[PartRightLegUpper].body,
                                 bonePosition[TrackRightUpLeg]);
        world.addJoint(&pointJoints.back());

        const glm::vec3 lateral = parts[PartTorso].body.directionToWorld(glm::vec3(1.0f, 0.0f, 0.0f));

        const glm::vec3 leftUpperArmDir =
            glm::normalize(bonePosition[TrackLeftForeArm] - bonePosition[TrackLeftArm]);
        const glm::vec3 leftLowerArmDir =
            glm::normalize(bonePosition[TrackLeftHand] - bonePosition[TrackLeftForeArm]);
        hingeJoints.emplace_back(parts[PartLeftArmUpper].body, parts[PartLeftArmLower].body,
                                 bonePosition[TrackLeftForeArm],
                                 hingeAxisFromSegments(leftUpperArmDir, leftLowerArmDir, lateral));
        hingeJoints.back().setLimits(0.0f, 2.4f);
        world.addJoint(&hingeJoints.back());

        const glm::vec3 rightUpperArmDir =
            glm::normalize(bonePosition[TrackRightForeArm] - bonePosition[TrackRightArm]);
        const glm::vec3 rightLowerArmDir =
            glm::normalize(bonePosition[TrackRightHand] - bonePosition[TrackRightForeArm]);
        hingeJoints.emplace_back(
            parts[PartRightArmUpper].body, parts[PartRightArmLower].body,
            bonePosition[TrackRightForeArm],
            hingeAxisFromSegments(rightUpperArmDir, rightLowerArmDir, lateral));
        hingeJoints.back().setLimits(0.0f, 2.4f);
        world.addJoint(&hingeJoints.back());

        const glm::vec3 leftThighDir =
            glm::normalize(bonePosition[TrackLeftLeg] - bonePosition[TrackLeftUpLeg]);
        const glm::vec3 leftShinDir =
            glm::normalize(bonePosition[TrackLeftFoot] - bonePosition[TrackLeftLeg]);
        hingeJoints.emplace_back(parts[PartLeftLegUpper].body, parts[PartLeftLegLower].body,
                                 bonePosition[TrackLeftLeg],
                                 hingeAxisFromSegments(leftThighDir, leftShinDir, lateral));
        hingeJoints.back().setLimits(-2.4f, 0.0f);
        world.addJoint(&hingeJoints.back());

        const glm::vec3 rightThighDir =
            glm::normalize(bonePosition[TrackRightLeg] - bonePosition[TrackRightUpLeg]);
        const glm::vec3 rightShinDir =
            glm::normalize(bonePosition[TrackRightFoot] - bonePosition[TrackRightLeg]);
        hingeJoints.emplace_back(parts[PartRightLegUpper].body, parts[PartRightLegLower].body,
                                 bonePosition[TrackRightLeg],
                                 hingeAxisFromSegments(rightThighDir, rightShinDir, lateral));
        hingeJoints.back().setLimits(-2.4f, 0.0f);
        world.addJoint(&hingeJoints.back());

        for (u32 c = 0; c < kCols; ++c)
            capeTorsoLocalOffset[c] =
                parts[PartTorso].body.pointToLocal(cape.body.particle(c).position);

        doll->setVisible(false);
        for (BoneCollider& collider : colliders)
            if (BodyEntry* entry = collisionWorld.body(collider.id))
                entry->enabled = false;

        state = DemoState::Ragdoll;
    };

    // Freezes the ragdoll bodies, tears down their joints and hands control
    // back to the animator - the cape pins and the kinematic colliders both
    // fall back to following the skeleton next frame.
    auto becomeAnimated = [&]()
    {
        for (RagdollBody& part : parts)
        {
            if (BodyEntry* entry = world.body(part.entryId))
                entry->enabled = false;
            part.object->setVisible(false);
        }
        for (PointJoint& joint : pointJoints)
            world.removeJoint(&joint);
        for (HingeJoint& joint : hingeJoints)
            world.removeJoint(&joint);
        pointJoints.clear();
        hingeJoints.clear();

        doll->setVisible(true);
        trackingInitialized = false;

        state = DemoState::Animated;
    };

    scene.rebuildStaticIndex();

    bool paused = false;
    bool showSkeleton = false;
    f32 windStrength = 0.0f;
    f32 simulationTime = 0.0f;
    bool requestToggle = false;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        scene.update(deltaTime);

        if (state == DemoState::Animated)
        {
            for (u32 i = 0; i < TrackBoneCount; ++i)
            {
                bonePosition[i] = boneWorld(trackBoneIndex[i]);
                boneVelocity[i] = trackingInitialized
                                     ? (bonePosition[i] - bonePrevPosition[i]) /
                                           glm::max(deltaTime, 1.0e-6f)
                                     : glm::vec3(0.0f);
                bonePrevPosition[i] = bonePosition[i];
            }
            trackingInitialized = true;
        }

        if (Input::isKeyPressed(KEY_R) || requestToggle)
        {
            requestToggle = false;
            if (state == DemoState::Animated)
                becomeRagdoll();
            else
                becomeAnimated();
        }

        if (!paused)
        {
            if (state == DemoState::Animated)
            {
                const glm::vec3 axis = backAxis();
                const glm::vec3 left = boneWorld(leftShoulder);
                const glm::vec3 right = boneWorld(rightShoulder);
                const glm::vec3 neckPos = boneWorld(neck);
                for (u32 c = 0; c < kCols; ++c)
                {
                    const f32 u =
                        kCols > 1 ? static_cast<f32>(c) / static_cast<f32>(kCols - 1) : 0.0f;
                    const glm::vec3 top = u < 0.5f ? glm::mix(left, neckPos, u * 2.0f)
                                                   : glm::mix(neckPos, right, (u - 0.5f) * 2.0f);
                    cape.body.particle(c).position = top + axis * (setback * 0.35f);
                }

                for (BoneCollider& collider : colliders)
                {
                    const glm::vec3 from = boneWorld(collider.boneFrom);
                    const glm::vec3 to = boneWorld(collider.boneTo);
                    const glm::vec3 segment = to - from;
                    const f32 length = glm::length(segment);
                    const glm::vec3 boneAxis =
                        length > 1.0e-6f ? segment / length : glm::vec3(0.0f, 1.0f, 0.0f);
                    const glm::vec3 centreBone = (from + to) * 0.5f;
                    collider.shape = CapsuleShape(collider.radius, length * 0.5f);
                    const glm::quat rotation = rotationBetween(glm::vec3(0.0f, 1.0f, 0.0f), boneAxis);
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
                    if (BodyEntry* entry = collisionWorld.body(collider.id))
                        entry->enabled = bodyColliders;
                }
            }
            else
            {
                for (u32 c = 0; c < kCols; ++c)
                    cape.body.particle(c).position =
                        parts[PartTorso].body.pointToWorld(capeTorsoLocalOffset[c]);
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

            if (state == DemoState::Ragdoll)
                world.update(deltaTime);
        }

        for (RagdollBody& part : parts)
        {
            part.object->setPosition(part.body.position() +
                                     part.body.directionToWorld(part.meshOffset));
            part.object->setRotation(part.body.orientation());
        }

        doll->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);
        engine.render(scene);

        ImGui::Begin("Ragdoll Character");
        ImGui::TextUnformatted(state == DemoState::Animated ? "estado: animado"
                                                            : "estado: ragdoll");
        if (ImGui::Button(state == DemoState::Animated ? "vira ragdoll (R)" : "volta a animar (R)"))
            requestToggle = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A animacao morre e o corpo herda a pose e a\n"
                              "velocidade que tinha nesse instante.");
        ImGui::SameLine();
        if (state == DemoState::Ragdoll)
        {
            if (ImGui::Button("empurrao"))
            {
                const f32 x = (static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) - 0.5f) * 2.0f;
                const f32 z = (static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) - 0.5f) * 2.0f;
                const f32 y = static_cast<f32>(rand()) / static_cast<f32>(RAND_MAX) * 0.5f;
                parts[PartTorso].body.applyLinearImpulse(glm::vec3(x, y, z) * 6.0f);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Impulso aleatorio no torso do ragdoll.");
        }
        ImGui::Checkbox("paused (space)", &paused);
        ImGui::Checkbox("skeleton", &showSkeleton);
        ImGui::Separator();

        ImGui::TextUnformatted("Capa");
        ImGui::SliderFloat("wind", &windStrength, 0.0f, 3.0f, "%.2f");
        ImGui::SliderInt("substeps", &iterations, 1, 16);
        ImGui::Checkbox("body colliders", &bodyColliders);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Colisores capsulares cinematicos usados so\n"
                              "enquanto a personagem esta animada.");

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
        if (shapeDirty && state == DemoState::Animated)
            reshape();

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
    std::fprintf(stderr, "radion_demo_ragdoll_character needs RADION_ENABLE_FBX_LOADER=ON at "
                         "configure time (the build-fbx tree has it).\n");
    return 1;
}

#endif

#if RADION_ENABLE_FBX_LOADER
int main(int, char**)
{
    return runDemo();
}
#endif
