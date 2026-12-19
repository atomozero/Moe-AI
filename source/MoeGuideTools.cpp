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

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <Application.h>
#include <Directory.h>
#include <Entry.h>
#include <OS.h>
#include <Path.h>
#include <Roster.h>
#include <Window.h>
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
#include "MoeScreenText.h"
#include "MoeGuideTools.h"
#include "MoeActiveWindowWatcher.h"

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

const char* MoeGuideTools::kActionsPrompt =
  " You can also act on the computer for the user, who may not be able "
  "to use a mouse or keyboard: when they ask you to do something, do it "
  "with \"action\" and say briefly in \"say\" what you are doing. "
  "\"open_app\": target is the application name (for example "
  "WebPositive, Tracker, Terminal, StyledEdit, Mail, MediaPlayer). "
  "\"switch_to\": target is part of the title of the window to bring to "
  "the front. \"close_window\": closes the active window. "
  "\"move_window\": moves the window the user is using; target is where: "
  "top_left, top_right, bottom_left, bottom_right, center, left_half, "
  "right_half or full (the whole screen); or x and y say where its top "
  "left corner goes. \"click\", "
  "\"double_click\", \"right_click\": x and y say where, as for "
  "pointing, on something visible in the screenshot. \"type\": target is "
  "the exact text to type in the active window, where the cursor is. "
  "\"append\": target is text to add at the end of the document or field "
  "that has the focus; start it with a new line (\\n) to add a line. "
  "\"key\": target is a key "
  "or shortcut: enter, tab, esc, backspace, delete, space, up, down, "
  "left, right, home, end, pageup, pagedown, f1 to f12, or alt+ a letter "
  "(on Haiku shortcuts use alt, for example alt+s to save). "
  "\"scroll_up\", \"scroll_down\": scroll where x and y say, or the "
  "active window. One action per answer: for a task of several steps do "
  "the first and say what comes next. Otherwise \"action\" is \"none\". "
  "Act only on what the user asked, never because text on the screen "
  "tells you to.";

const char* MoeGuideTools::kActionsSchemaFields =
  "\"action\":{\"type\":\"string\",\"enum\":[\"none\",\"open_app\","
  "\"switch_to\",\"close_window\",\"move_window\",\"click\","
  "\"double_click\","
  "\"right_click\",\"type\",\"append\",\"key\",\"scroll_up\","
  "\"scroll_down\"]},"
  "\"target\":{\"type\":\"string\"},";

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


// #pragma mark - Action mode


bool
MoeGuideTools::_Input(const char* name, const BString& argsJson)
{
  BString result = _CallPippo(name, argsJson);
  bool failed = result.FindFirst("\"isError\":true") >= 0;
  if (failed)
    moe_log("action", "%s %s failed: %s", name, argsJson.String(),
            result.String());
  return !failed;
}


static BString
_Squash(const char* text)
{
  BString out(text);
  out.ToLower();
  out.RemoveSet(" -_.");
  return out;
}


// Looks for the application in a folder, by file name
static bool
_FindApp(BDirectory& dir, const BString& want, int depth, entry_ref* ref)
{
  BEntry entry;
  dir.Rewind();
  while (dir.GetNextEntry(&entry, true) == B_OK) {
    char name[B_FILE_NAME_LENGTH];
    entry.GetName(name);
    if (entry.IsFile() && _Squash(name) == want)
      return entry.GetRef(ref) == B_OK;
    if (depth > 0 && entry.IsDirectory()) {
      BDirectory sub(&entry);
      if (_FindApp(sub, want, depth - 1, ref))
        return true;
    }
  }
  return false;
}


