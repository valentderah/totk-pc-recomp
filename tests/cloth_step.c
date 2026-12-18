// Standalone. No game files or GPU required.
#include "../runtime/cloth_step.h"
#include <assert.h>

int main(void) {
    for (int hz = 30; hz <= 240; hz += 30) {
        float dt = 1.f / hz;
        float ratio = cloth_step_ratio(dt * 30.f, dt);
        assert(fabsf(ratio * ratio * hz * hz - 900.f) < .001f);
    }
    assert(cloth_step_ratio(.25f, 1.f / 60.f) == .5f);
    assert(cloth_step_ratio(1.f, 1.f / 120.f) == 1.f);
    assert(cloth_step_ratio(2.f, 1.f / 15.f) == 1.f);
    assert(!cloth_step_ratio(0.f, 1.f / 60.f));
    assert(!cloth_step_ratio(.5f, NAN));
    assert(cloth_panel("SimulationMesh_Mant") == GARMENT_CAPE);
    assert(cloth_panel("Hood_001_Havok") == GARMENT_PANEL);
    assert(cloth_panel("Tunic_001_Havok") == GARMENT_PANEL);
    assert(!cloth_panel("SimulationMesh_Hair"));
    assert(!cloth_panel("SimulationMesh_Arm_Stone_A"));
    assert(!cloth_panel("Mantis"));
    assert(cloth_step_link(1) && cloth_step_link(14));
    assert(!cloth_step_link(2) && !cloth_step_link(5));
    return 0;
}
