// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Guide mode tools shared by the AI backends
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#ifndef MOE_GUIDE_TOOLS_H
#define MOE_GUIDE_TOOLS_H


#include <String.h>
#include <StringList.h>

namespace BPrivate {
namespace Network {
class BHttpSession;
}
}


// What Moe can do in guide mode, independent of the AI service: the
// read-only Pippo tools and point_at. Not thread safe: each backend
// owns one and uses it from its own looper.
class MoeGuideTools
{
public:
  MoeGuideTools(void);
  ~MoeGuideTools(void);

  void    SetPippoUrl(const char* url);

  // The Pippo tools allowed in guide mode, as MCP tool objects
  // ({"name","description","inputSchema"}), cached for 5 minutes.
  // point_at is not included: see the kPointAt* constants.
  const BStringList& Tools(bool refresh = false);
  void    InvalidateTools(void);

  static bool IsGuideTool(const char* name);

  // Runs a tool: a Pippo tool (only if allowed in guide mode) or
  // point_at. Returns the MCP result object ({"content":[...],...}).
  BString Call(const char* name, const BString& argsJson, bool* isError);

  static const char* kPointAtName;
  static const char* kPointAtDescription;
  static const char* kPointAtSchema;     // JSON Schema of its arguments
  static const char* kGuideModePrompt;

private:
  BString _CallPippo(const char* name, const BString& argsJson);
  BString _PointAt(const BString& argsJson, bool* isError);
  void    _RememberScreenshot(const BString& mcpResult);

  BPrivate::Network::BHttpSession* fHttpSession;
  BString     fPippoUrl;
  BStringList fTools;
  bigtime_t   fToolsFetchedAt;

  // Geometry of the last screenshot, to turn image pixels into screen
  // pixels: screen = origin + image * scale
  bool        fHasShot;
  float       fShotOriginX, fShotOriginY;
  float       fShotScaleX, fShotScaleY;
};


#endif
