#pragma once

enum { LIMIT_MIN_HZ = 30, LIMIT_MAX_HZ = 240 };

int frame_limit_setting(void);  // selected numeric cap or 0 for the monitor rate