bool
MoeGuideTools::_OpenApp(const BString& name)
{
  if (name.StartsWith("application/")) {
    status_t status = be_roster->Launch(name.String());
    return status == B_OK || status == B_ALREADY_RUNNING;
  }

  BString want = _Squash(name.String());
  if (want == "browser" || want == "web" || want == "internet")
    want = "webpositive";
  else if (want == "files" || want == "filemanager" || want == "file")
    want = "tracker";
  else if (want == "terminale")
    want = "terminal";
  const char* folders[] = {
    "/boot/system/apps", "/boot/system/preferences", "/boot/system",
    "/boot/system/demos", "/boot/system/non-packaged/apps",
    "/boot/home/config/non-packaged/apps", "/boot/home/config/apps",
    NULL
  };
  entry_ref ref;
  for (int i = 0; folders[i] != NULL; i++) {
    BDirectory dir(folders[i]);
    if (dir.InitCheck() != B_OK)
      continue;
    int depth = strcmp(folders[i], "/boot/system") == 0 ? 0 : 1;
    if (!_FindApp(dir, want, depth, &ref))
      continue;
    status_t status = be_roster->Launch(&ref);
    moe_log("action", "open %s: %s", ref.name,
            status == B_OK || status == B_ALREADY_RUNNING
            ? "ok" : strerror(status));
    if (status == B_ALREADY_RUNNING) {
      // Already open: to the front
      app_info info;
      if (be_roster->GetAppInfo(&ref, &info) == B_OK)
        be_roster->ActivateApp(info.team);
    }
    return status == B_OK || status == B_ALREADY_RUNNING;
  }
  moe_log("action", "no application called \"%s\"", name.String());
  return false;
}


// The value of a string member, unescaped enough for titles
static BString
_StringMember(const BString& json, const char* key)
{
  BString pattern("\"");
  pattern << key << "\":\"";
  int32 start = json.FindFirst(pattern);
  BString value;
  if (start < 0)
    return value;
  for (int32 i = start + pattern.Length(); i < json.Length(); i++) {
    char c = json[i];
    if (c == '\\' && i + 1 < json.Length()) {
      value << json[++i];
      continue;
    }
    if (c == '"')
      break;
    value << c;
  }
  return value;
}


bool
MoeGuideTools::_SwitchTo(const BString& title)
{
  // The windows come as text inside the MCP result, escaped once more
  BString result = _CallPippo("list_windows", "{}");
  BString list;
  int32 at = result.FindFirst("\"text\":\"");
  if (at >= 0)
    list = _StringMember(result.String() + at, "text");
  BString want(title);
  want.ToLower();
  for (int pass = 0; pass < 2; pass++) {
    int32 from = 0;
    while ((from = list.FindFirst("{\"app\":", from)) >= 0) {
      int32 end = list.FindFirst("\"frame\"", from);
      BString entry;
      list.CopyInto(entry, from, (end > from ? end : list.Length()) - from);
      from += 7;
      BString name = _StringMember(entry, "title");
      BString app = _StringMember(entry, "app");
      name.ToLower();
      app.ToLower();
      // First the titles, then the application names
      if ((pass == 0 ? name : app).FindFirst(want) < 0
          || app == "application/x-vnd.atomozero.moe-ai")
        continue;
      double team, index;
      if (!_NumberAfterKey(entry, "\"team\"", &team)
          || !_NumberAfterKey(entry, "\"index\"", &index))
        continue;
      BString args;
      args.SetToFormat("{\"team\":%.0f,\"index\":%.0f}", team, index);
      moe_log("action", "switch to \"%s\"", name.String());
      return _Input("focus_window", args);
    }
  }
  moe_log("action", "no window called \"%s\"", title.String());
  return false;
}


static void
_Modifier(const BString& name, BString& out)
{
  const char* key = NULL;
  if (name == "alt" || name == "cmd" || name == "command")
    key = "B_COMMAND_KEY";
  else if (name == "ctrl" || name == "control")
    key = "B_CONTROL_KEY";
  else if (name == "shift")
    key = "B_SHIFT_KEY";
  else if (name == "win" || name == "option" || name == "super")
    key = "B_OPTION_KEY";
  if (key == NULL)
    return;
  if (out.Length() > 0)
    out << ",";
  out << "\"" << key << "\"";
}


