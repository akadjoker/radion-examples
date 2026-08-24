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
#include "dynamics/FixedJoint.h"
#include "dynamics/HingeJoint.h"
#include "dynamics/MotorcycleController.h"
#include "dynamics/PhysicsWorld.h"
#include "dynamics/RaycastVehicle.h"

#include <deque>
#include <imgui.h>

using namespace Radion;
using namespace Radion::Physics;

namespace
{

constexpr f32 kSceneRadius = 60.0f;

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

struct Instance
{
    RigidBody* body = nullptr;
    GameObject* object = nullptr;
    glm::vec3 meshOffset{0.0f};
};

struct StepVehicles
{
    RaycastVehicle* car = nullptr;
    RaycastVehicle* bike = nullptr;
    MotorcycleController* lean = nullptr;
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};
};

void stepRaycastVehicles(f32 step, void* userData)
{
    StepVehicles* vehicles = static_cast<StepVehicles*>(userData);
    vehicles->car->update(step);
    vehicles->lean->preUpdate(step, vehicles->gravity);
    vehicles->bike->update(step);
    vehicles->lean->postUpdate(step);
}

} // namespace

int main(int, char**)
{
    Engine engine;
    EngineConfig config;
    config.title = "Radion Car - hinge steering, hinge drive";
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
    controller->setMoveSpeed(kSceneRadius * 0.4f);
    controller->setLookButton(RIGHT);
    cameraObject->setPosition(glm::vec3(0.0f, 5.0f, -12.0f));
    cameraObject->lookAt(glm::vec3(0.0f, 1.0f, 0.0f));
    camera->setPerspective(60.0f, 16.0f / 9.0f, 0.1f, kSceneRadius * 20.0f);
    scene.setActiveCamera(camera);

    GameObject* sunObject = scene.createGameObject("Sun");
    DirectionalLight* sun = sunObject->addComponent<DirectionalLight>();
    sun->setColor(glm::vec3(1.0f, 0.96f, 0.88f));
    sun->setCastShadows(true);
    engine.sky().automaticSun = false;
    engine.sky().sunAzimuth = 130.0f;
    engine.sky().sunElevation = 50.0f;
    if (CascadeShadowSettings* shadows = engine.cascadeSettings())
        *shadows = CascadeShadowSettings::sizedForScene(kSceneRadius);

    const MeshHandle groundMesh =
        assets.createPlane(kSceneRadius * 2.0f, kSceneRadius * 2.0f, 32, 32, 12.0f);
    const MeshHandle chassisMesh = assets.createBox(glm::vec3(2.0f, 0.6f, 4.0f));
    const MeshHandle knuckleMesh = assets.createBox(glm::vec3(0.24f));
    const MeshHandle wheelMesh = assets.createSphere(0.45f, 24, 16);
    const MeshHandle boxMesh = assets.createBox(glm::vec3(1.0f));
    const MeshHandle rampMesh = assets.createBox(glm::vec3(6.0f, 0.6f, 8.0f));
    if (!groundMesh.valid() || !chassisMesh.valid() || !wheelMesh.valid())
    {
        Log::error("CarDemo: meshes failed to upload");
        return 1;
    }

    GameObject* groundObject = scene.createGameObject("Ground");
    if (MeshRenderer* renderer = groundObject->addComponent<MeshRenderer>(groundMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.35f, 0.38f, 0.42f), 0.85f));
    groundObject->setStatic(true);

    BoxShape groundShape(glm::vec3(kSceneRadius, 0.5f, kSceneRadius));
    BoxShape chassisShape(glm::vec3(1.0f, 0.3f, 2.0f));
    BoxShape knuckleShape(glm::vec3(0.12f));
    SphereShape wheelShape(0.45f);
    BoxShape boxShape(glm::vec3(0.5f));
    BoxShape rampShape(glm::vec3(3.0f, 0.3f, 4.0f));

    std::deque<RigidBody> bodies;
    std::deque<HingeJoint> hinges;
    std::deque<FixedJoint> welds;
    std::vector<Instance> instances;

    PhysicsWorld world;
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    world.setFixedStep(1.0f / 120.0f);
    ContactSolverSettings solverSettings;
    solverSettings.velocityIterations = 16;
    solverSettings.positionIterations = 6;
    world.setSolverSettings(solverSettings);

    RigidBody ground;
    ground.setBodyType(BodyType::Static);
    ground.setPosition(glm::vec3(0.0f, -0.5f, 0.0f));
    {
        BodyEntry entry;
        entry.body = &ground;
        entry.shape = &groundShape;
        entry.friction = 0.9f;
        world.addBody(entry);
    }

    auto spawn = [&](CollisionShape& shape, MeshHandle mesh, const glm::vec3& position, f32 mass,
                     const glm::vec3& color, const CollisionFilter& filter = CollisionFilter(),
                     f32 friction = 0.7f)
    {
        bodies.emplace_back();
        RigidBody& body = bodies.back();
        body.setMass(mass);
        body.setInertiaTensor(shape.inertia(mass));
        body.setPosition(position);
        body.setDamping(0.999f, 0.999f);

        BodyEntry entry;
        entry.body = &body;
        entry.shape = &shape;
        entry.friction = friction;
        entry.restitution = 0.0f;
        entry.filter = filter;
        world.addBody(entry);

        Instance instance;
        instance.body = &body;
        instance.object = scene.createGameObject("Body");
        if (MeshRenderer* renderer = instance.object->addComponent<MeshRenderer>(mesh))
            renderer->setMaterialOverride(0, makeLit(color, 0.5f));
        instances.push_back(instance);
        return &body;
    };

    // Obstacles: a ramp and a few towers to drive through.
    RigidBody ramp;
    ramp.setBodyType(BodyType::Static);
    ramp.setPosition(glm::vec3(0.0f, 0.55f, 22.0f));
    ramp.setOrientation(glm::angleAxis(-0.22f, glm::vec3(1.0f, 0.0f, 0.0f)));
    {
        BodyEntry entry;
        entry.body = &ramp;
        entry.shape = &rampShape;
        entry.friction = 0.9f;
        world.addBody(entry);
        GameObject* object = scene.createGameObject("Ramp");
        if (MeshRenderer* renderer = object->addComponent<MeshRenderer>(rampMesh))
            renderer->setMaterialOverride(0, makeLit(glm::vec3(0.55f, 0.42f, 0.30f), 0.8f));
        object->setPosition(ramp.position());
        object->setRotation(ramp.orientation());
        object->setStatic(true);
    }
    for (u32 tower = 0; tower < 3; ++tower)
        for (u32 i = 0; i < 3; ++i)
            spawn(boxShape, boxMesh,
                  glm::vec3(-8.0f + 8.0f * static_cast<f32>(tower),
                            0.5f + static_cast<f32>(i) * 1.002f, 12.0f),
                  0.8f, glm::vec3(0.42f, 0.62f, 0.42f));

    // ------------------------------------------------------------- the car
    // Chassis, four steering knuckles, four wheels. The knuckle is what a
    // real car has: the front pair hinges to the chassis about a vertical
    // axis (the steering), the rear pair is welded, and every wheel hinges
    // to its knuckle about the lateral axis (the axle). Drive torque goes
    // through the rear axle motors, steering through the front hinge motors.
    CollisionFilter carFilter;
    carFilter.group = 2;
    carFilter.mask = 1;

    const glm::vec3 carStart(0.0f, 1.1f, 0.0f);
    RigidBody* chassis = spawn(chassisShape, chassisMesh, carStart, 10.0f,
                               glm::vec3(0.85f, 0.20f, 0.12f), carFilter);
    chassis->setCanSleep(false);

    const glm::vec3 knuckleOffsets[4] = {
        glm::vec3(-1.05f, -0.35f, 1.45f), glm::vec3(1.05f, -0.35f, 1.45f),
        glm::vec3(-1.05f, -0.35f, -1.45f), glm::vec3(1.05f, -0.35f, -1.45f)};
    const bool isFront[4] = {true, true, false, false};

    HingeJoint* steeringJoints[2] = {nullptr, nullptr};
    HingeJoint* driveJoints[4] = {nullptr, nullptr, nullptr, nullptr};
    RigidBody* wheels[4] = {nullptr, nullptr, nullptr, nullptr};
    std::vector<std::pair<RigidBody*, glm::vec3>> carBodies;
    carBodies.push_back({chassis, carStart});

    u32 steerIndex = 0;
    for (u32 i = 0; i < 4; ++i)
    {
        const glm::vec3 knucklePosition = carStart + knuckleOffsets[i];
        RigidBody* knuckle = spawn(knuckleShape, knuckleMesh, knucklePosition, 0.4f,
                                   glm::vec3(0.2f, 0.2f, 0.22f), carFilter);
        knuckle->setCanSleep(false);
        carBodies.push_back({knuckle, knucklePosition});

        if (isFront[i])
        {
            hinges.emplace_back(*chassis, *knuckle, knucklePosition,
                                glm::vec3(0.0f, 1.0f, 0.0f));
            HingeJoint& steering = hinges.back();
            steering.setLimits(-0.55f, 0.55f);
            world.addJoint(&steering);
            steeringJoints[steerIndex++] = &steering;
        }
        else
        {
            welds.emplace_back(*chassis, *knuckle, knucklePosition);
            world.addJoint(&welds.back());
        }

        wheels[i] = spawn(wheelShape, wheelMesh, knucklePosition, 1.2f,
                          glm::vec3(0.08f, 0.08f, 0.09f), carFilter, 1.0f);
        wheels[i]->setCanSleep(false);
        carBodies.push_back({wheels[i], knucklePosition});
        hinges.emplace_back(*knuckle, *wheels[i], knucklePosition, glm::vec3(1.0f, 0.0f, 0.0f));
        driveJoints[i] = &hinges.back();
        world.addJoint(driveJoints[i]);
    }

    // ------------------------------------------------------------ raycast car
    // A second chassis with no hinges at all - four wheels that are nothing
    // but a suspended ray each, resolved by RaycastVehicle every fixed step.
    BoxShape raycastChassisShape(glm::vec3(1.0f, 0.4f, 2.0f));
    const glm::vec3 raycastCarStart(8.0f, 1.1f, 0.0f);

    RigidBody raycastChassisBody;
    raycastChassisBody.setMass(800.0f);
    raycastChassisBody.setInertiaTensor(Inertia::box(800.0f, glm::vec3(1.0f, 0.4f, 2.0f)));
    raycastChassisBody.setPosition(raycastCarStart);
    raycastChassisBody.setDamping(0.999f, 0.999f);
    raycastChassisBody.setCanSleep(false);
    bodies.push_back(raycastChassisBody);
    RigidBody& raycastChassis = bodies.back();

    BodyEntry raycastChassisEntry;
    raycastChassisEntry.body = &raycastChassis;
    raycastChassisEntry.shape = &raycastChassisShape;
    raycastChassisEntry.friction = 0.7f;
    raycastChassisEntry.filter = carFilter;
    const u32 raycastChassisId = world.addBody(raycastChassisEntry);

    GameObject* raycastChassisObject = scene.createGameObject("RaycastChassis");
    if (MeshRenderer* renderer = raycastChassisObject->addComponent<MeshRenderer>(chassisMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.35f, 0.05f, 0.05f), 0.5f));

    RaycastVehicle raycastVehicle(raycastChassis, &world, raycastChassisId);
    RaycastVehicle::Tuning raycastTuning;
    const glm::vec3 raycastWheelDirection(0.0f, -1.0f, 0.0f);
    const glm::vec3 raycastWheelAxle(-1.0f, 0.0f, 0.0f);
    constexpr f32 raycastRestLength = 0.35f;
    constexpr f32 raycastWheelRadius = 0.45f;
    const glm::vec3 raycastWheelOffsets[4] = {
        glm::vec3(-0.95f, -0.35f, 1.45f), glm::vec3(0.95f, -0.35f, 1.45f),
        glm::vec3(-0.95f, -0.35f, -1.45f), glm::vec3(0.95f, -0.35f, -1.45f)};
    const bool raycastIsFront[4] = {true, true, false, false};
    for (u32 i = 0; i < 4; ++i)
        raycastVehicle.addWheel(raycastWheelOffsets[i], raycastWheelDirection, raycastWheelAxle,
                                raycastRestLength, raycastWheelRadius, raycastTuning,
                                raycastIsFront[i]);

    GameObject* raycastWheelObjects[4] = {nullptr, nullptr, nullptr, nullptr};
    for (u32 i = 0; i < 4; ++i)
    {
        raycastWheelObjects[i] = scene.createGameObject("RaycastWheel");
        if (MeshRenderer* renderer = raycastWheelObjects[i]->addComponent<MeshRenderer>(wheelMesh))
            renderer->setMaterialOverride(0, makeLit(glm::vec3(0.08f, 0.08f, 0.09f), 0.5f));
    }

    // ------------------------------------------------------ the motorcycle
    // Two raycast wheels in line and the lean controller balancing them. A
    // bike keeps rollInfluence at 1: the lateral forces' roll moment IS the
    // dynamics the lean spring balances against, unlike a car which lowers
    // it to fight rollover.
    BoxShape bikeChassisShape(glm::vec3(0.2f, 0.3f, 0.9f));
    const glm::vec3 bikeStart(-8.0f, 1.0f, -6.0f);
    RigidBody bikeChassisBody;
    bikeChassisBody.setMass(240.0f);
    bikeChassisBody.setInertiaTensor(Inertia::box(240.0f, glm::vec3(0.2f, 0.3f, 0.9f)));
    bikeChassisBody.setPosition(bikeStart);
    bikeChassisBody.setDamping(0.999f, 0.999f);
    bikeChassisBody.setCanSleep(false);
    bodies.push_back(bikeChassisBody);
    RigidBody& bikeChassis = bodies.back();

    BodyEntry bikeChassisEntry;
    bikeChassisEntry.body = &bikeChassis;
    bikeChassisEntry.shape = &bikeChassisShape;
    bikeChassisEntry.friction = 0.5f;
    bikeChassisEntry.filter = carFilter;
    const u32 bikeChassisId = world.addBody(bikeChassisEntry);

    const MeshHandle bikeChassisMesh = assets.createBox(glm::vec3(0.4f, 0.6f, 1.8f));
    const MeshHandle bikeWheelMesh = assets.createSphere(0.3f, 20, 14);
    GameObject* bikeChassisObject = scene.createGameObject("BikeChassis");
    if (MeshRenderer* renderer = bikeChassisObject->addComponent<MeshRenderer>(bikeChassisMesh))
        renderer->setMaterialOverride(0, makeLit(glm::vec3(0.10f, 0.30f, 0.55f), 0.4f));

    RaycastVehicle bikeVehicle(bikeChassis, &world, bikeChassisId);
    RaycastVehicle::Tuning bikeTuning;
    bikeTuning.suspensionStiffness = 20.0f;
    bikeTuning.suspensionCompression = 2.0f;
    bikeTuning.suspensionDamping = 2.3f;
    bikeVehicle.addWheel(glm::vec3(0.0f, -0.25f, 0.75f), glm::vec3(0.0f, -1.0f, 0.0f),
                         glm::vec3(-1.0f, 0.0f, 0.0f), 0.3f, 0.3f, bikeTuning, true);
    bikeVehicle.addWheel(glm::vec3(0.0f, -0.25f, -0.75f), glm::vec3(0.0f, -1.0f, 0.0f),
                         glm::vec3(-1.0f, 0.0f, 0.0f), 0.3f, 0.3f, bikeTuning, false);
    bikeVehicle.wheel(0).rollInfluence = 1.0f;
    bikeVehicle.wheel(1).rollInfluence = 1.0f;

    MotorcycleController bikeLean(bikeVehicle, bikeChassis);
    bikeLean.setCasterAngle(0.5236f);

    GameObject* bikeWheelObjects[2] = {nullptr, nullptr};
    for (u32 i = 0; i < 2; ++i)
    {
        bikeWheelObjects[i] = scene.createGameObject("BikeWheel");
        if (MeshRenderer* renderer = bikeWheelObjects[i]->addComponent<MeshRenderer>(bikeWheelMesh))
            renderer->setMaterialOverride(0, makeLit(glm::vec3(0.08f, 0.08f, 0.09f), 0.5f));
    }

    StepVehicles stepVehicles;
    stepVehicles.car = &raycastVehicle;
    stepVehicles.bike = &bikeVehicle;
    stepVehicles.lean = &bikeLean;
    world.setStepCallback(&stepRaycastVehicles, &stepVehicles);

    scene.rebuildStaticIndex();

    bool paused = false;
    bool followCamera = true;
    f32 driveTorque = 30.0f;
    f32 topWheelSpeed = 30.0f;
    f32 maxSteerAngle = 0.45f;
    f32 steerGain = 8.0f;
    f32 steerTorque = 40.0f;

    // 0 = the hinge-steered, hinge-driven car above; 1 = the raycast one;
    // 2 = the motorcycle.
    int carSelection = 0;
    f32 bikeEngineForce = 700.0f;
    f32 bikeBrakeForce = 900.0f;
    f32 bikeMaxLeanDegrees = 45.0f;
    f32 bikeLeanSpringConstant = 5000.0f;
    f32 bikeLeanSpringDamping = 1000.0f;
    bool bikeLeanEnabled = true;
    f32 raycastEngineForce = 3000.0f;
    f32 raycastBrakeForce = 4000.0f;
    f32 raycastMaxSteering = 0.35f;
    f32 raycastSteerCurrent = 0.0f;
    f32 raycastSuspensionStiffness = raycastTuning.suspensionStiffness;
    f32 raycastSuspensionDamping = raycastTuning.suspensionDamping;
    f32 raycastSuspensionCompression = raycastTuning.suspensionCompression;
    f32 raycastFrictionSlip = raycastTuning.frictionSlip;
    f32 raycastRollInfluence = 0.1f;

    while (engine.update())
    {
        const f32 deltaTime = glm::min(engine.getWindow().getDeltaTime(), 0.05f);
        if (Input::isKeyPressed(KEY_SPACE))
            paused = !paused;

        f32 throttle = 0.0f;
        if (Input::isKeyDown(KEY_W) || Input::isKeyDown(KEY_UP))
            throttle += 1.0f;
        if (Input::isKeyDown(KEY_S) || Input::isKeyDown(KEY_DOWN))
            throttle -= 1.0f;
        f32 steerInput = 0.0f;
        if (Input::isKeyDown(KEY_A) || Input::isKeyDown(KEY_LEFT))
            steerInput += 1.0f;
        if (Input::isKeyDown(KEY_D) || Input::isKeyDown(KEY_RIGHT))
            steerInput -= 1.0f;

        // Rear axle drive: a velocity motor per wheel hinge. The wheel spins
        // about the knuckle's lateral axis; sphere friction against the
        // ground does the rest.
        for (u32 i = 0; i < 4; ++i)
        {
            if (carSelection != 0 || isFront[i])
                driveJoints[i]->disableMotor();
            else
                driveJoints[i]->setMotor(throttle * topWheelSpeed,
                                         throttle != 0.0f && carSelection == 0 ? driveTorque : 4.0f);
        }

        // Steering: drive each front knuckle's hinge angle towards the
        // wanted angle with a proportional velocity target - the joints have
        // velocity motors, so the position servo lives here.
        const f32 wantedSteer = (carSelection == 0 ? steerInput : 0.0f) * maxSteerAngle;
        for (HingeJoint* steering : steeringJoints)
            if (steering)
            {
                const f32 error = wantedSteer - steering->currentAngle();
                steering->setMotor(glm::clamp(error * steerGain, -6.0f, 6.0f), steerTorque);
            }

        // The raycast car: engine force on all four wheels, a brake that
        // only engages while still moving forward (S reverses once stopped),
        // and steering eased towards its target rather than snapped to it.
        {
            f32 raycastEngine = 0.0f;
            f32 raycastBrake = 0.0f;
            if (carSelection == 1)
            {
                const f32 forwardSpeed =
                    glm::dot(raycastChassis.directionToWorld(glm::vec3(0.0f, 0.0f, 1.0f)),
                            raycastChassis.velocity());
                if (throttle > 0.0f)
                    raycastEngine = raycastEngineForce;
                else if (throttle < 0.0f)
                {
                    if (forwardSpeed > 0.5f)
                        raycastBrake = raycastBrakeForce;
                    else
                        raycastEngine = -raycastEngineForce * 0.6f;
                }
            }
            const f32 wantedRaycastSteer = (carSelection == 1 ? steerInput : 0.0f) * raycastMaxSteering;
            raycastSteerCurrent =
                glm::mix(raycastSteerCurrent, wantedRaycastSteer, glm::min(deltaTime * 6.0f, 1.0f));

            for (u32 i = 0; i < raycastVehicle.wheelCount(); ++i)
            {
                RaycastVehicle::Wheel& wheel = raycastVehicle.wheel(i);
                wheel.stiffness = raycastSuspensionStiffness;
                wheel.dampingRelaxation = raycastSuspensionDamping;
                wheel.dampingCompression = raycastSuspensionCompression;
                wheel.frictionSlip = raycastFrictionSlip;
                wheel.rollInfluence = raycastRollInfluence;

                raycastVehicle.setEngineForce(raycastEngine, i);
                raycastVehicle.setBrake(raycastBrake, i);
                raycastVehicle.setSteering(wheel.isFrontWheel ? raycastSteerCurrent : 0.0f, i);
            }
        }

        // The motorcycle: throttle on the rear wheel, brake while rolling
        // forward, and the steer input handed to the lean controller so the
        // countersteer limit can clamp it.
        {
            f32 bikeEngine = 0.0f;
            f32 bikeBrake = 0.0f;
            if (carSelection == 2)
            {
                const f32 forwardSpeed =
                    glm::dot(bikeChassis.directionToWorld(glm::vec3(0.0f, 0.0f, 1.0f)),
                            bikeChassis.velocity());
                if (throttle > 0.0f)
                    bikeEngine = bikeEngineForce;
                else if (throttle < 0.0f)
                {
                    if (forwardSpeed > 0.5f)
                        bikeBrake = bikeBrakeForce;
                    else
                        bikeEngine = -bikeEngineForce * 0.5f;
                }
            }
            bikeVehicle.setEngineForce(bikeEngine, 1);
            bikeVehicle.setBrake(bikeBrake, 0);
            bikeVehicle.setBrake(bikeBrake * 0.6f, 1);
            bikeLean.setSteerInput(carSelection == 2 ? steerInput : 0.0f);
            bikeLean.setMaxLeanAngle(glm::radians(bikeMaxLeanDegrees));
            bikeLean.setLeanSpring(bikeLeanSpringConstant, bikeLeanSpringDamping);
            bikeLean.setLeanControllerEnabled(bikeLeanEnabled);
        }

        if (!paused)
            world.update(deltaTime);

        for (Instance& instance : instances)
        {
            instance.object->setPosition(instance.body->position() +
                                         instance.body->directionToWorld(instance.meshOffset));
            instance.object->setRotation(instance.body->orientation());
        }

        raycastChassisObject->setPosition(raycastChassis.position());
        raycastChassisObject->setRotation(raycastChassis.orientation());
        for (u32 i = 0; i < raycastVehicle.wheelCount(); ++i)
        {
            const glm::mat4& wheelTransform = raycastVehicle.wheel(i).worldTransform;
            raycastWheelObjects[i]->setPosition(glm::vec3(wheelTransform[3]));
            raycastWheelObjects[i]->setRotation(glm::quat_cast(glm::mat3(wheelTransform)));
        }

        bikeChassisObject->setPosition(bikeChassis.position());
        bikeChassisObject->setRotation(bikeChassis.orientation());
        for (u32 i = 0; i < 2; ++i)
        {
            const glm::mat4& wheelTransform = bikeVehicle.wheel(i).worldTransform;
            bikeWheelObjects[i]->setPosition(glm::vec3(wheelTransform[3]));
            bikeWheelObjects[i]->setRotation(glm::quat_cast(glm::mat3(wheelTransform)));
        }

        RigidBody* followTarget = carSelection == 0   ? chassis
                                  : carSelection == 1 ? &raycastChassis
                                                      : &bikeChassis;
        if (followCamera)
        {
            const glm::vec3 forward = followTarget->directionToWorld(glm::vec3(0.0f, 0.0f, 1.0f));
            const glm::vec3 flatForward =
                glm::normalize(glm::vec3(forward.x, 0.0f, forward.z));
            const glm::vec3 wanted = followTarget->position() - flatForward * 9.0f +
                                     glm::vec3(0.0f, 4.0f, 0.0f);
            const glm::vec3 current = cameraObject->position();
            cameraObject->setPosition(glm::mix(current, wanted,
                                               glm::min(deltaTime * 4.0f, 1.0f)));
            cameraObject->lookAt(followTarget->position() + glm::vec3(0.0f, 1.0f, 0.0f));
        }

        scene.update(deltaTime);
        engine.render(scene);

        ImGui::Begin("Car");
        ImGui::TextUnformatted("WASD / setas conduzem. Space pausa.");
        ImGui::Checkbox("paused", &paused);
        ImGui::Checkbox("follow camera", &followCamera);
        ImGui::Separator();
        ImGui::TextUnformatted("carro controlado:");
        ImGui::RadioButton("joint car", &carSelection, 0);
        ImGui::SameLine();
        ImGui::RadioButton("raycast car", &carSelection, 1);
        ImGui::SameLine();
        ImGui::RadioButton("motorcycle", &carSelection, 2);
        ImGui::Separator();
        ImGui::SliderFloat("drive torque", &driveTorque, 5.0f, 80.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Torque maximo dos motores das rodas traseiras.");
        ImGui::SliderFloat("top wheel speed", &topWheelSpeed, 5.0f, 60.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Velocidade angular alvo das rodas com o acelerador a fundo.");
        ImGui::SliderFloat("max steer angle", &maxSteerAngle, 0.1f, 0.55f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Angulo maximo das mangas de eixo dianteiras (rad).");
        ImGui::SliderFloat("steer gain", &steerGain, 1.0f, 20.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Ganho do servo de direccao: erro de angulo vezes isto\n"
                              "vira alvo de velocidade do motor da manga.");
        ImGui::SliderFloat("steer torque", &steerTorque, 5.0f, 120.0f);
        ImGui::Separator();
        ImGui::Text("speed: %.1f m/s", static_cast<f64>(glm::length(chassis->velocity())));
        ImGui::Text("steer: %.2f rad",
                    steeringJoints[0]
                        ? static_cast<f64>(steeringJoints[0]->currentAngle())
                        : 0.0);
        if (ImGui::Button("Reset joint car"))
        {
            for (auto& [body, restPosition] : carBodies)
            {
                body->setPosition(restPosition);
                body->setOrientation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
                body->setVelocity(glm::vec3(0.0f));
                body->setAngularVelocity(glm::vec3(0.0f));
            }
        }

        ImGui::Separator();
        ImGui::TextUnformatted("raycast car");
        ImGui::SliderFloat("rc engine force", &raycastEngineForce, 500.0f, 8000.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Forca aplicada a cada roda quando acelera.");
        ImGui::SliderFloat("rc brake force", &raycastBrakeForce, 500.0f, 8000.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Impulso maximo do travao por roda.");
        ImGui::SliderFloat("rc max steering", &raycastMaxSteering, 0.05f, 0.6f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Angulo maximo de viragem das rodas da frente (rad).");
        ImGui::SliderFloat("rc suspension stiffness", &raycastSuspensionStiffness, 1.0f, 20.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Rigidez da mola da suspensao de cada roda.");
        ImGui::SliderFloat("rc suspension damping", &raycastSuspensionDamping, 0.0f, 2.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Amortecimento quando a suspensao estica.");
        ImGui::SliderFloat("rc suspension compression", &raycastSuspensionCompression, 0.0f, 2.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Amortecimento quando a suspensao comprime.");
        ImGui::SliderFloat("rc friction slip", &raycastFrictionSlip, 1.0f, 20.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Limite de aderencia; mais alto agarra melhor ao chao.");
        ImGui::SliderFloat("rc roll influence", &raycastRollInfluence, 0.0f, 1.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Quanto o impulso lateral tenta capotar o carro.");
        ImGui::Text("rc speed: %.1f km/h",
                    static_cast<f64>(raycastVehicle.currentSpeedKmHour()));
        if (ImGui::Button("Reset raycast car"))
        {
            raycastChassis.setPosition(raycastCarStart);
            raycastChassis.setOrientation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
            raycastChassis.setVelocity(glm::vec3(0.0f));
            raycastChassis.setAngularVelocity(glm::vec3(0.0f));
            raycastSteerCurrent = 0.0f;
            for (u32 i = 0; i < raycastVehicle.wheelCount(); ++i)
            {
                RaycastVehicle::Wheel& wheel = raycastVehicle.wheel(i);
                wheel.rotation = 0.0f;
                wheel.deltaRotation = 0.0f;
                wheel.engineForce = 0.0f;
                wheel.brake = 0.0f;
                wheel.steering = 0.0f;
            }
            raycastVehicle.resetSuspension();
        }

        ImGui::Separator();
        ImGui::TextUnformatted("motorcycle");
        ImGui::SliderFloat("bike engine force", &bikeEngineForce, 100.0f, 2500.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Forca do motor na roda traseira.");
        ImGui::SliderFloat("bike max lean", &bikeMaxLeanDegrees, 10.0f, 60.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Inclinacao maxima nas curvas (graus). Tambem limita o guiador\n"
                              "a alta velocidade, como numa mota real.");
        ImGui::SliderFloat("bike lean spring", &bikeLeanSpringConstant, 500.0f, 15000.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Rigidez da mola que endireita a mota.");
        ImGui::SliderFloat("bike lean damping", &bikeLeanSpringDamping, 100.0f, 4000.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Amortecimento do roll; baixo demais oscila, alto demais\n"
                              "responde tarde.");
        ImGui::Checkbox("bike lean spring on", &bikeLeanEnabled);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Desliga e ve a mota cair - e um pendulo invertido.");
        ImGui::Text("bike speed: %.1f km/h  lean: %.1f deg",
                    static_cast<f64>(bikeVehicle.currentSpeedKmHour()),
                    static_cast<f64>(glm::degrees(bikeLean.currentLeanAngle())));
        if (ImGui::Button("Reset motorcycle"))
        {
            bikeChassis.setPosition(bikeStart);
            bikeChassis.setOrientation(glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
            bikeChassis.setVelocity(glm::vec3(0.0f));
            bikeChassis.setAngularVelocity(glm::vec3(0.0f));
            for (u32 i = 0; i < 2; ++i)
            {
                RaycastVehicle::Wheel& wheel = bikeVehicle.wheel(i);
                wheel.rotation = 0.0f;
                wheel.deltaRotation = 0.0f;
                wheel.engineForce = 0.0f;
                wheel.brake = 0.0f;
                wheel.steering = 0.0f;
            }
            bikeVehicle.resetSuspension();
        }
        ImGui::End();

        engine.flip();
    }

    engine.shutdown();
    return 0;
}
