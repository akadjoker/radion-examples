#include "PCH.h"

#include "Animation.h"
#include "AssetManager.h"
#include "CameraControllers.h"
#include "DebugDraw3D.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Light.h"
#include "MaterialManager.h"
#include "Scene.h"

#include <imgui.h>

using namespace Radion;

namespace
{

// The bone list, with the chain the solver is about to walk highlighted so it
// is obvious which bones a given length actually covers - picking a tip and
// guessing how deep the chain reaches is the easiest thing to get wrong here.
void drawBonePanel(const Skeleton& skeleton, const Animator& animator, IKChain& chain)
{
    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(330, 620), ImGuiCond_FirstUseEver);
    ImGui::Begin("Ossos");

    ImGui::Text("%u ossos", skeleton.boneCount());
    ImGui::TextDisabled("clica num osso para o tornar a ponta da cadeia");
    ImGui::Separator();

    // Which bones the current chain covers: the tip, then `length` parents up.
    bool inChain[256] = {};
    {
        s32 walk = chain.tipBone;
        for (u32 i = 0; i <= chain.length && walk >= 0; ++i)
        {
            if (static_cast<u32>(walk) < 256)
                inChain[walk] = true;
            walk = skeleton.bone(static_cast<u32>(walk)).parent;
        }
    }

    ImGui::BeginChild("bonelist", ImVec2(0, 0), true);
    for (u32 i = 0; i < skeleton.boneCount(); ++i)
    {
        const Bone& bone = skeleton.bone(i);
        const bool isTip = chain.tipBone == static_cast<s32>(i);

        // Indented by depth, so the hierarchy reads as a tree without
        // building one - the parent index is enough.
        u32 depth = 0;
        for (s32 walk = bone.parent; walk >= 0; walk = skeleton.bone(static_cast<u32>(walk)).parent)
            ++depth;
        ImGui::Indent(static_cast<f32>(depth) * 10.0f);

        if (isTip)
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.2f, 1.0f));
        else if (i < 256 && inChain[i])
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
        else
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));

        if (ImGui::Selectable(bone.name.c_str(), isTip))
        {
            chain.tipBone = static_cast<s32>(i);
            // Snap the target onto the new tip so the chain starts at rest
            // instead of yanking across the model.
            glm::vec3 position;
            if (animator.boneGlobalPosition(chain.tipBone, position))
                chain.target = position;
        }
        ImGui::PopStyleColor();
        ImGui::Unindent(static_cast<f32>(depth) * 10.0f);
    }
    ImGui::EndChild();
    ImGui::End();
}

