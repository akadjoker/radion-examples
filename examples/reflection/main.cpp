#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "EnvironmentProbe.h"
#include "FileSystem.h"
#include "Light.h"
#include "Lighting.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "PostProcess.h"
#include "Scene.h"

#include <imgui.h>

using namespace Radion;

namespace
{

// Painted boxes around the sphere. The reflection is the whole point of the
// demo, and a reflection of an empty world says nothing - these are what make
// "the world is in there" checkable, and their colours say WHERE: the same
// axis-to-colour key the probe's FaceColors mode uses, so a red patch on the
// sphere means +X either way.
struct Landmark
{
    glm::vec3 position;
    glm::vec3 color;
    const char* name;
};

const Landmark kLandmarks[] = {
    {{9.0f, 1.5f, 0.0f}, {1.0f, 0.1f, 0.1f}, "+X red"},
    {{-9.0f, 1.5f, 0.0f}, {0.1f, 1.0f, 1.0f}, "-X cyan"},
    {{0.0f, 1.5f, 9.0f}, {0.1f, 0.1f, 1.0f}, "+Z blue"},
    {{0.0f, 1.5f, -9.0f}, {1.0f, 1.0f, 0.1f}, "-Z yellow"},
};

// The primitive builders upload geometry only - AssetManager::createMesh()
// copies whatever materials the MeshData carried, and a primitive carries
// none. So the material lives on the MeshRenderer as an override, which is
// also what lets several objects share one mesh handle and still be different
// colours.
Material makeLit(const glm::vec3& color, f32 roughness, f32 metallic)
{
    Material material;
    material.flags |= MaterialLit;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.params.surface.y = metallic;
    material.paramsDirty = true;
    return material;
}

// A tail light. Emissive is the only part of a material that is not about how
// light arrives - it is light leaving - so nothing else here matters much.
Material makeEmissive(const glm::vec3& color, f32 strength)
{
    Material material;
    material.flags |= MaterialLit;
    // Nearly black base: a lens is not a painted surface, and leaving the base
    // colour bright would make it read as white plastic with a glow behind it.
    material.params.baseColor = glm::vec4(0.02f, 0.02f, 0.02f, 1.0f);
    material.params.emissive = glm::vec4(color, strength);
    material.params.surface.x = 0.25f;
    material.params.surface.y = 0.0f;
    material.paramsDirty = true;
    return material;
}

void drawProbePanel(EnvironmentProbe& probe, Material& metal, Material& lamp,
                    PostProcessStack& post, bool& useVolume, const glm::vec3& volumeExtents,
                    LightingDebugMode& debugMode)
{
    ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(390, 480), ImGuiCond_FirstUseEver);
    ImGui::Begin("Reflexo (environment probe)");

    ImGui::Text("Cubemap %ux%u, %u mips", probe.resolution(), probe.resolution(),
                probe.mipCount());

    ImGui::Separator();
    ImGui::Text("O que entra no cubemap");
    int content = static_cast<int>(probe.content);
    bool contentChanged = false;
    contentChanged |= ImGui::RadioButton("Cores das faces (teste de orientacao)", &content, 0);
    contentChanged |= ImGui::RadioButton("So ceu", &content, 1);
    contentChanged |= ImGui::RadioButton("Ceu + mundo", &content, 2);
    if (contentChanged)
    {
        probe.content = static_cast<EnvironmentProbe::Content>(content);
        probe.invalidate();
    }
    ImGui::TextWrapped("Nas cores das faces: +X vermelho, -X ciano, +Y verde, -Y magenta, "
                       "+Z azul, -Z amarelo. Se a esfera mostrar vermelho do lado errado, "
                       "as matrizes de captura estao trocadas.");