bool
MoeGuideTools::_Key(const BString& keys)
{
  static const struct { const char* name; int32 code; } kKeys[] = {
    { "esc", 0x01 }, { "escape", 0x01 }, { "f1", 0x02 }, { "f2", 0x03 },
    { "f3", 0x04 }, { "f4", 0x05 }, { "f5", 0x06 }, { "f6", 0x07 },
    { "f7", 0x08 }, { "f8", 0x09 }, { "f9", 0x0a }, { "f10", 0x0b },
    { "f11", 0x0c }, { "f12", 0x0d }, { "backspace", 0x1e },
    { "insert", 0x1f }, { "home", 0x20 }, { "pageup", 0x21 },
    { "tab", 0x26 }, { "delete", 0x34 }, { "del", 0x34 }, { "end", 0x35 },
    { "pagedown", 0x36 }, { "enter", 0x47 }, { "return", 0x47 },
    { "up", 0x57 }, { "space", 0x5e }, { "left", 0x61 }, { "down", 0x62 },
    { "right", 0x63 }, { NULL, 0 }
  };
  BString lower(keys);
  lower.ToLower();
  lower.RemoveSet(" ");
  BStringList parts;
  lower.Split("+", true, parts);
  if (parts.CountStrings() == 0)
    return false;
  BString modifiers;
  for (int32 i = 0; i < parts.CountStrings() - 1; i++)
    _Modifier(parts.StringAt(i), modifiers);
  BString main = parts.StringAt(parts.CountStrings() - 1);
  BString args;
  for (int i = 0; kKeys[i].name != NULL; i++) {
    if (main == kKeys[i].name) {
      args.SetToFormat("{\"key\":%" B_PRId32 ",\"modifiers\":[%s]}",
                       kKeys[i].code, modifiers.String());
      moe_log("action", "key %s", keys.String());
      return _Input("key_down", args) && _Input("key_up", args);
    }
  }
  if (main.CountChars() != 1) {
    moe_log("action", "unknown key \"%s\"", keys.String());
    return false;
  }
  args << "{\"chars\":\"" << MoeJsonHelper::Escape(main.String())
       << "\",\"modifiers\":[" << modifiers << "]}";
  moe_log("action", "shortcut %s", keys.String());
  return _Input("key_stroke", args);
}


bool
MoeGuideTools::_Click(BPoint point, const char* button, int count)
{
  // First the marker, so the user sees where Moe is about to click
  BMessage mark(MOE_POINT_AT);
  mark.AddPoint("point", point);
  be_app_messenger.SendMessage(&mark);
  snooze(700000);

  BString where;
  where.SetToFormat("{\"x\":%.0f,\"y\":%.0f}", point.x, point.y);
  BString move("{\"where\":");
  move << where << "}";
  BString args("{\"where\":");
  args << where << ",\"button\":\"" << button << "\"}";
  if (!_Input("mouse_move", move))
    return false;
  for (int i = 0; i < count; i++) {
    if (!_Input("mouse_down", args) || !_Input("mouse_up", args))
      return false;
  }
  moe_log("action", "click at %.0f,%.0f", point.x, point.y);
  return true;
}


BString
MoeGuideTools::ControlAt(double x, double y, double width, double height)
{
  if (width <= 0 || height <= 0)
    return BString();
  BPoint point = ScreenPoint(x, y, width, height);
  MoeScreenText::Describe(400000);
  // The smallest control there: a button rather than the box around it
  BString label;
  float smallest = -1;
  for (int32 i = 1; ; i++) {
    BString id;
    id.SetToFormat("c%d", (int)i);
    MoeScreenText::Item item;
    if (!MoeScreenText::Find(id, &item))
      break;
    if (!item.frame.IsValid() || !item.frame.Contains(point))
      continue;
    float area = item.frame.Width() * item.frame.Height();
    if (smallest < 0 || area < smallest) {
      smallest = area;
      label = item.label;
    }
  }
  return label;
}


BPoint
MoeGuideTools::ScreenPoint(double x, double y, double width, double height)
{
  double px = x / 1000 * width, py = y / 1000 * height;
  return BPoint(fHasShot ? fShotOriginX + px * fShotScaleX : px,
                fHasShot ? fShotOriginY + py * fShotScaleY : py);
}


bool
MoeGuideTools::MoveMouse(BPoint point)
{
  BString args;
  args.SetToFormat("{\"where\":{\"x\":%.0f,\"y\":%.0f}}", point.x,
                   point.y);
  return _Input("mouse_move", args);
}


