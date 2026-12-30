#pragma once

// Called on the guest input thread. The wheel can still request a ready skill when its proximity prompt is hidden.
void sage_prompt_update(int show);
