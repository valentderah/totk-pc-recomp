#pragma once
#include <math.h>
#include <stddef.h>
#include <string.h>

enum { GARMENT_PANEL = 1, GARMENT_CAPE };

static inline int cloth_panel(const char *s) {
    if (!strncmp(s, "SimulationMesh_", 15)) s += 15;
    // Cloth panels only. The same operator also animates hair, straps, stones and jewelry.
    if (!strcmp(s, "Leg")) return GARMENT_PANEL;
    if (!strcmp(s, "Hat_179_Havok")) return 0;   // belt
    static const char parts[][16] = {
        "Mant", "Cape", "Tunic", "Tunick", "Outer", "Hood", "Muffler", "Skirt",
        "LowerSkirt", "Apron", "Sleeve", "Crotch", "Waist_Cloth", "BackCloth", "ShoulderCloth",
        "Hem", "SleeveCuffs", "Sode", "Dress", "Maedare", "Ribon", "Frill", "Knot", "Arm_Mant",
        "Leg_Mant", "Leg_1071", "Leg_1091", "Collar", "CollarB", "ClothStomach", "Cloth",
        "Aromr_175", "Stall", "Hat", "Liza_055"
    };
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        size_t n = strlen(parts[i]);
        if (!strncmp(s, parts[i], n) && (!s[n] || s[n] == '_')) return i < 2 ? GARMENT_CAPE : GARMENT_PANEL;
    }
    return 0;
}

// The integrator advances by acceleration * dt^2. The link solver still runs
// once per pass per rendered frame. Never amplify it on slow frames or count
// deliberate slow motion a second time.
static inline float cloth_step_ratio(float ratio, float dt) {
    if (!(dt > 0.f && dt <= .067f && ratio >= .125f && ratio <= 2.01f)) return 0.f;
    return fminf(1.f, fmaxf(ratio, dt * 30.f));
}

static inline int cloth_step_link(unsigned type) {
    // StandardLink, BendLink, BendStiffness and their packed (Mx) variants.
    return type == 1 || type == 3 || type == 4 || type == 13 || type == 14 || type == 16;
}
