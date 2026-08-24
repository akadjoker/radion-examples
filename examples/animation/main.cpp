#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Log.h"
#include "MaterialManager.h"
#include "OgreMeshImporter.h"
#include "Skeleton.h"

 

#if RADION_ENABLE_FBX_LOADER
#include "FbxImporter.h"
#endif
#include "RibbonTrail.h"
#include "Scene.h"

#include <cstdio>
#include <filesystem>
#include <imgui.h>

using namespace Radion;

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Animation";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/sinbad");
    files.addSearchPath(assetDirectory + "/models/castle_guard");
    files.addSearchPath(assetDirectory + "/models/andromeda");
    files.addSearchPath(assetDirectory + "/models/andromeda/textures");
    files.addSearchPath(assetDirectory + "/models/zombie");
    files.addSearchPath(OGRE_SINBAD_DIR);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    MeshData meshData;
    Skeleton modelSkeleton;
    std::vector<AnimationClip> modelAnimations;
    bool usingFbx = false;
#if RADION_ENABLE_FBX_LOADER
    {
        // Use the castle guard model as the shared mesh/skeleton and load its
        // animations from the separate FBX files in the same asset folder.
        // Andromeda supplies the mesh/skeleton; the Mixamo-exported Idle clip
        // uses the same armature and bind pose.
        const char* fbxFile = "Andromeda.fbx";
        ByteArray fbxBytes = files.readBinary(fbxFile);
        FbxImporter fbxImporter;
        const bool fbxMeshOk =
            !fbxBytes.empty() && fbxImporter.import(fbxFile, fbxBytes, files, meshData);
        const bool fbxSkeletonOk = fbxMeshOk && loadFbxSkeleton(fbxFile, files, modelSkeleton);
        const char* animationFiles[] = {"Sad.fbx"};
        bool fbxAnimOk = fbxSkeletonOk;
        for (const char* animationFile : animationFiles)
        {
            AnimationClip clip;
            if (!fbxAnimOk || !loadFbxAnimation(animationFile, files, modelSkeleton, clip, false))
            {
                fbxAnimOk = false;
                break;
            }
            modelAnimations.push_back(std::move(clip));
        }
        if (fbxAnimOk && !modelAnimations.empty())
            usingFbx = true;
        else
            std::fprintf(stderr, "Animation demo: FBX load failed (mesh=%d skeleton=%d anim=%d)\n",
                         fbxMeshOk, fbxSkeletonOk, fbxAnimOk);
    }
