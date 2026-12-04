/* (relink) ReLink's own option numbers (rx_option, vk_replay.cpp's option answers them), C and C++: a block of their own
   from 110, past every number the upstream rows take (10 to 102 and 140 to 155). Here and not in vk_api.h: that header is
   part of the shader cache's stamp, and a change to it makes every player prepare the shaders again.
   110 and 111: the Gameplay tab's Item wheel and Cycle items (oot_wheel_state.h); 112: the Travel page's pictures
   (oot_teleport_capture.h); HOS_OPT_KEY_FULLSCREEN, 113: the Fullscreen key's Windows key code, 0 none (host/display.c);
   HOS_OPT_DEADZONE_L and _R, 114 and 115: each stick's own dead zone in percent, -1 the Stick dead zone row's
   (host/hos_stick.h) */
#pragma once
enum { HOS_OPT_KEY_FULLSCREEN = 113, HOS_OPT_DEADZONE_L = 114, HOS_OPT_DEADZONE_R = 115 };
