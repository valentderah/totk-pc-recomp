#pragma once

// The settings window (runtime/config_app.cpp). totk --config opens the in-game menu (ui/menu.cpp) in its own
// window and writes totk.ini; it does not boot the game. totk-config starts the game executable with --config.
// config_prepare_paths is in main.c: the same default and portable paths the game uses, plus --exefs/--romfs/--profile.
int config_main(int argc, char **argv);
int config_prepare_paths(int argc, char **argv);
