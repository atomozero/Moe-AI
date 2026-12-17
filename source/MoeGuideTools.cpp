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

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <Application.h>
#include <DataIO.h>
#include <HttpFields.h>
#include <HttpRequest.h>
#include <HttpResult.h>
#include <HttpSession.h>
#include <Screen.h>
#include <Url.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"
#include "MoeJsonHelper.h"
#include "MoeGuideTools.h"

using namespace BPrivate::Network;


// Guide mode: Moe can look at the screen and read information, but it
// cannot click, type, launch or quit apps, run commands or write files.
// Only these Pippo tools are offered to the model, and only these are
// executed if the model asks for another one anyway.
static const char* kGuideModeTools[] = {
  "screenshot",
  "screenshot_region",
  "get_screen_info",
  "list_windows",
  "list_apps",
  "get_property",
  "count_property",
  "get_suites",
  "system_info",
  "haiku_docs",
  "list_topics",
  NULL
};

const char* MoeGuideTools::kGuideModePrompt =
  " You are in guide mode: you can look at the screen with the screenshot "
  "tool and read information, but you cannot click, type or change "
  "anything. When the user asks how to do something, take a screenshot "
  "if it helps, then show them where to click with "
  "the point_at tool, using pixel coordinates in that screenshot, and "
  "name the element in your answer. Guide one step at a time.";

const char* MoeGuideTools::kPointAtName = "point_at";
const char* MoeGuideTools::kPointAtDescription =
  "Show the user where to click: draws a blinking red "
  "frame around a point on the screen for about 10 seconds and moves the "
  "chat bubble out of the way. x and y are pixel coordinates in the most "
  "recent screenshot image, as you see it; Moe converts them to screen "
  "coordinates. Take a screenshot first. Use it for one target at a "
  "time.";
const char* MoeGuideTools::kPointAtSchema =
  "{\"type\":\"object\",\"properties\":{"
  "\"x\":{\"type\":\"number\",\"description\":\"Horizontal "
  "position in the screenshot, in pixels from the left edge\"},"
  "\"y\":{\"type\":\"number\",\"description\":\"Vertical position in "
  "the screenshot, in pixels from the top edge\"}},"
  "\"required\":[\"x\",\"y\"]}";


// Finds the number that follows key in JSON text, also when the JSON is
// itself an escaped string inside another document (\"key\":1.5).
static bool
_NumberAfterKey(const BString& json, const char* key, double* out)
{
  int32 pos = json.FindFirst(key);
  if (pos < 0)
    return false;
  pos += strlen(key);
  const char* s = json.String();
  int32 len = json.Length();
  while (pos < len && (s[pos] == '"' || s[pos] == '\\' || s[pos] == ' '))
    pos++;
  if (pos >= len || s[pos] != ':')
    return false;
  pos++;
  while (pos < len && s[pos] == ' ')
    pos++;
  char* end = NULL;
  double value = strtod(s + pos, &end);
  if (end == s + pos)
    return false;
  *out = value;
  return true;
}


static BString
_TextResult(const BString& text, bool isError)
{
  BString result("{\"content\":[{\"type\":\"text\",\"text\":\"");
  result << MoeJsonHelper::Escape(text.String()) << "\"}]";
  if (isError)
    result << ",\"isError\":true";
  result << "}";
  return result;
}


// POSTs a JSON-RPC request to Pippo and returns the response body.
static BString
_PostJson(BHttpSession* session, const BString& url, const BString& json,
          bigtime_t timeout)
{
  BUrl target(url.String(), false);
  BHttpRequest request(target);
  request.SetMethod(BHttpMethod(BHttpMethod::Post));
  request.SetTimeout(timeout);

  BHttpFields fields;
  fields.AddField("content-type", "application/json");
  request.SetFields(fields);

  auto body = std::make_unique<BMallocIO>();
  body->Write(json.String(), json.Length());
  body->Seek(0, SEEK_SET);
  request.SetRequestBody(std::move(body), "application/json", json.Length());

  BHttpResult result = session->Execute(std::move(request));
  BHttpBody& httpBody = result.Body();
  BString response;
  if (httpBody.text.has_value())
    response = httpBody.text.value();
  return response;
}


MoeGuideTools::MoeGuideTools(void)
  : fHttpSession(new BHttpSession()),
    fPippoUrl("http://127.0.0.1:2607/mcp"),
    fToolsFetchedAt(0),
    fHasShot(false),
    fShotOriginX(0),
    fShotOriginY(0),
    fShotScaleX(1),
    fShotScaleY(1)
{
}


MoeGuideTools::~MoeGuideTools(void)
{
  delete fHttpSession;
}


void
MoeGuideTools::SetPippoUrl(const char* url)
{
  if (fPippoUrl != url) {
    fPippoUrl = url;
    InvalidateTools();
  }
}


void
MoeGuideTools::InvalidateTools(void)
{
  fToolsFetchedAt = 0;
}


bool
MoeGuideTools::IsGuideTool(const char* name)
{
  for (int32 i = 0; kGuideModeTools[i] != NULL; i++) {
    if (strcmp(name, kGuideModeTools[i]) == 0)
      return true;
  }
  return false;
}


