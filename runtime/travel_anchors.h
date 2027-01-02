#pragma once

// Worker thread only. Resolve the two indoor exits (entrance, goal) and the outdoor gate
// from the active RomFS. Returns 0 and leaves both outputs alone on failure.
int travel_anchors(unsigned id, float anchors[2][3], float outdoor[3]);
