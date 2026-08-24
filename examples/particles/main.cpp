#include "PCH.h"

#include "AssetManager.h"
#include "Beam.h"
#include "CameraControllers.h"
#include "Engine.h"
#include "FileSystem.h"
#include "Input.h"
#include "Light.h"
#include "MaterialManager.h"
#include "MeshRenderer.h"
#include "ParticleEmitter.h"
#include "ParticleEffect.h"
#include "ParticleEffectPool.h"
#include "ParticlePass.h"
#include "Scene.h"

#include <imgui.h>

using namespace Radion;

namespace
{

u32 gSeed = 0x9E3779B9u;
f32 frand()
{
    gSeed ^= gSeed << 13;
    gSeed ^= gSeed >> 17;
    gSeed ^= gSeed << 5;
    return (gSeed & 0xFFFFFFu) / 16777216.0f;
}

// A small visible cube so a beam's source/target are something you can
// actually see in the scene, instead of trusting an invisible camera
// position.
GameObject* addMarker(Scene& scene, const char* name, const glm::vec3& position,
                      const glm::vec3& color)
{
    AssetManager& assets = Assets();
    GameObject* object = scene.createGameObject(name);
    object->setGlobalPosition(position);
    MeshHandle mesh = assets.createBox(glm::vec3(0.3f));
    MeshRenderer* renderer = object->addComponent<MeshRenderer>(mesh);

    Material material;
    material.params.baseColor = glm::vec4(color, 1.0f);
    material.flags |= MaterialCastShadow | MaterialReceiveShadow | MaterialLit;

    MaterialManager& materials = MaterialManager::getSingleton();
    materials.resolvePipeline(material, assets.getMesh(mesh)->colorLayout);
    materials.sync(material);

    static std::vector<Material> sMarkerMaterials;
    sMarkerMaterials.push_back(material);
    renderer->setMaterialOverride(0, material);
    return object;
}

GameObject* addGround(Scene& scene)
{
    AssetManager& assets = Assets();
    GameObject* ground = scene.createGameObject("Ground");
    MeshHandle mesh = assets.createPlane(60.0f, 60.0f, 1, 1);
    MeshRenderer* renderer = ground->addComponent<MeshRenderer>(mesh);

    Material material;
    material.params.baseColor = glm::vec4(0.25f, 0.27f, 0.30f, 1.0f);
    material.params.surface = glm::vec4(0.9f, 0.0f, 0.0f, 0.0f);
    material.flags |= MaterialCastShadow | MaterialReceiveShadow | MaterialLit;

    MaterialManager& materials = MaterialManager::getSingleton();
    materials.resolvePipeline(material, Assets().getMesh(mesh)->colorLayout);
    materials.sync(material);

    static std::vector<Material> sMaterials;
    sMaterials.push_back(material);
    renderer->setMaterialOverride(0, material);
    return ground;
}

void addSun(Scene& scene)
{
    GameObject* sun = scene.createGameObject("Sun");
    DirectionalLight* light = sun->addComponent<DirectionalLight>();
    sun->lookAt(glm::vec3(0.0f, -1.0f, -0.3f));
    light->setColor(glm::vec3(1.0f, 0.95f, 0.85f));
    light->setIntensity(1.2f);
}

// CPU-driven (ParticleEmitter, not the GPU pool) specifically so it can have
// zero gravity of its own - the GPU pool's gravity is ParticleSystem's, one
// setting shared by every effect using it (bullet impacts, explosions...),
// and a rising plume that shares that gravity eventually loses to it and
// starts falling once its own upward speed decays.
GameObject* addSmoke(Scene& scene, const glm::vec3& position, TextureHandle texture)
{
    GameObject* object = scene.createGameObject("Smoke");
    object->setGlobalPosition(position);
    ParticleEmitter* emitter = object->addComponent<ParticleEmitter>();
    ParticleEmitter::presetSmoke(*emitter);
    emitter->setTexture(texture);
    emitter->play();
    return object;
}

// Same reasoning as addSmoke() above: its own gravity, zero here, instead of
// the GPU pool's shared one.
GameObject* addDust(Scene& scene, const glm::vec3& position, f32 radius, TextureHandle texture)
{
    GameObject* object = scene.createGameObject("Dust");
    object->setGlobalPosition(position);
    ParticleEmitter* emitter = object->addComponent<ParticleEmitter>();
    ParticleEmitter::presetDust(*emitter);
    emitter->setShapeSphere(radius);
    emitter->setTexture(texture);
    emitter->play();
    return object;
}

// CPU-simulated, one component reused for every impact: play() re-triggers
// its OneShot burst, each call spawning a fresh batch on top of whatever
// debris from the previous hit is still flying. See ParticleEmitter.h's
// comment on why this exists alongside the GPU pool above - per-particle
// rotation, shapes/affectors and an atlas frame chosen at spawn, none of
// which the compute-shader pool gives.
GameObject* addBulletImpact(Scene& scene, TextureHandle texture)
{
    GameObject* object = scene.createGameObject("BulletImpactCPU");
    ParticleEmitter* emitter = object->addComponent<ParticleEmitter>();
    ParticleEmitter::presetBulletImpact(*emitter);
    emitter->setTexture(texture);
    return object;
}

// Same idea as addBulletImpact(), but presetDebris() spawns from a Sphere
// (not the bullet impact's Point) and carries a TurbulenceAffector - the
// part of the port that has had no exercise yet, since neither preset added
// one on its own.
GameObject* addDebris(Scene& scene, TextureHandle texture)
{
    GameObject* object = scene.createGameObject("DebrisCPU");
    ParticleEmitter* emitter = object->addComponent<ParticleEmitter>();
    ParticleEmitter::presetDebris(*emitter);
    emitter->addAffector(new TurbulenceAffector(1.5f, 2.0f));
    emitter->setTexture(texture);
    return object;
}

// A firework's rising phase: a GameObject climbing from launch to apex over
// `duration` seconds, trailing sparks the whole way, until the caller bursts
// it and disposes the rocket. The burst itself is just ParticleEffectPool's
// existing presetFirework(), unchanged - this only adds the climb before it.
struct FireworkRocket
{
    GameObject* object = nullptr;
    glm::vec3 origin = glm::vec3(0.0f);
    glm::vec3 apex = glm::vec3(0.0f);
    f32 elapsed = 0.0f;
    f32 duration = 1.0f;
};

FireworkRocket launchFireworkRocket(Scene& scene, const glm::vec3& origin, TextureHandle texture)
{
    FireworkRocket rocket;
    rocket.origin = origin;
    rocket.apex = origin + glm::vec3((frand() - 0.5f) * 3.0f, 7.0f + frand() * 3.0f,
                                     (frand() - 0.5f) * 3.0f);
    rocket.duration = 1.0f + frand() * 0.4f;

    rocket.object = scene.createGameObject("FireworkRocket");
    rocket.object->setGlobalPosition(origin);

    // Engine exhaust, not a spark trail: short lifetime and slow speed keep
    // every particle close to the rocket instead of stringing out along a
    // long thin line, a wide size that barely shrinks keeps consecutive
    // spawns overlapping instead of thinning into visible gaps, and a small
    // spread cone gives the flame some width instead of being a single
    // one-dimensional line straight down. High rate + a bigger pool so
    // there are always enough alive at once to keep it looking solid.
    ParticleEmitter* trail = rocket.object->addComponent<ParticleEmitter>();
    trail->setMaxParticles(600);
    trail->setContinuous(400.0f);
    trail->setShapePoint();
    trail->setEmissionDirection(glm::vec3(0.0f, -1.0f, 0.0f));
    trail->setSpreadAngle(15.0f);
    // Fixed, not a random range - a spread of speeds scatters particles
    // irregularly along the trail instead of every one falling the same
    // distance behind the rocket for its age, which is what gives a clean,
    // even taper instead of a ragged one.
    trail->setSpeed(0.2f, 0.2f);
    trail->setLifetime(0.35f, 0.35f); // fixed, not a range - same reasoning as speed above
    // Fixed size, not shrinking to nothing - only the color's alpha fades.
    // A particle that shrinks to a point pops out of existence right before
    // it dies; one that only fades stays the same shape the whole time and
    // just gets harder to see, which is what keeps overlapping particles
    // reading as one continuous flame instead of a string of visibly
    // dying dots.
    // Big enough to overlap consecutive spawns even during the fastest part
    // of the climb (the ease-out means the rocket moves fastest right after
    // launch) - a particle only spawns once per frame at that frame's
    // position, so if the rocket outruns the particle's own diameter
    // between frames, gaps open up between one frame's cluster and the
    // next's however many particles are packed into each.
    trail->setSize(glm::vec2(0.5f), glm::vec2(0.5f));
    trail->setColor(Color(255, 245, 210, 255), Color(255, 140, 50, 0));
    trail->setGravity(glm::vec3(0.0f));
    trail->setTexture(texture);
    trail->play();

    return rocket;
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Particles";
    if (!engine.initialize(config))
        return 1;

    FileSystem& files = FileSystem::getSingleton();
    files.addSearchPath(RADION_ASSET_DIR);
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/shaders");
    files.addSearchPath(std::string(RADION_ASSET_DIR) + "/textures");

    Scene scene;
    addGround(scene);
    addSun(scene);

    // One soft round sprite, shared two ways: the whole GPU pool draws with
    // it (see ParticleSystem::texture's comment - every emitter sharing that
    // pool draws with whatever it's set to, same as gravity/drag), and each
    // CPU ParticleEmitter below gets its own copy of the same handle, since
    // TrailRender - the queue those draw through - has no procedural falloff
    // of its own the way particle.frag does; without a texture they render
    // as flat squares.
    const TextureHandle particleTexture =
        Assets().loadTexture("Particles/point.png", ColorSpace::sRGB, false);
    ParticleDraws().system().texture = particleTexture;

    GameObject* smoke = addSmoke(scene, glm::vec3(-4.0f, 0.0f, 0.0f), particleTexture);
    GameObject* dust = addDust(scene, glm::vec3(0.0f, 2.0f, 0.0f), 6.0f, particleTexture);
    GameObject* bulletImpactCpu = addBulletImpact(scene, particleTexture);
    GameObject* debrisCpu = addDebris(scene, particleTexture);

    // Visible source/target so the beam's start and end are obvious without
    // having to trust an invisible camera position.
    GameObject* beamSource = addMarker(scene, "BeamSource", glm::vec3(-4.0f, 1.5f, 4.0f),
                                       glm::vec3(0.3f, 0.6f, 1.0f));
    GameObject* beamTarget = addMarker(scene, "BeamTarget", glm::vec3(4.0f, 1.5f, -4.0f),
                                       glm::vec3(1.0f, 0.3f, 0.3f));

    GameObject* beamObject = scene.createGameObject("Beam");
    Beam* beam = beamObject->addComponent<Beam>();
    beam->setWidth(0.04f);
    beam->setSegmentLength(1.2f);
    beam->setColor(Color(200, 240, 255, 255), Color(140, 220, 255, 0));
    beam->setTravelTime(0.25f);
    beam->setTexture(Assets().loadTexture("Particles/spark1.png", ColorSpace::sRGB, false));
    beam->setAdditive(true);
    beam->setDepthTest(true);

    GameObject* cameraObject = scene.createGameObject("Camera");
    Camera* camera = cameraObject->addComponent<Camera>();
    FreeFly* controller = cameraObject->addComponent<FreeFly>();
    controller->setMoveSpeed(8.0f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 3.0f, 14.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(65.0f, 16.0f / 9.0f, 0.1f, 200.0f);
    scene.setActiveCamera(camera);
    scene.update(0.0f);

    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 35.0f;
    engine.sky().sunElevation = 45.0f;
    engine.sky().ambient = glm::vec3(0.22f, 0.24f, 0.28f);

    const glm::vec3 spawnOrigin = glm::vec3(2.0f, 1.0f, 0.0f);
    bool smokeEnabled = true;
    bool dustEnabled = true;
    f32 lastShot = 0.0f;
    std::vector<FireworkRocket> rockets;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.1f);
        const f32 time = engine.getWindow().getTime();

        if (Input::isKeyPressed(KEY_SPACE) && !ImGui::GetIO().WantTextInput)
        {
            smokeEnabled = !smokeEnabled;
            smoke->setActive(smokeEnabled);
        }

        if (Input::isKeyPressed(KEY_ZERO) && !ImGui::GetIO().WantTextInput)
        {
            dustEnabled = !dustEnabled;
            dust->setActive(dustEnabled);
        }

        if (Input::isKeyPressed(KEY_ONE) && !ImGui::GetIO().WantTextInput)
        {
            ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetBulletImpact(), 24,
                                                     spawnOrigin, glm::vec3(0.0f, 1.0f, 0.0f));
        }

