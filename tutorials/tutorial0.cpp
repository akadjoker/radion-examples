// ============================================================================
// tutorial0.cpp — "Hello Engine"
//
// O mínimo para abrir uma janela com o Radion:
//   1. iniciar o Engine
//   2. caminhos de procura de assets (FileSystem)
//   3. uma Scene com uma câmara que voa (FreeFly)
//   4. uma luz direcional (o "sol")
//   5. primitivas procedurais (chão, cubo, esfera)
//   6. o loop principal com um pequeno painel ImGui
//
// Cada passo está comentado. Não faz parte do build — ver tutorials/README.md.
// ============================================================================

#include "PCH.h"

#include "AssetManager.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "Material.h"
#include "MeshRenderer.h"
#include "Scene.h"

#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>

// Nos demos, o CMake define RADION_ASSET_DIR. Fora do build (esta pasta) não
// está definido, por isso usamos o caminho real dos assets como fallback.
#ifndef RADION_ASSET_DIR
#define RADION_ASSET_DIR "/media/projectos/projects/cpp/Radion/assets"
#endif

    using namespace Radion;

// Um Material é só um conjunto de parâmetros. Quando a mesh não traz material
// próprio (as primitivas procedurais não trazem), o renderer usa o "override"
// do slot 0. `paramsDirty = true` avisa o engine para re-subir os uniforms.
Material makeLit(const glm::vec3& color, f32 roughness)
{
    Material material;
    material.flags |= MaterialLit | MaterialCastShadow | MaterialReceiveShadow;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.params.surface.x = roughness;
    material.paramsDirty = true;
    return material;
}

int main(int, char**)
{
    // --- 1) Engine: dono da janela, do contexto de render e do loop. --------
    Engine engine;
    EngineConfig config;
    config.title = "Tutorial 0 - Hello Engine";
    if (!engine.initialize(config))
        return 1;

    // --- 2) FileSystem: onde procurar texturas, shaders, meshes... ----------
    // A ordem dos caminhos importa: o primeiro a ter o ficheiro ganha.
    FileSystem& files = FileSystem::getSingleton();
    const std::string assetDirectory = RADION_ASSET_DIR;
    files.addSearchPath(assetDirectory);
    files.addSearchPath(assetDirectory + "/shaders");
    files.addSearchPath(assetDirectory + "/textures");

    // --- 3) Scene + AssetManager ---------------------------------------------
    // A cena é onde vivem os GameObjects; o AssetManager cria/guarda meshes.
    AssetManager& assets = Assets();
    Scene scene;

    // --- 4) Câmara ------------------------------------------------------------
    // Um GameObject com os componentes Camera + FreeFly.
    // FreeFly = WASD para mover, arrastar com o botão direito para olhar.
    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(10.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 8.0f, 20.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, 500.0f);
    scene.setActiveCamera(camera);

    // --- 5) Luz direcional -----------------------------------------------------
    // A direção do sol vem do céu (engine.sky()), não da rotação do objeto;
    // por isso o objeto segue a direção do sol no loop, mais abaixo.
    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;

    // --- 6) Geometria: primitivas procedurais ----------------------------------
    const MeshHandle groundMesh = assets.createPlane(100.0f, 100.0f, 16, 16, 8.0f);
    const MeshHandle boxMesh = assets.createBox(glm::vec3(2.0f));
    const MeshHandle sphereMesh = assets.createSphere(1.0f);
    if (!groundMesh.valid() || !boxMesh.valid() || !sphereMesh.valid())
        return 1;

    // --- 7) GameObjects ----------------------------------------------------------
    // Um GameObject = posição/rotação/escala + componentes (MeshRenderer, luzes,
    // animadores, scripts...). O chão é estático -> entra no índice estático.
    GameObject* ground = scene.createGameObject("Ground");
    ground->addComponent<MeshRenderer>(groundMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.62f, 0.63f, 0.66f), 0.9f));
    ground->setStatic(true);

    GameObject* cube = scene.createGameObject("Cube");
    cube->addComponent<MeshRenderer>(boxMesh)->setMaterialOverride(
        0, makeLit(glm::vec3(0.85f, 0.42f, 0.24f), 0.55f));
    cube->setPosition(glm::vec3(0.0f, 1.0f, 0.0f));

    GameObject* sphere = scene.createGameObject("Sphere");
    sphere->addComponent<MeshRenderer>(sphereMesh)
        ->setMaterialOverride(0, makeLit(glm::vec3(0.30f, 0.58f, 0.85f), 0.25f));
    sphere->setPosition(glm::vec3(4.0f, 1.0f, 0.0f));

    // --- 8) Índice estático ------------------------------------------------------
    // Constrói-se uma vez, depois de os objetos estáticos existirem e antes do
    // primeiro render (acelera o culling/colisão contra a geometria parada).
    scene.rebuildStaticIndex();

    // --- 9) Loop principal -------------------------------------------------------
    // engine.update() devolve false quando a janela fecha.
    f32 spin = 0.0f;
    while (engine.update())
    {
        // deltaTime é clampado para não explodir depois de um stall do UI.
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);

        // Animar: o cubo roda, a esfera orbita à volta da origem.
        spin += deltaTime;
        cube->setRotation(glm::angleAxis(spin, glm::vec3(0.0f, 1.0f, 0.0f)));
        sphere->setPosition(glm::vec3(std::cos(spin) * 4.0f, 1.0f, std::sin(spin) * 4.0f));

        // Atualizar a cena (componentes com Update, animações, etc.), o céu e
        // alinhar o objeto do sol com a direção que o céu calculou.
        scene.update(deltaTime);
        engine.sky().updateSun();
        sunObject->lookAt(sunObject->globalPosition() - engine.sky().sunDirection);

        // Render. Os debug draws têm de ser emitidos ANTES (o update limpa-os).
        engine.render(scene);

        // ImGui: UI imediato do engine. O ImGui é incluído pelo PCH.
        ImGui::Begin("Tutorial 0");
        ImGui::Text("WASD para mover, arrastar com o botao direito para olhar.");
        ImGui::Text("deltaTime = %.4f s (%.0f fps)", deltaTime, 1.0f / glm::max(deltaTime, 1e-6f));
        ImGui::SliderFloat("spin", &spin, 0.0f, 20.0f);
        ImGui::End();

        engine.flip(); // apresenta o frame que acabámos de renderizar
    }

    engine.shutdown();
    return 0;
}