const BStringList&
MoeGuideTools::Tools(bool refresh)
{
  bigtime_t now = system_time();
  if (!refresh && fTools.CountStrings() > 0
      && now - fToolsFetchedAt < 300000000LL)
    return fTools;

  fTools.MakeEmpty();
  fToolsFetchedAt = now;
  try {
    BString response = _PostJson(fHttpSession, fPippoUrl,
      "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\","
      "\"params\":{}}", 5000000);
    BString tools = MoeJsonHelper::FindArray(
      MoeJsonHelper::FindObject(response, "result"), "tools");
    BStringList all;
    MoeJsonHelper::SplitObjects(tools, all);
    for (int32 i = 0; i < all.CountStrings(); i++) {
      // "name" is the first key of each tool object Pippo returns
      BString name = MoeJsonHelper::FindString(all.StringAt(i), "name");
      if (IsGuideTool(name.String()))
        fTools.Add(all.StringAt(i));
    }
  } catch (...) {
    moe_log("pippo", "cannot read the tool list");
  }
  return fTools;
}


BString
MoeGuideTools::Call(const char* name, const BString& argsJson,
                    bool* isError)
{
  *isError = false;
  if (strcmp(name, kPointAtName) == 0)
    return _PointAt(argsJson, isError);

  if (!IsGuideTool(name)) {
    *isError = true;
    return _TextResult("tool not available in guide mode", true);
  }

  bigtime_t start = system_time();
  BString result = _CallPippo(name, argsJson);
  if (result.FindFirst("\"isError\":true") >= 0
      || MoeJsonHelper::FindArray(result, "content").Length() == 0)
    *isError = true;
  moe_log("pippo", "%s %s: %s in %.2f s", name, argsJson.String(),
          *isError ? "error" : "ok", (system_time() - start) / 1000000.0);
  if (strcmp(name, "screenshot") == 0
      || strcmp(name, "screenshot_region") == 0)
    _RememberScreenshot(result);
  return result;
}


BString
MoeGuideTools::_CallPippo(const char* name, const BString& argsJson)
{
  try {
    BString request;
    request << "{\"jsonrpc\":\"2.0\",\"id\":1,"
            << "\"method\":\"tools/call\","
            << "\"params\":{\"name\":\"" << MoeJsonHelper::Escape(name)
            << "\",\"arguments\":"
            << (argsJson.Length() > 0 ? argsJson.String() : "{}") << "}}";
    BString response = _PostJson(fHttpSession, fPippoUrl, request,
                                 10000000);
    if (response.Length() == 0)
      return _TextResult("empty response from Pippo", true);

    BString result = MoeJsonHelper::FindObject(response, "result");
    if (result.Length() > 0)
      return result;
    BString error = MoeJsonHelper::FindObject(response, "error");
    return _TextResult(error.Length() > 0 ? error : response, true);
  } catch (...) {
    return _TextResult("failed to connect to Pippo MCP server", true);
  }
}


void
MoeGuideTools::_RememberScreenshot(const BString& mcpResult)
{
  if (mcpResult.FindFirst("\"isError\":true") >= 0)
    return;
  double ox, oy, sx, sy;
  if (!_NumberAfterKey(mcpResult, "origin_x", &ox)
      || !_NumberAfterKey(mcpResult, "origin_y", &oy)
      || !_NumberAfterKey(mcpResult, "scale_x", &sx)
      || !_NumberAfterKey(mcpResult, "scale_y", &sy)
      || sx <= 0 || sy <= 0)
    return;
  fShotOriginX = ox;
  fShotOriginY = oy;
  fShotScaleX = sx;
  fShotScaleY = sy;
  fHasShot = true;
}


// point_at: image pixels of the last screenshot -> screen pixels, then a
// marker on screen and the bubble moved away from it.
BString
MoeGuideTools::_PointAt(const BString& argsJson, bool* isError)
{
  double x, y;
  BString text;
  if (!_NumberAfterKey(argsJson, "\"x\"", &x)
      || !_NumberAfterKey(argsJson, "\"y\"", &y)) {
    *isError = true;
    return _TextResult("x and y are required", true);
  }

  BPoint point(x, y);
  if (fHasShot) {
    point.x = fShotOriginX + x * fShotScaleX;
    point.y = fShotOriginY + y * fShotScaleY;
  }
  BRect screen = BScreen().Frame();
  if (!screen.Contains(point)) {
    *isError = true;
    text.SetToFormat("Point (%.0f, %.0f) is outside the screen "
                     "(%.0f x %.0f)", point.x, point.y,
                     screen.Width() + 1, screen.Height() + 1);
    return _TextResult(text, true);
  }

  moe_log("point", "at %.0f,%.0f on the screen", point.x, point.y);
  BMessage msg(MOE_POINT_AT);
  msg.AddPoint("point", point);
  be_app_messenger.SendMessage(&msg);
  text.SetToFormat("Marked screen point (%.0f, %.0f)%s", point.x, point.y,
                   fHasShot ? "" : " (no screenshot taken yet, "
                   "coordinates used as screen pixels)");
  return _TextResult(text, false);
}
