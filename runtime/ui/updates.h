#pragma once

namespace updates {
enum Phase { Idle, Checking, Current, Available, Downloading, Failed, Ready };
struct State {
    Phase phase;
    bool preview;
    char version[80], notes[4096];
    int percent;
};
const State& poll();
void check(bool preview);
void install();
}
