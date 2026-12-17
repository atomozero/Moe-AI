// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Activity log and the window that shows it
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#ifndef MOE_DEBUG_LOG_H
#define MOE_DEBUG_LOG_H


#include <SupportDefs.h>


// Records what Moe-AI does, with the time: printed on stderr, kept in
// memory (the last lines) and shown live in the activity window when it
// is open. Safe to call from any thread.
void moe_log(const char* source, const char* format, ...)
  __attribute__((format(printf, 2, 3)));


namespace MoeDebugLog {

  // The activity window: shown or hidden, remembered in the settings
  // ("debug_window")
  void SetWindowEnabled(bool enabled);
  bool IsWindowEnabled(void);
  // Opens the window at startup if it was enabled
  void RestoreWindow(void);
}


#endif
