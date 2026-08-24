# Tutorials — como usar o Radion

Pequenos programas de exemplo sobre como usar o engine, **um conceito de cada vez**.

> **Não fazem parte do build.** Esta pasta não está ligada ao CMake de propósito —
> são materiais de estudo. Para compilar um tutorial quando quiseres:
>
> ```sh
> # opção 1: adiciona um target temporário (copia o padrão de examples/*/CMakeLists.txt)
> cmake -S . -B build && cmake --build build --target <tutorial_target>
#
> # opção 2: compila à mão contra as libs já construídas
> g++ -std=c++17 tutorials/tutorial0.cpp -I runtime/core/include -I runtime/render/include \
>     -I runtime/scene/include -I runtime/engine/include -I runtime/gpu/include \
>     -I runtime/ai/include -I vendor/glm -I vendor/imgui \
>     -L build/lib -lradion_engine -lradion_ai -lradion_render -lradion_scene ...
> ```
>
> (A forma mais simples é a opção 1: os `examples/*` já mostram o `CMakeLists.txt` de um demo.)

## Índice

| # | Ficheiro | O que mostra |
|---|----------|--------------|
| 0 | `tutorial0.cpp` | Janela + câmara FreeFly + primitivas + luz + ImGui (o "olá mundo" do engine) |
| 1 | `tutorial1.cpp` | Importar meshes (`.rstm`) + materiais (`.mat`) + texturas; `setMaterialOverride` |
| 2 | `tutorial2.cpp` | GameObject: transformações e pais/filhos (local vs global) |
| 3 | `tutorial3.cpp` | Animação esquelética: `.rskel` + `.ranim` + `Animator` (soldier a correr/idle) |
| 4 | `tutorial4.cpp` | Física: `TriangleOctree` + `CharacterController` (colisão + gravidade + escadas) |
| 5 | `tutorial5.cpp` | AI: cardume com `Radion::AI` (flocking — separation/cohesion/alignment) |
| 6 | `tutorial6.cpp` | Luzes: direcional (sol/sky) + ponto + spot, com sliders |
| 7 | `tutorial7.cpp` | ImGui: widgets (sliders, combo, radio, checkbox, button) a controlar a cena |
| 8 | `tutorial8.cpp` | Árvores procedurais (ProcTree): `createTree` + presets + `randomTreeParams` |
| 9 | `tutorial9.cpp` | Erva: `Grass` + `VegetationGrid` (atlas de tufos, pintar por células) |
| 10 | `tutorial10.cpp` | Decals: `DecalSystem` + `Scene::pickSurface` (colar na superfície com o rato) |

## Próximos (ideias)

- AI squad completo (waypoints + A* + formation + state machines) — ver o demo `examples/ai_squad`.
- Sombras em cascata (CSM), terreno, partículas, scripting/componentes custom.
- Floresta densa com o componente `Forest` (instâncias + atlas) — ver `examples/vegetation`.

Cada ficheiro é autossuficiente e comentado em português; a API é a real do engine.