        if (Input::isKeyPressed(KEY_TWO) && !ImGui::GetIO().WantTextInput)
        {
            ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetExplosion(), 256,
                                                     spawnOrigin, glm::vec3(0.0f, 1.0f, 0.0f));
        }

        if (Input::isKeyPressed(KEY_THREE) && !ImGui::GetIO().WantTextInput)
        {
            ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetFirework(), 192,
                                                     spawnOrigin, glm::vec3(0.0f, 1.0f, 0.0f));
        }

        if (Input::isKeyPressed(KEY_FOUR) && !ImGui::GetIO().WantTextInput)
        {
            // A OneShot's play() only fires once (see ParticleEmitter.h) -
            // repeated manual triggers call emitBurst() directly instead,
            // same as this preset's own auto-fire does internally.
            bulletImpactCpu->setGlobalPosition(spawnOrigin);
            bulletImpactCpu->lookAt(spawnOrigin + glm::vec3(0.0f, 1.0f, 0.0f));
            ParticleEmitter* emitter = bulletImpactCpu->getComponent<ParticleEmitter>();
            emitter->emitBurst(emitter->oneShotCount());
        }

        if (Input::isKeyPressed(KEY_FIVE) && !ImGui::GetIO().WantTextInput)
        {
            debrisCpu->setGlobalPosition(spawnOrigin);
            debrisCpu->lookAt(spawnOrigin + glm::vec3(0.0f, 1.0f, 0.0f));
            ParticleEmitter* emitter = debrisCpu->getComponent<ParticleEmitter>();
            emitter->emitBurst(emitter->oneShotCount());
        }

        if (Input::isKeyPressed(KEY_SIX) && !ImGui::GetIO().WantTextInput)
            rockets.push_back(launchFireworkRocket(scene, spawnOrigin, particleTexture));

        if (Input::isKeyPressed(KEY_SEVEN) && !ImGui::GetIO().WantTextInput)
        {
            // A bolt travelling from the blue marker to the red one over its
            // own travelTime, not an accumulating trail and not the whole
            // line appearing at once.
            beam->setPoints(beamSource->globalPosition(), beamTarget->globalPosition());
            beam->fire();
        }

        // Climb each rocket toward its apex; once there, burst it (same
        // presetFirework() key 3 already uses) and dispose the rocket -
        // dispose() takes its trailing ParticleEmitter with it.
        for (usize i = 0; i < rockets.size();)
        {
            FireworkRocket& rocket = rockets[i];
            rocket.elapsed += deltaTime;
            const f32 t = glm::clamp(rocket.elapsed / rocket.duration, 0.0f, 1.0f);
            // Ease-out: a real rocket decelerates, arriving at apex slower
            // than it left the ground.
            const f32 eased = 1.0f - (1.0f - t) * (1.0f - t);
            rocket.object->setGlobalPosition(glm::mix(rocket.origin, rocket.apex, eased));

            if (t >= 1.0f)
            {
                ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetFirework(), 192,
                                                         rocket.apex, glm::vec3(0.0f, 1.0f, 0.0f));
                rocket.object->dispose();
                rockets[i] = rockets.back();
                rockets.pop_back();
                continue;
            }
            ++i;
        }

        // Automatic gunfire while holding the left mouse button.
        if (Input::isMousePressed(LEFT) && !ImGui::GetIO().WantCaptureMouse && time - lastShot > 0.08f)
        {
            const glm::vec3 direction = cameraObject->forward();
            ParticleEffectPool::getSingleton().spawn(ParticleEffect::presetBulletImpact(), 12,
                                                     cameraObject->globalPosition() + direction,
                                                     direction);
            lastShot = time;
        }

        scene.update(deltaTime);
        engine.render(scene);

        ParticleSystem& system = ParticleDraws().system();
        const ParticleSystem::Stats stats = system.readStats();

        ImGui::Begin("Particles");
        ImGui::Text("Alive particles (GPU): %u", stats.alive);
        ImGui::Text("Pool active: %zu", ParticleEffectPool::getSingleton().activeCount());
        ImGui::Text("Pool available: %zu", ParticleEffectPool::getSingleton().availableCount());
        ImGui::Text("Bullet impact (CPU) alive: %u",
                    bulletImpactCpu->getComponent<ParticleEmitter>()->aliveCount());
        ImGui::Text("Debris (CPU, turbulence) alive: %u",
                    debrisCpu->getComponent<ParticleEmitter>()->aliveCount());
        ImGui::Text("Dust (GPU, ambient): %s", dustEnabled ? "on" : "off");
        ImGui::Separator();
        ImGui::Text("SPACE: toggle smoke");
        ImGui::Text("0: toggle dust");
        ImGui::Text("1: bullet impact (GPU pool)");
        ImGui::Text("2: explosion");
        ImGui::Text("3: firework");
        ImGui::Text("4: bullet impact (CPU burst, Point shape)");
        ImGui::Text("5: debris (CPU burst, Sphere shape + turbulence)");
        ImGui::Text("6: firework rocket (climbs, then bursts)");
        ImGui::Text("7: beam (bolt travels blue cube to red cube)");
        ImGui::Text("LMB: automatic impacts");
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