    ImGui::Separator();
    ImGui::Text("Quando volta a capturar");
    int refresh = static_cast<int>(probe.refresh);
    if (ImGui::RadioButton("Manual", &refresh, 0))
        probe.refresh = EnvironmentProbe::Refresh::Manual;
    ImGui::SameLine();
    if (ImGui::RadioButton("Uma vez", &refresh, 1))
        probe.refresh = EnvironmentProbe::Refresh::Automatic;
    ImGui::SameLine();
    if (ImGui::RadioButton("Temporizado", &refresh, 2))
        probe.refresh = EnvironmentProbe::Refresh::Timed;
    if (probe.refresh == EnvironmentProbe::Refresh::Timed)
        ImGui::SliderFloat("Intervalo (s)", &probe.interval, 0.05f, 2.0f, "%.2f");
    if (ImGui::Button("Capturar agora"))
        probe.invalidate();

    ImGui::Separator();
    ImGui::Text("Volume (correccao de parallax)");
    if (ImGui::Checkbox("Probe tem caixa", &useVolume))
        probe.extents = useVolume ? volumeExtents : glm::vec3(0.0f);
    ImGui::TextWrapped("Sem caixa, o reflexo e tratado como infinitamente longe e nao muda "
                       "quando andas - e o caminho global da referencia. Com caixa, o raio e "
                       "cortado nas paredes dela e o reflexo desliza como deve.");
    if (useVolume)
    {
        if (ImGui::SliderFloat3("Meias-extensoes", &probe.extents.x, 2.0f, 30.0f, "%.1f"))
            probe.invalidate();
    }

    ImGui::Separator();
    ImGui::Text("Material da esfera");
    bool materialChanged = false;
    materialChanged |= ImGui::SliderFloat("Rugosidade", &metal.params.surface.x, 0.02f, 1.0f, "%.3f");
    materialChanged |= ImGui::SliderFloat("Metalico", &metal.params.surface.y, 0.0f, 1.0f, "%.2f");
    materialChanged |= ImGui::ColorEdit3("Cor base", &metal.params.baseColor.x);
    if (materialChanged)
        metal.paramsDirty = true;
    ImGui::TextWrapped("Rugosidade escolhe o mip: 0 e espelho, 1 e o mip mais borrado. "
                       "Metalico a 1 tira o difuso - o que se ve passa a ser so o reflexo.");

    ImGui::Separator();
    ImGui::Text("Farol (emissive + bloom)");
    bool lampChanged = false;
    lampChanged |= ImGui::ColorEdit3("Cor do farol", &lamp.params.emissive.x);
    lampChanged |= ImGui::SliderFloat("Forca do farol", &lamp.params.emissive.w, 0.0f, 12.0f, "%.1f");
    if (lampChanged)
        lamp.paramsDirty = true;
    bool bloomOn = post.isEnabled(PostEffect::Bloom);
    if (ImGui::Checkbox("Bloom (o halo)", &bloomOn))
        post.setEnabled(PostEffect::Bloom, bloomOn);
    if (bloomOn)
    {
        ImGui::SliderFloat("Limite do bloom", &post.bloomThreshold, 0.2f, 4.0f, "%.2f");
        ImGui::SliderFloat("Forca do bloom", &post.bloomStrength, 0.0f, 1.5f, "%.2f");
    }
    ImGui::TextWrapped("O emissivo sozinho da cor chapada; o halo e o bloom, e o bloom so apanha "
                       "o que passa do limite. Forca abaixo do limite = sem halo. E note-se: o "
                       "farol NAO ilumina o chao - para isso seria preciso uma luz a mais.");

    ImGui::Separator();
    ImGui::Text("Debug");
    int mode = static_cast<int>(debugMode);
    bool modeChanged = false;
    modeChanged |= ImGui::RadioButton("Normal", &mode, static_cast<int>(LightingDebugMode::Lit));
    ImGui::SameLine();
    modeChanged |= ImGui::RadioButton("So o reflexo", &mode,
                                      static_cast<int>(LightingDebugMode::EnvironmentReflection));
    ImGui::SameLine();
    modeChanged |= ImGui::RadioButton("Rugosidade", &mode,
                                      static_cast<int>(LightingDebugMode::Roughness));
    if (modeChanged)
        debugMode = static_cast<LightingDebugMode>(mode);

