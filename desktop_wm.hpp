#pragma once
#include <gtk/gtk.h>

bool init_desktop_wm(bool force_wm, bool replace_wm);
void destroy_desktop_wm();
bool is_desktop_wm_active();
void set_desktop_wm_dark(bool dark);
