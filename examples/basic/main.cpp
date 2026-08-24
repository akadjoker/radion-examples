#include "PCH.h"

#include "Batch.h"
#include "Engine.h"

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

int main(int, char**)
{
    Radion::Engine engine;
    Radion::EngineConfig config;
    config.title = "Radion Demo";

    if (!engine.initialize(config))
        return 1;

    Radion::GPU& gpu = engine.getGPU();
    const Radion::GPUCaps& caps = engine.getCaps();

    Radion::BatchRenderer batch;
    if (!batch.init())
        return 1;

    Radion::ClearValue clear;
    clear.bits = Radion::ClearColor | Radion::ClearDepth;
    clear.color[0] = 0.055f;
    clear.color[1] = 0.065f;
    clear.color[2] = 0.075f;

    float orbit = 0.0f;
    float boxSize = 1.0f;
    bool showGrid = true;

    while (engine.update())
    {
        Radion::Platform::Window& window = engine.getWindow();

        int width = 0;
        int height = 0;
        window.getDrawableSize(width, height);

        ImGui::Begin("Radion");
        ImGui::Text("%s", caps.renderer);
        ImGui::Text("OpenGL %s", caps.version);
        ImGui::Text("%d FPS", window.getFPS());
        ImGui::Separator();
        ImGui::ColorEdit3("Background", clear.color);
        ImGui::SliderFloat("Box", &boxSize, 0.2f, 4.0f);
        ImGui::Checkbox("Grid", &showGrid);
        ImGui::Separator();
        ImGui::Text("%zu draw calls, %zu vertices", batch.getStats().drawCalls,
                    batch.getStats().verticesDrawn);
        ImGui::End();

        gpu.setTarget({}, clear);

        orbit += 0.005f;
        const float aspect =
            height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.0f;
        const glm::mat4 projection = glm::perspective(glm::radians(60.0f), aspect, 0.1f, 200.0f);
        const glm::mat4 view =
            glm::lookAt(glm::vec3(std::cos(orbit) * 9.0f, 5.0f, std::sin(orbit) * 9.0f),
                        glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));

        batch.update();
        batch.setProjection(projection * view);
        batch.setDefault3DState();

        if (showGrid)
        {
            batch.setColor(0.35f, 0.37f, 0.41f, 1.0f);
            batch.drawWireGrid(0.0f, 20, 0.5f, true);
        }

        batch.setColor(1.0f, 0.67f, 0.24f, 1.0f);
        batch.drawWireBox(-boxSize, -boxSize, -boxSize, boxSize, boxSize, boxSize);

        batch.setColor(0.31f, 0.78f, 1.0f, 1.0f);
        batch.drawWireSphere(3.0f, 1.0f, 0.0f, 1.0f, 24);

        batch.setColor(0.78f, 0.47f, 1.0f, 1.0f);
        batch.drawWireCapsule(-3.0f, 1.0f, 0.0f, 0.6f, 2.0f, 20);

        batch.drawAxis(0.0f, 0.0f, 0.0f, 2.0f);
        batch.flip();

        engine.flip();
    }

    batch.shutdown();
    engine.shutdown();
    return 0;
}
