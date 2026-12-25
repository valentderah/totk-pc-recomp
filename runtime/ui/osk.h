// On-screen keyboard (ImGui) for controllers, shared by the settings search bar in F1 and totk --config.
// Adapted from SavageWindRecomp's runtime/ui/osk.h (https://github.com/Revivedx/SavageWindRecomp @
// bf6146c14c37fee8781a601e5a544b93dff6d75e, MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
// Copyright (c) 2026 Peiikai).
#pragma once
#include <stddef.h>

// Open the on-screen keyboard bound to buf (null-terminated UTF-8, up to size bytes including '\0').
void osk_open(char *buf, size_t size, const char *title);

// An InputTextWithHint wrapper that opens the on-screen keyboard when activated via gamepad navigation.
// Mouse clicks edit the field directly. Returns true when buf changed via typing.
bool osk_input_text(const char *label, const char *hint, char *buf, size_t size, const char *title);

// Draw the modal popup at the root of the UI (outside any window), once per frame before ImGui::Render().
void osk_draw(float scale);

bool osk_is_open(void);
// Returns true once after the user confirmed with OK / Start / Enter.
bool osk_take_confirmed(void);
// Close the keyboard immediately (e.g. when the menu closes) and restore keyboard navigation if it was paused.
void osk_cancel(void);