void drawSolverPanel(const Skeleton& skeleton, const Animator& animator, IKChain& chain,
                     bool& showSkeleton, bool& constrainKnee)
{
    ImGui::SetNextWindowPos(ImVec2(346, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(360, 330), ImGuiCond_FirstUseEver);
    ImGui::Begin("IK (CCD)");

    ImGui::Checkbox("Esqueleto", &showSkeleton);
    ImGui::SameLine();
    ImGui::Checkbox("Activo", &chain.enabled);

    ImGui::Separator();
    if (chain.tipBone >= 0 && static_cast<u32>(chain.tipBone) < skeleton.boneCount())
        ImGui::Text("Ponta: %s", skeleton.bone(static_cast<u32>(chain.tipBone)).name.c_str());
    else
        ImGui::TextDisabled("Nenhuma ponta escolhida");

    ImGui::Text("Alvo (mundo)");
    ImGui::SliderFloat("X", &chain.target.x, -12.0f, 12.0f, "%.2f");
    ImGui::SliderFloat("Y", &chain.target.y, -2.0f, 14.0f, "%.2f");
    ImGui::SliderFloat("Z", &chain.target.z, -12.0f, 12.0f, "%.2f");

    ImGui::Separator();
    int length = static_cast<int>(chain.length);
    if (ImGui::SliderInt("Elos da cadeia", &length, 1, 8))
        chain.length = static_cast<u32>(length);
    int iterations = static_cast<int>(chain.iterations);
    if (ImGui::SliderInt("Iteracoes", &iterations, 1, 32))
        chain.iterations = static_cast<u32>(iterations);

    ImGui::Separator();
    // The reference's own limits, applied to the two links a leg would use.
    // Off by default: on an arbitrary bone the hinge axes have no reason to
    // line up with anything, and the plain shortest rotation is what shows
    // the solver converging.
    if (ImGui::Checkbox("Limites de perna (joelho + coxa)", &constrainKnee))
    {
        if (constrainKnee)
        {
            chain.constraints[0] = IKConstraint::knee();
            chain.constraints[1] = IKConstraint::thigh();
        }
        else
        {
            chain.constraints[0] = IKConstraint();
            chain.constraints[1] = IKConstraint();
        }
    }
    ImGui::TextWrapped("Com limites, o primeiro elo passa a dobrar num eixo so - "
                       "so faz sentido anatomico numa perna.");

    ImGui::Separator();
    // The reference's own foot placement (ANIMACAO_WICKED.md 8.4): tip on the
    // foot, chain_length 2 so it walks calf then thigh, iteration_count 10.
    // Those are its numbers, not a guess - and it is the only configuration
    // where the knee/thigh limits line up with real joints.
    if (ImGui::Button("Perna direita (pe, 2 elos, 10 it.)"))
    {
        const s32 foot = skeleton.findBone("Foot.R");
        if (foot >= 0)
        {
            chain.tipBone = foot;
            chain.length = 2;
            chain.iterations = 10;
            chain.constraints[0] = IKConstraint::knee();
            chain.constraints[1] = IKConstraint::thigh();
            constrainKnee = true;
            glm::vec3 position;
            if (animator.boneGlobalPosition(foot, position))
                chain.target = position;
        }
    }

    ImGui::End();
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion IK";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/models/sinbad");
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    MeshData meshData;
    if (!Assets().importMesh("sinbad.rmesh", meshData))
        return 1;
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

    Skeleton skeleton;
    if (!RadionSkeletonIO::loadSkeleton("sinbad.rskel", skeleton))
        return 1;

    // One clip, playing: IK is a correction applied on top of a sampled pose,
    // so running it against a moving pose is the case that matters - against
    // a still bind pose a broken solver can look right.
    std::vector<AnimationClip> clips;
    AnimationClip idle;
    if (!RadionSkeletonIO::loadAnimation("sinbad_IdleBase.ranim", skeleton, idle))
        return 1;
    clips.push_back(std::move(idle));
    const AnimationSetHandle animationSet = Animations().create(skeleton, clips);
    if (!animationSet.valid())
        return 1;

    Scene scene;
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(20.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 6.0f, 14.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 4.0f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, 200.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);

    GameObject* player = scene.createGameObject("Sinbad");
    player->addComponent<MeshRenderer>(mesh);
    Animator* animator = player->addComponent<Animator>();
    animator->bind(animationSet);
    animator->play("IdleBase", PlayMode::Loop, 0.0f);
    scene.update(0.0f);

    // Start on the right hand if the skeleton has one - it is the bone whose
    // chain is easiest to read on screen.
    IKChain chain;
    chain.tipBone = skeleton.findBone("Hand.R");
    if (chain.tipBone < 0)
        chain.tipBone = static_cast<s32>(skeleton.boneCount()) - 1;
    chain.length = 2;
    chain.iterations = 10;
    glm::vec3 startPosition(0.0f);
    if (animator->boneGlobalPosition(chain.tipBone, startPosition))
        chain.target = startPosition;
    const u32 chainIndex = animator->addIKChain(chain);

    bool showSkeleton = true;
    bool constrainKnee = false;
    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        sunObject->lookAt(-engine.sky().sunDirection);
        player->setDebugFlags(showSkeleton ? DebugSkeleton : DebugNone);

        IKChain* live = animator->ikChain(chainIndex);
        if (!live)
            break;

        scene.update(deltaTime);
        engine.render(scene);

        // What makes this verifiable rather than a guess: the target as a
        // cross, and a line from where the tip ACTUALLY ended up to where it
        // was asked to go. A working solver shrinks that line to nothing.
        const glm::vec3& target = live->target;
        const f32 arm = 0.35f;
        DebugDraw().line(target - glm::vec3(arm, 0, 0), target + glm::vec3(arm, 0, 0),
                         Color::Yellow, true);
        DebugDraw().line(target - glm::vec3(0, arm, 0), target + glm::vec3(0, arm, 0),
                         Color::Yellow, true);
        DebugDraw().line(target - glm::vec3(0, 0, arm), target + glm::vec3(0, 0, arm),
                         Color::Yellow, true);

        glm::vec3 tipModel(0.0f);
        f32 error = -1.0f;
        if (animator->boneGlobalPosition(live->tipBone, tipModel))
        {
            const glm::vec3 tipWorld =
                glm::vec3(player->globalTransform() * glm::vec4(tipModel, 1.0f));
            DebugDraw().line(tipWorld, target, Color::Red, true);
            error = glm::distance(tipWorld, target);
        }

        drawBonePanel(skeleton, *animator, *live);
        drawSolverPanel(skeleton, *animator, *live, showSkeleton, constrainKnee);

        ImGui::Begin("IK (CCD)");
        ImGui::Separator();
        if (error >= 0.0f)
            ImGui::Text("Erro da ponta ao alvo: %.4f", static_cast<double>(error));
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