#endif
    if (!usingFbx)
    {
        ByteArray ogreMeshBytes = files.readBinary("Sinbad.mesh");
        if (ogreMeshBytes.empty())
            return 1;
        OgreModelData ogreModel;
        if (!loadOgreModel("Sinbad.mesh", ogreMeshBytes, files, ogreModel) ||
            !ogreModel.hasSkeleton || ogreModel.animations.empty())
            return 1;
        meshData = std::move(ogreModel.mesh);
        modelSkeleton = std::move(ogreModel.skeleton);
        modelAnimations = std::move(ogreModel.animations);
    }
    if (usingFbx)
    {
        // The FBX's own texture paths point at wherever Mixamo's export
        // machine had them (/home/app/mixamo-mini/tmp/..., in Andromeda's
        // case) - meaningless here, but the files themselves do ship
        // locally (assets/models/andromeda/textures/), under their own
        // plain name. Keeping just the basename and letting FileSystem's
        // search paths (above) resolve it finds them; dropping the paths
        // outright avoided a bad path at the cost of every FBX character
        // rendering flat white.
        for (std::string& file : meshData.materialTextureFiles)
            if (!file.empty())
                file = std::filesystem::path(file).filename().string();
        for (std::string& file : meshData.materialNormalFiles)
            if (!file.empty())
                file = std::filesystem::path(file).filename().string();
    }
    else
        MaterialManager::getSingleton().load("sinbad.material", meshData.materials);
    // Sinbad's own mesh carries no tangent (Ogre's old export pipeline never
    // wrote one) - both its skins have a normal map, so a real tangent
    // frame from the uvs it does have is worth the recompute, over the flat
    // (1,0,0,1) createMesh() would otherwise default every vertex to.
    Assets().recalculateTangents(meshData);
    Assets().computeBounds(meshData);
    Assets().computeSubMeshBounds(meshData);
    const MeshHandle mesh = Assets().createMesh(meshData);
    if (!mesh.valid())
        return 1;

    MeshData swordData;
    if (!Assets().importMesh("sword.rmesh", swordData))
        return 1;
    MaterialManager::getSingleton().load("sword.material", swordData.materials);
    Assets().recalculateTangents(swordData);
    Assets().computeBounds(swordData);
    Assets().computeSubMeshBounds(swordData);
    const MeshHandle swordMesh = Assets().createMesh(swordData);
    if (!swordMesh.valid())
        return 1;

    const AnimationSetHandle animationSet = Animations().create(modelSkeleton, modelAnimations);
    if (!animationSet.valid())
        return 1;

    Scene scene;
    bool showSkeleton = false;
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(100.0f);
    cameraObject->setPosition(glm::vec3(0.0f, 5.5f, 18.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 4.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    scene.setActiveCamera(camera);

    const char* animations[4] = {"IdleBase", "RunBase", "Dance", "SliceHorizontal"};
    if (usingFbx)
    {
        animations[0] = modelAnimations[0].name().c_str();
        animations[1] = modelAnimations.size() > 1 ? modelAnimations[1].name().c_str()
                                                    : animations[0];
        animations[2] = animations[0];
        animations[3] = animations[1];
    }
    GameObject* players[4];
    Animator* animators[4];
    for (u32 i = 0; i < 4; ++i)
    {
        players[i] = scene.createGameObject(animations[i]);
        players[i]->addComponent<MeshRenderer>(mesh);
        animators[i] = players[i]->addComponent<Animator>();
        if (usingFbx)
            players[i]->setScale(glm::vec3(0.01f)); // FBX files are commonly centimetres.
        players[i]->setPosition(glm::vec3((static_cast<f32>(i) - 1.5f) * 4.0f, 0.0f, 0.0f));
        animators[i]->bind(animationSet);
        animators[i]->play(animations[i], PlayMode::Loop, 0.0f);
    }
    scene.update(0.0f);

    if (usingFbx)
    {
        // Diagnostic: compare global positions against Blender.
        const char* watchNames[] = {"Hips",  "Spine",      "LeftArm",    "LeftForeArm",
                                    "RightArm", "RightForeArm", "LeftLeg", "LeftKnee",
                                    "LeftAnkle", "RightLeg",    "RightKnee", "RightAnkle"};
        const Skeleton* skel = animators[0]->skeleton();
        if (skel)
        {
            std::fprintf(stderr, "[FBX] skeleton bones (%u):\n", skel->boneCount());
            for (u32 b = 0; b < skel->boneCount(); ++b)
                std::fprintf(stderr, "  [%u] parent=%d name=%s\n", b, skel->bone(b).parent,
                             skel->bone(b).name.c_str());
        }
        for (f32 t : {0.0f, 0.33f, 0.66f, 1.0f, 1.33f, 1.66f, 2.0f})
        {
            animators[0]->update(t);
            const std::vector<glm::mat4>& g = animators[0]->globalPose();
            std::fprintf(stderr, "[FBX] t=%.3f global positions:\n", static_cast<double>(t));
            for (const char* name : watchNames)
            {
                const s32 idx = skel ? skel->findBone(name) : -1;
                if (idx >= 0 && idx < static_cast<s32>(g.size()))
                    std::fprintf(stderr, "  %s: (%.2f %.2f %.2f)\n", name,
                                 static_cast<double>(g[idx][3][0]),
                                 static_cast<double>(g[idx][3][1]),
                                 static_cast<double>(g[idx][3][2]));
            }
        }

        while (engine.update())
        {
            const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
            for (GameObject* player : players)
                player->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);
            scene.update(deltaTime);
            engine.render(scene);

            ImGui::Begin("Animation");
            ImGui::Text("FBX: %s", modelAnimations.empty() ? "?" : modelAnimations[0].name().c_str());
            ImGui::Checkbox("skeleton", &showSkeleton);
            ImGui::End();

            engine.flip();
        }
        engine.shutdown();
        return 0;
    }

    GameObject* hand = scene.createGameObject("Sword hand", players[3]);
    BoneAttachment* handAttachment = hand->addComponent<BoneAttachment>();
    if (!handAttachment->bind(animators[3], "Handle.R"))
        return 1;
    GameObject* sword = scene.createGameObject("Sword", hand);
    sword->addComponent<MeshRenderer>(swordMesh);
    GameObject* trailBase = scene.createGameObject("Trail base", hand);
    GameObject* trailTip = scene.createGameObject("Trail tip", hand);
    trailBase->setPosition(glm::vec3(0.0f, 0.0f, 1.15f));
    trailTip->setPosition(glm::vec3(0.0f, 0.0f, 5.3f));
    RibbonTrail* trail = sword->addComponent<RibbonTrail>();
    trail->setBlade(trailBase, trailTip);
    //trail->setTexture(
    //    Assets().loadTexture("blade_trail.png", Material::colorSpaceFor(SlotAlbedo), false));
    trail->setLifetime(0.48f);
    trail->setMinDistance(0.4f);
    trail->setSmoothness(4);
    trail->setColor(Color(255, 210, 48), Color(0, 180, 255, 0));
    trail->setAdditive(true);
    trail->setDepthTest(false);
    trail->setEmitting(true);
    scene.update(0.0f);

    f32 attackSpeed = 0.35f;
    animators[3]->layer(0).setSpeed(attackSpeed);
    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        for (GameObject* player : players)
            player->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);
        scene.update(deltaTime);
        engine.render(scene);

        ImGui::Begin("Animation");
        ImGui::Text("one mesh, one skeleton, four animators");
        ImGui::Checkbox("skeleton", &showSkeleton);
        if (ImGui::SliderFloat("attack speed", &attackSpeed, 0.05f, 1.0f, "%.2fx"))
            animators[3]->layer(0).setSpeed(attackSpeed);
        for (u32 i = 0; i < 4; ++i)
            ImGui::Text("%s  %.2f", animations[i],
                        static_cast<double>(animators[i]->layer(0).normalizedTime()));
        ImGui::End();
        engine.flip();
    }

    engine.shutdown();
    return 0;
}