    ImGui::End();
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Reflection";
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
    controller->setMoveSpeed(14.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 4.0f, 13.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 2.5f, 0.0f));
    camera->setPerspective(55.0f, 16.0f / 9.0f, 0.1f, 400.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);

    // The ground: something for the lower half of the cubemap to contain, so
    // the sphere does not reflect sky underneath itself.
    const MeshHandle groundMesh = assets.createPlane(120.0f, 120.0f, 1, 1, 24.0f);
    if (!groundMesh.valid())
        return 1;
    MeshRenderer* groundRenderer =
        scene.createGameObject("Ground")->addComponent<MeshRenderer>(groundMesh);
    groundRenderer->setMaterialOverride(0, makeLit(glm::vec3(0.22f, 0.23f, 0.25f), 0.75f, 0.0f));

    const MeshHandle boxMesh = assets.createBox(glm::vec3(3.0f, 3.0f, 3.0f));
    if (!boxMesh.valid())
        return 1;
    for (const Landmark& landmark : kLandmarks)
    {
        GameObject* object = scene.createGameObject(landmark.name);
        MeshRenderer* renderer = object->addComponent<MeshRenderer>(boxMesh);
        renderer->setMaterialOverride(0, makeLit(landmark.color, 0.6f, 0.0f));
        object->setPosition(landmark.position);
    }

    // The subject: a chrome ball. A car body is this material on a different
    // mesh - nothing about the reflection changes.
    const MeshHandle sphereMesh = assets.createSphere(2.5f, 48, 64);
    if (!sphereMesh.valid())
        return 1;
    GameObject* sphereObject = scene.createGameObject("Chrome");
    MeshRenderer* sphereRenderer = sphereObject->addComponent<MeshRenderer>(sphereMesh);
    // Nearly a mirror, fully metallic: a metal has no diffuse response, so
    // what is left to see IS the reflection. A car body is this same material
    // on a different mesh.
    sphereRenderer->setMaterialOverride(0, makeLit(glm::vec3(0.95f, 0.95f, 0.97f), 0.08f, 1.0f));
    sphereObject->setPosition(glm::vec3(0.0f, 2.5f, 0.0f));
    // The panel edits this copy in place; MeshRenderer hands back a mutable
    // pointer to its own overrides, so there is one material, not two.
    Material& metal = *const_cast<Material*>(sphereRenderer->materialOverrides());

    // The tail light: a small box against the sphere, so the chrome has
    // something bright of its own to reflect - which is also the cheapest way
    // to see that emissive lands in the cubemap like any other colour.
    const MeshHandle lampMesh = assets.createBox(glm::vec3(1.2f, 0.5f, 0.35f));
    if (!lampMesh.valid())
        return 1;
    GameObject* lampObject = scene.createGameObject("Tail light");
    MeshRenderer* lampRenderer = lampObject->addComponent<MeshRenderer>(lampMesh);
    lampRenderer->setMaterialOverride(0, makeEmissive(glm::vec3(1.0f, 0.05f, 0.02f), 5.0f));
    lampObject->setPosition(glm::vec3(0.0f, 1.6f, 3.1f));
    Material& lamp = *const_cast<Material*>(lampRenderer->materialOverrides());

    // On by default here, unlike the engine default: this demo is about the
    // glow, and without bloom the emissive is just flat red.
    engine.postProcess().setEnabled(PostEffect::Bloom, true);

    scene.update(0.0f);

    // The probe sits where the reflecting object is - that is what a probe is
    // for. Starting in FaceColors so the very first thing this demo answers is
    // whether the six faces landed the right way round.
    EnvironmentProbe& probe = engine.environmentProbe();
    probe.position = glm::vec3(0.0f, 2.5f, 0.0f);
    probe.content = EnvironmentProbe::Content::FaceColors;
    probe.refresh = EnvironmentProbe::Refresh::Automatic;
    probe.farPlane = 400.0f;

    const glm::vec3 volumeExtents(14.0f, 8.0f, 14.0f);
    bool useVolume = false;
    LightingDebugMode debugMode = LightingDebugMode::Lit;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        sunObject->lookAt(-engine.sky().sunDirection);

        scene.update(deltaTime);
        engine.render(scene);

        drawProbePanel(probe, metal, lamp, engine.postProcess(), useVolume, volumeExtents,
                       debugMode);
        engine.lighting()->debugMode = debugMode;

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