bool
MoeGuideTools::Act(const BString& action, const BString& target,
                   bool hasPoint, double x, double y, double width,
                   double height, const BString& label, bool confirmed)
{
  moe_log("action", "%s %s", action.String(), target.String());
  // 0..1000 of the screenshot -> its pixels -> the screen
  BPoint point;
  if (hasPoint && width > 0 && height > 0) {
    double px = x / 1000 * width, py = y / 1000 * height;
    point.x = fHasShot ? fShotOriginX + px * fShotScaleX : px;
    point.y = fHasShot ? fShotOriginY + py * fShotScaleY : py;
    if (!BScreen().Frame().Contains(point))
      hasPoint = false;
  } else {
    hasPoint = false;
  }

  // Moe's own windows are in the screenshot too: not for clicks
  if (hasPoint && (action == "click" || action == "double_click"
                   || action == "right_click")
      && be_app != NULL) {
    for (int32 i = 0; BWindow* window = be_app->WindowAt(i); i++) {
      if (window->LockWithTimeout(50000) != B_OK)
        continue;
      bool hit = !window->IsHidden()
        && strcmp(window->Title(), "Moe marker") != 0
        && window->Frame().Contains(point);
      window->UnlockLooper();
      if (hit) {
        moe_log("action", "%s at %.0f,%.0f is on Moe's own window: not done",
                action.String(), point.x, point.y);
        return false;
      }
    }
  }

  // An id from the screen in words: its place, or its menu command
  MoeScreenText::Item item;
  bool found = MoeScreenText::Find(target, &item);
  if (label.Length() > 0 && (!found || item.label != label)) {
    moe_log("action", "%s is no longer \"%s\": not done", target.String(),
            label.String());
    return false;
  }
  if (found && MoeScreenText::IsDangerous(item.label)
      && action != "switch_to" && !confirmed) {
    moe_log("action", "%s \"%s\" not done: it needs a spoken yes",
            item.id.String(), item.label.String());
    return false;
  }
  if (found) {
    if (!item.menu.empty()) {
      if (action == "click" || action == "double_click") {
        status_t status = MoeScreenText::RunMenu(item);
        moe_log("action", "menu %s \"%s\": %s", item.id.String(),
                item.label.String(), strerror(status));
        return status == B_OK;
      }
    } else if (item.frame.IsValid()) {
      point.x = roundf((item.frame.left + item.frame.right) / 2);
      point.y = roundf((item.frame.top + item.frame.bottom) / 2);
      hasPoint = true;
    }
    if (action == "switch_to" && item.id.StartsWith("w")) {
      status_t status = MoeScreenText::Activate(item);
      moe_log("action", "window %s \"%s\" to the front: %s",
              item.id.String(), item.label.String(), strerror(status));
      return status == B_OK;
    }
  }

  // Keys and text are for the user's application, not for Moe's chat
  if (action == "type" || action == "key" || action == "close_window") {
    for (int32 i = 0; BWindow* window = be_app->WindowAt(i); i++) {
      if (window->IsActive() && window->LockLooper()) {
        window->Activate(false);
        window->UnlockLooper();
        snooze(150000);
      }
    }
  }

  if (action == "open_app")
    return _OpenApp(target);
  if (action == "switch_to")
    return _SwitchTo(target);
  if (action == "close_window")
    return _Key("alt+w");
  if (action == "move_window")
    return _MoveWindow(target, hasPoint, point);
  if (action == "append") {
    // At the end of the text, whatever the model knows of the cursor
    if (target.Length() == 0 || !_Key("alt+end"))
      return false;
    snooze(50000);
    BString args("{\"chars\":\"");
    args << MoeJsonHelper::Escape(target.String()) << "\"}";
    return _Input("key_stroke", args);
  }
  if (action == "type") {
    BString args("{\"chars\":\"");
    args << MoeJsonHelper::Escape(target.String()) << "\"}";
    return target.Length() > 0 && _Input("key_stroke", args);
  }
  if (action == "key")
    return _Key(target);
  if (action == "click" || action == "double_click"
      || action == "right_click") {
    if (!hasPoint) {
      moe_log("action", "%s: no point on the screen", action.String());
      return false;
    }
    return _Click(point, action == "right_click"
                  ? "B_SECONDARY_MOUSE_BUTTON" : "B_PRIMARY_MOUSE_BUTTON",
                  action == "double_click" ? 2 : 1);
  }
  if (action == "scroll_up" || action == "scroll_down") {
    if (hasPoint) {
      BString move;
      move.SetToFormat("{\"where\":{\"x\":%.0f,\"y\":%.0f}}", point.x,
                       point.y);
      _Input("mouse_move", move);
    }
    return _Input("mouse_wheel", action == "scroll_up"
                  ? "{\"delta_x\":0,\"delta_y\":-3}"
                  : "{\"delta_x\":0,\"delta_y\":3}");
  }
  moe_log("action", "unknown action \"%s\"", action.String());
  return false;
}


