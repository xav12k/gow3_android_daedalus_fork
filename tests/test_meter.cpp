// The numbers of the performance meter (gow3_meter.h), and that it draws within its size.
// g++ -std=c++20 -Igpu/shim -Igpu/third_party/imgui tests/test_meter.cpp gpu/third_party/imgui/imgui*.cpp
#undef NDEBUG
#include <cassert>
#include <cmath>
#include "gow3_meter.h"

int main() {
    using namespace Gow3Meter;
    History h;
    assert(h.Milliseconds() == 0.0f && h.Low() == 0.0f);
    for (int i = 0; i < 99; ++i) {
        h.Add(20.0f);
    }
    assert(h.Low() == 0.0f); // too few to speak of a hundredth
    for (int i = 0; i < 601; ++i) {
        h.Add(i < 300 ? 20.0f : 33.0f);
    }
    assert(h.Count() == History::Size);
    assert(std::abs(h.Milliseconds() - 33.0f) < 0.01f); // the last second only
    h.Add(100.0f);
    assert(h.Back(0) == 100.0f && h.Back(1) == 33.0f);
    assert(std::abs(h.Low() - 6000.0f / (100.0f + 5 * 33.0f)) < 0.01f); // the slowest 6 of 600

    assert(Of(30, 30) == State::Good && Of(27.5f, 30) == State::Good && Of(24, 30) == State::Low && Of(17, 30) == State::Bad);
    assert(Of(30, 60) == State::Bad && Of(29, 0) == State::Good);

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 720);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImFont* font = io.Fonts->AddFontDefault();
    ImGui::NewFrame();
    for (const bool small : {false, true}) {
        for (const float fps : {0.0f, 9.0f, 59.7f, 1000.0f}) {
            ImDrawList* draw = ImGui::GetBackgroundDrawList();
            const int before = draw->VtxBuffer.Size;
            const ImVec2 at(100, 50), size = Size(small, 0.75f);
            Draw(draw, font, font, at, 0.75f, 0.8f, small, {fps, 1000, 9, 30, 15, 100, -1, 140, 90}, h);
            assert(draw->VtxBuffer.Size > before);
            for (int i = before; i < draw->VtxBuffer.Size; ++i) {
                const ImVec2 p = draw->VtxBuffer[i].pos;
                assert(p.x >= at.x - 2 && p.x <= at.x + size.x + 2 && p.y >= at.y - 2 && p.y <= at.y + size.y + 2);
            }
        }
    }
    ImGui::Render();
    std::puts("meter: ok");
}