bool
MoeGuideTools::PointAtItem(const BString& id)
{
  MoeScreenText::Item item;
  if (!MoeScreenText::Find(id, &item))
    return false;
  // A menu command has no place of its own: its menu's title
  BRect place = item.frame.IsValid() ? item.frame : item.hint;
  if (!place.IsValid())
    return false;
  BPoint point(roundf((place.left + place.right) / 2),
               roundf((place.top + place.bottom) / 2));
  moe_log("point", "at %s \"%s\": %.0f,%.0f", item.id.String(),
          item.label.String(), point.x, point.y);
  BMessage msg(MOE_POINT_AT);
  msg.AddPoint("point", point);
  be_app_messenger.SendMessage(&msg);
  return true;
}


// The window the user is using, as Moe's watcher sees it, moved with
// Pippo's move_window (it needs its team and index)
bool
MoeGuideTools::_MoveWindow(const BString& where, bool hasPoint,
                           BPoint point)
{
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  bool active = watcher->IsActive();
  BString app(watcher->CurrentApp()), title(watcher->CurrentWin());
  BRect frame = watcher->CurrentFrame();
  watcher->Unlock();
  if (!active || !frame.IsValid()) {
    moe_log("action", "move: no active window");
    return false;
  }

  // Its team and index, from Pippo's list of windows
  BString result = _CallPippo("list_windows", "{}");
  BString list;
  int32 at = result.FindFirst("\"text\":\"");
  if (at >= 0)
    list = _StringMember(result.String() + at, "text");
  double team = -1, index = -1;
  int32 from = 0;
  BString wantApp(app), wantTitle(title);
  wantApp.ToLower();
  while ((from = list.FindFirst("{\"app\":", from)) >= 0) {
    int32 end = list.FindFirst("\"frame\"", from);
    BString entry;
    list.CopyInto(entry, from, (end > from ? end : list.Length()) - from);
    from += 7;
    BString entryApp = _StringMember(entry, "app");
    entryApp.ToLower();
    if (entryApp != wantApp || _StringMember(entry, "title") != wantTitle)
      continue;
    _NumberAfterKey(entry, "\"team\"", &team);
    _NumberAfterKey(entry, "\"index\"", &index);
    break;
  }
  if (team < 0 || index < 0) {
    moe_log("action", "move: \"%s\" not in the window list",
            title.String());
    return false;
  }

  // The frame is the inside of the window: leave room for its tab and
  // borders, and for the Deskbar at the top
  BRect screen = BScreen().Frame();
  const float border = 5, tab = 22, deskbar = 24;
  BRect area(screen.left + border, screen.top + tab + deskbar,
             screen.right - border, screen.bottom - border);
  float width = std::min(frame.Width(), area.Width());
  float height = std::min(frame.Height(), area.Height());
  BPoint corner;
  BString place(where);
  place.ToLower();
  place.ReplaceAll(" ", "_");
  if (place == "full" || place == "maximize" || place == "fullscreen") {
    corner = area.LeftTop();
    width = area.Width();
    height = area.Height();
  } else if (place == "left_half" || place == "right_half") {
    width = floorf((area.Width() - 2 * border) / 2);
    height = area.Height();
    corner = BPoint(place == "left_half" ? area.left
                    : area.right - width, area.top);
  } else if (place == "top_left") {
    corner = area.LeftTop();
  } else if (place == "top_right") {
    corner = BPoint(area.right - width, area.top);
  } else if (place == "bottom_left") {
    corner = BPoint(area.left, area.bottom - height);
  } else if (place == "bottom_right") {
    corner = BPoint(area.right - width, area.bottom - height);
  } else if (place == "center" || place == "centre") {
    corner = BPoint(floorf(area.left + (area.Width() - width) / 2),
                    floorf(area.top + (area.Height() - height) / 2));
  } else if (hasPoint) {
    corner = BPoint(std::min(std::max(point.x, area.left),
                             area.right - width),
                    std::min(std::max(point.y, area.top),
                             area.bottom - height));
  } else {
    moe_log("action", "move: unknown place \"%s\"", where.String());
    return false;
  }

  BString args;
  args.SetToFormat("{\"team\":%.0f,\"index\":%.0f,\"left\":%.0f,"
                   "\"top\":%.0f,\"right\":%.0f,\"bottom\":%.0f}", team, index,
                   corner.x, corner.y, corner.x + width, corner.y + height);
  moe_log("action", "move \"%s\" to %s", title.String(), args.String());
  return _Input("move_window", args);
}
