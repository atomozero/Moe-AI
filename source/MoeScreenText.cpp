/*
 * MoeScreenText: the screen in words, for a model that does not see it.
 */
#include "MoeScreenText.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <Application.h>
#include <Entry.h>
#include <Font.h>
#include <Menu.h>
#include <Message.h>
#include <Messenger.h>
#include <Roster.h>
#include <Screen.h>
#include <MessengerPrivate.h>
#include <WindowInfo.h>
#include "MoeDebugLog.h"
#include "MoeDefs.h"
#include "MoeSystemTools.h"

using MoeScreenText::Item;


namespace {

const bigtime_t kTimeout = 250000;    // per message
const int32 kMaxViews = 150;
const int32 kMaxMenuItems = 120;
const int32 kMaxPerMenu = 20;         // items listed of one menu
const int32 kMaxTextBytes = 900;      // of a text view, start and end
const size_t kMaxSubmenus = 6;        // more are a list, like the fonts
const int32 kDesktopFeel = 1024;      // Tracker's desktop window
const int32 kScreenSaverFeel = 1026;  // the screen saver's window
const int32 kLastModalFeel = 3;       // B_MODAL_ALL_WINDOW_FEEL
const int32 kLastFloatingFeel = 6;    // B_FLOATING_ALL_WINDOW_FEEL
const char* kDeskbar = "application/x-vnd.Be-TSKB";
const char* kTracker = "application/x-vnd.Be-TRAK";

std::vector<Item> sItems;


// Scripting messages to one window, within the time left
struct Window {
  BMessenger messenger;
  bigtime_t  deadline;
  int32      messages;

  bool Ask(BMessage& msg, BMessage& reply)
  {
    if (system_time() > deadline)
      return false;
    messages++;
    if (messenger.SendMessage(&msg, &reply, kTimeout, kTimeout) != B_OK)
      return false;
    int32 error;
    if (reply.FindInt32("error", &error) == B_OK && error != B_OK)
      return false;
    return reply.what == B_REPLY;
  }
};


// Specifiers go innermost first: the property, then the views from the
// deepest up to the window
void
_ViewPath(BMessage& msg, const char* property, const int32* path,
          int depth)
{
  msg.AddSpecifier(property);
  for (int i = depth - 1; i >= 0; i--)
    msg.AddSpecifier("View", path[i]);
}


// The item itself (when item), then the submenus that hold it, then the
// menu bar
void
_MenuPath(BMessage& msg, const std::vector<int32>& path, bool item)
{
  int i = (int)path.size() - 1;
  if (item && i >= 0)
    msg.AddSpecifier("MenuItem", path[i--]);
  for (; i >= 0; i--)
    msg.AddSpecifier("Menu", path[i]);
  msg.AddSpecifier("MenuBar");
}


// A label as the model sees it: one line, no quotes, not too long
BString
_Clean(const char* text)
{
  BString out(text);
  out.ReplaceAll('\n', ' ');
  out.ReplaceAll('"', '\'');
  out.Trim();
  if (out.CountChars() > 40) {
    out.TruncateChars(39);
    out << "\xe2\x80\xa6";
  }
  return out;
}


BString
_Kind(const BMessage& suites)
{
  const char* suite;
  for (int32 i = 0; suites.FindString("suites", i, &suite) == B_OK; i++) {
    if (strncmp(suite, "suite/vnd.Be-", 13) != 0)
      continue;
    const char* kind = suite + 13;
    if (strcmp(kind, "view") == 0 || strcmp(kind, "handler") == 0)
      continue;
    if (strcmp(kind, "text-view") == 0)
      return "text";
    if (strstr(kind, "list-view") != NULL)
      return "list";
    return kind;
  }
  return BString();
}


// A range of a text view's text, by bytes; the property takes no other
// specifier
static bool
_TextRange(Window& window, const int32* path, int depth, int32 from,
           int32 length, BString& out)
{
  BMessage get(B_GET_PROPERTY), reply;
  get.AddSpecifier("Text", from, length);
  for (int i = depth - 1; i >= 0; i--)
    get.AddSpecifier("View", path[i]);
  const char* value;
  if (!window.Ask(get, reply) || reply.FindString("result", &value) != B_OK)
    return false;
  out = value;
  return true;
}


// Whole characters only, at both ends of a piece cut by bytes
static void
_WholeChars(BString& text)
{
  int32 start = 0;
  while (start < text.Length() && ((unsigned char)text[start] >> 6) == 0x2)
    start++;
  text.Remove(0, start);
  int32 end = text.Length();
  int32 lead = end - 1;
  while (lead >= 0 && ((unsigned char)text[lead] >> 6) == 0x2)
    lead--;
  if (lead >= 0 && (unsigned char)text[lead] >= 0xc0) {
    unsigned char c = text[lead];
    int32 size = (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xe ? 3 : 4;
    if (lead + size > end)
      text.Truncate(lead);
  }
}


// What a text view of several lines holds, so that the model can write
// in the right place and knows what is there: the start and the end of
// a long text, and where the cursor is. Fields of one line are left
// out: a password is typed in one.
BString
_TextContent(Window& window, const int32* path, int depth, BRect frame)
{
  if (frame.Height() < 40)
    return BString();
  BMessage count(B_COUNT_PROPERTIES), reply;
  _ViewPath(count, "Text", path, depth);
  int32 bytes = 0;
  if (!window.Ask(count, reply) || reply.FindInt32("result", &bytes) != B_OK)
    return BString();
  BString shown;
  if (bytes <= kMaxTextBytes) {
    if (bytes > 0 && !_TextRange(window, path, depth, 0, bytes, shown))
      return BString();
  } else {
    BString head, tail;
    if (!_TextRange(window, path, depth, 0, kMaxTextBytes * 2 / 3, head)
        || !_TextRange(window, path, depth, bytes - kMaxTextBytes / 3,
                       kMaxTextBytes / 3, tail))
      return BString();
    _WholeChars(head);
    _WholeChars(tail);
    shown << head << " [\xe2\x80\xa6] " << tail;
  }
  shown.ReplaceAll("\\", "\\\\");
  shown.ReplaceAll("\n", "\\n");
  shown.ReplaceAll("\"", "\\\"");
  BString out;
  out << ", " << bytes << " bytes";
  if (bytes > 0)
    out << ": \"" << shown << "\"";
  BMessage selection(B_GET_PROPERTY);
  _ViewPath(selection, "selection", path, depth);
  reply.MakeEmpty();
  int32 from, to;
  if (window.Ask(selection, reply)
      && reply.FindInt32("result", 0, &from) == B_OK
      && reply.FindInt32("result", 1, &to) == B_OK) {
    if (from == to) {
      if (from <= 0)
        out << " (cursor at the start)";
      else if (from >= bytes)
        out << " (cursor at the end)";
      else
        out << " (cursor at byte " << from << ")";
    } else {
      out << " (bytes " << from << " to " << to << " selected)";
    }
  }
  return out;
}


struct Walk {
  Window& window;
  BString text;
  int32   views;
  int32   controls;
  BRect   menuBar;
  team_id team;
  port_id port;
  int32   token;

  void Views(int32* path, int depth, BPoint origin, BRect clip)
  {
    BMessage count(B_COUNT_PROPERTIES), reply;
    _ViewPath(count, "View", path, depth);
    int32 children = 0;
    if (!window.Ask(count, reply)
        || reply.FindInt32("result", &children) != B_OK)
      return;
    for (int32 i = 0; i < children && views < kMaxViews; i++) {
      path[depth] = i;
      views++;
      BMessage get(B_GET_PROPERTY);
      _ViewPath(get, "Frame", path, depth + 1);
      BRect frame;
      reply.MakeEmpty();
      if (!window.Ask(get, reply)
          || reply.FindRect("result", &frame) != B_OK)
        continue;
      BRect screen = frame.OffsetByCopy(origin);
      if (!screen.Intersects(clip) || screen.Width() < 4
          || screen.Height() < 4)
        continue;
      BMessage hidden(B_GET_PROPERTY);
      _ViewPath(hidden, "Hidden", path, depth + 1);
      bool isHidden = false;
      reply.MakeEmpty();
      if (window.Ask(hidden, reply))
        reply.FindBool("result", &isHidden);
      if (isHidden)
        continue;

      BMessage suites(B_GET_PROPERTY);
      _ViewPath(suites, "Suites", path, depth + 1);
      reply.MakeEmpty();
      BString kind;
      if (window.Ask(suites, reply))
        kind = _Kind(reply);
      if (kind == "menu" && !menuBar.IsValid())
        menuBar = screen & clip;
      // Menus come apart; scroll bars say nothing useful
      bool skip = kind.Length() == 0 || kind == "menu"
        || kind.FindFirst("scroll") >= 0;
      if (!skip) {
        BString label;
        BMessage getLabel(B_GET_PROPERTY);
        _ViewPath(getLabel, "Label", path, depth + 1);
        reply.MakeEmpty();
        const char* value;
        if (window.Ask(getLabel, reply)
            && reply.FindString("result", &value) == B_OK)
          label = _Clean(value);
        if (label.Length() == 0) {
          BMessage getName(B_GET_PROPERTY);
          _ViewPath(getName, "InternalName", path, depth + 1);
          reply.MakeEmpty();
          if (window.Ask(getName, reply)
              && reply.FindString("result", &value) == B_OK)
            label = _Clean(value);
        }
        Item item;
        item.id.SetToFormat("c%d", (int)++controls);
        item.label = label;
        item.frame = screen & clip;
        item.team = team;
        item.port = port;
        item.token = token;
        sItems.push_back(item);
        text << " " << item.id << " " << kind;
        if (label.Length() > 0)
          text << " \"" << label << "\"";
        if (kind == "text")
          text << _TextContent(window, path, depth + 1, screen & clip);
        text << "\n";
      }
      if (depth < 10)
        Views(path, depth + 1, screen.LeftTop(), screen & clip);
    }
  }
};


struct Menus {
  Window& window;
  BString text;
  int32   items;
  std::vector<BString> titles;   // of the menu bar
  team_id team;
  port_id port;
  int32   token;

  // One line for each menu: its name, then its commands with their ids;
  // submenus after it
  void Menu(std::vector<int32>& path, const BString& name)
  {
    BMessage count(B_COUNT_PROPERTIES), reply;
    count.AddSpecifier("MenuItem");
    _MenuPath(count, path, false);
    int32 n = 0;
    if (!window.Ask(count, reply) || reply.FindInt32("result", &n) != B_OK)
      return;
    BString line;
    std::vector<std::pair<int32, BString> > submenus;
    int32 listed = 0;
    for (int32 i = 0; i < n && items < kMaxMenuItems; i++) {
      path.push_back(i);
      BMessage get(B_GET_PROPERTY), labelReply;
      get.AddSpecifier("Label");
      _MenuPath(get, path, true);
      const char* value;
      BString label;
      if (window.Ask(get, labelReply)
          && labelReply.FindString("result", &value) == B_OK)
        label = _Clean(value);
      if (path.size() == 1)
        titles.push_back(label);
      if (label.Length() > 0) {
        // A submenu answers how many items it has
        BMessage sub(B_COUNT_PROPERTIES), subReply;
        sub.AddSpecifier("MenuItem");
        _MenuPath(sub, path, false);
        int32 subCount = 0;
        if (path.size() < 3 && window.Ask(sub, subReply)
            && subReply.FindInt32("result", &subCount) == B_OK
            && subCount > 0) {
          submenus.push_back(std::make_pair(i, label));
        } else if (path.size() > 1 && listed++ < kMaxPerMenu) {
          Item item;
          item.id.SetToFormat("m%d", (int)++items);
          item.label = label;
          item.team = team;
          item.port = port;
          item.token = token;
          item.menu = path;
          sItems.push_back(item);
          line << (line.Length() > 0 ? ", " : "") << item.id << " "
               << label;
          BMessage enabled(B_GET_PROPERTY), enabledReply;
          enabled.AddSpecifier("Enabled");
          _MenuPath(enabled, path, true);
          bool on = true;
          if (window.Ask(enabled, enabledReply)
              && enabledReply.FindBool("result", &on) == B_OK && !on)
            line << " (off)";
        }
      }
      path.pop_back();
    }
    // Many submenus are a list of choices (fonts, sizes): their names
    // only
    if (submenus.size() > kMaxSubmenus && path.size() > 0) {
      for (size_t i = 0; i < submenus.size() && i < kMaxPerMenu; i++)
        line << (line.Length() > 0 ? ", " : "") << submenus[i].second
             << " >";
      submenus.clear();
    }
    if (listed > kMaxPerMenu)
      line << ", \xe2\x80\xa6";
    if (line.Length() > 0)
      text << " " << name << ": " << line << "\n";
    for (size_t i = 0; i < submenus.size(); i++) {
      path.push_back(submenus[i].first);
      BString subName(name);
      subName << (subName.Length() > 0 ? " > " : "") << submenus[i].second;
      Menu(path, subName);
      path.pop_back();
    }
  }
};


BString
_AppName(team_id team)
{
  app_info info;
  if (be_roster->GetRunningAppInfo(team, &info) != B_OK)
    return "?";
  return info.ref.name;
}

}	// namespace


BString
MoeScreenText::Describe(bigtime_t budget)
{
  bigtime_t start = system_time();
  sItems.clear();
  BRect screen = BScreen().Frame();
  BString text;
  text.SetToFormat("Screen %.0fx%.0f. Windows, the front one first:\n",
                   screen.Width() + 1, screen.Height() + 1);

  int32* tokens = NULL;
  int32 count = 0;
  if (BPrivate::get_window_order(current_workspace(), &tokens, &count)
      != B_OK) {
    moe_log("screen", "no window list");
    return BString();
  }
  team_id self = be_app->Team();
  bool saver = false;
  client_window_info* front = NULL;
  BString frontId;
  int32 windows = 0;
  for (int32 i = 0; i < count; i++) {
    client_window_info* info = get_window_info(tokens[i]);
    if (info == NULL)
      continue;
    BRect frame(info->window_left, info->window_top, info->window_right,
                info->window_bottom);
    if (info->feel == kScreenSaverFeel && info->show_hide_level <= 0)
      saver = true;
    // Menus, tool tips and the desktop are not windows to talk about
    if (info->team == self || info->show_hide_level > 0 || info->is_mini
        || (int32)info->feel > kLastFloatingFeel
        || !frame.Intersects(screen)) {
      free(info);
      continue;
    }
    app_info appInfo;
    bool known = be_roster->GetRunningAppInfo(info->team, &appInfo)
        == B_OK;
    if (known && strcmp(appInfo.signature, MOE_APP_SIGNATURE) == 0) {
      free(info);
      continue;
    }
    bool deskbar = known && strcmp(appInfo.signature, kDeskbar) == 0;
    Item item;
    item.id.SetToFormat("w%d", (int)++windows);
    item.label = _Clean(info->name);
    item.frame = frame & screen;
    item.team = info->team;
    item.port = info->client_port;
    item.token = info->client_token;
    sItems.push_back(item);
    text << " " << item.id << " " << _AppName(info->team);
    if (!deskbar)
      text << " \"" << item.label << "\"";
    if (front == NULL && !deskbar
        && (int32)info->feel <= kLastModalFeel) {
      frontId = item.id;
      text << " (front)";
      front = info;
    } else {
      free(info);
    }
    text << "\n";
  }
  free(tokens);
  if (saver)
    text << "The screen saver is on: the windows are behind it.\n";
  if (front == NULL) {
    text << "No window is open.\n";
    return text;
  }

  Window window;
  BMessenger::Private(window.messenger).SetTo(front->team,
    front->client_port, front->client_token);
  window.deadline = start + budget;
  window.messages = 0;
  BRect frame(front->window_left, front->window_top, front->window_right,
              front->window_bottom);

  Walk walk = { window, BString(), 0, 0, BRect(), front->team,
                front->client_port, front->client_token };
  int32 path[16];
  walk.Views(path, 0, frame.LeftTop(), frame & screen);
  if (walk.text.Length() > 0)
    text << "Controls of " << frontId << ":\n" << walk.text;

  // A Tracker window shows a folder: its files, which "open" can take
  app_info frontApp;
  if (be_roster->GetRunningAppInfo(front->team, &frontApp) == B_OK
      && strcmp(frontApp.signature, kTracker) == 0 && front->name[0] == '/') {
    BString files;
    MoeSystemTools::List(front->name, files);
    text << "Folder shown in " << frontId << ": " << files << "\n";
  }

  Menus menus = { window, BString(), 0, std::vector<BString>(),
                  front->team, front->client_port, front->client_token };
  std::vector<int32> menuPath;
  menus.Menu(menuPath, BString());
  if (menus.text.Length() > 0)
    text << "Menus of " << frontId << " (an m id runs that command):\n"
         << menus.text;
  // Where each menu's title is, about: to point at a menu command
  if (walk.menuBar.IsValid() && !menus.titles.empty()) {
    menu_info info;
    BFont font(be_plain_font);
    if (get_menu_info(&info) == B_OK) {
      font.SetFamilyAndStyle(info.f_family, info.f_style);
      font.SetSize(info.font_size);
    }
    std::vector<float> centers;
    float x = walk.menuBar.left;
    for (size_t i = 0; i < menus.titles.size(); i++) {
      float width = font.StringWidth(menus.titles[i].String()) + 16;
      centers.push_back(x + width / 2);
      x += width;
    }
    float y = (walk.menuBar.top + walk.menuBar.bottom) / 2;
    for (size_t i = 0; i < sItems.size(); i++) {
      if (!sItems[i].menu.empty()
          && (size_t)sItems[i].menu[0] < centers.size()) {
        float cx = centers[sItems[i].menu[0]];
        sItems[i].hint.Set(cx - 2, y - 2, cx + 2, y + 2);
      }
    }
  }
  free(front);

  bool late = system_time() > window.deadline;
  moe_log("screen", "%d windows, %d controls, %d menu items: %d messages, "
          "%.0f ms%s", (int)windows, (int)walk.controls, (int)menus.items,
          (int)window.messages, (system_time() - start) / 1000.0,
          late ? " (stopped: too slow)" : "");
  return text;
}


bool
MoeScreenText::Find(const BString& id, Item* item)
{
  BString want(id);
  want.Trim();
  want.ToLower();
  for (size_t i = 0; i < sItems.size(); i++) {
    if (sItems[i].id == want) {
      *item = sItems[i];
      return true;
    }
  }
  return false;
}


status_t
MoeScreenText::RunMenu(const Item& item)
{
  if (item.menu.empty())
    return B_BAD_VALUE;
  BMessenger messenger;
  BMessenger::Private(messenger).SetTo(item.team, item.port, item.token);
  // The menu may have changed since it was read: the same command, or
  // nothing
  BMessage get(B_GET_PROPERTY), labelReply;
  get.AddSpecifier("Label");
  _MenuPath(get, item.menu, true);
  const char* now;
  if (messenger.SendMessage(&get, &labelReply, kTimeout, kTimeout) != B_OK
      || labelReply.FindString("result", &now) != B_OK
      || _Clean(now) != item.label)
    return B_MISMATCHED_VALUES;
  BMessage run(B_EXECUTE_PROPERTY), reply;
  _MenuPath(run, item.menu, true);
  status_t status = messenger.SendMessage(&run, &reply, kTimeout,
                                          kTimeout);
  int32 error;
  if (status == B_OK && reply.FindInt32("error", &error) == B_OK)
    status = error;
  return status;
}


status_t
MoeScreenText::Activate(const Item& item)
{
  BMessenger messenger;
  BMessenger::Private(messenger).SetTo(item.team, item.port, item.token);
  BMessage activate(B_SET_PROPERTY), reply;
  activate.AddSpecifier("Active");
  activate.AddBool("data", true);
  status_t status = messenger.SendMessage(&activate, &reply, kTimeout,
                                          kTimeout);
  int32 error;
  if (status == B_OK && reply.FindInt32("error", &error) == B_OK)
    status = error;
  return status;
}


BString
MoeScreenText::DangerousControl(void)
{
  for (size_t i = 0; i < sItems.size(); i++) {
    if (sItems[i].id.StartsWith("c") && IsDangerous(sItems[i].label))
      return sItems[i].label;
  }
  return BString();
}


bool
MoeScreenText::IsDangerous(const BString& label)
{
  static const char* kWords[] = {
    "cestino", "trash", "elimin", "delete", "cancell", "rimuov", "remove",
    "esci", "quit", "exit", "chiud", "close", "salva", "save", "sostitu",
    "replace", "svuota", "empty", "sovrascriv", "overwrite", "formatt",
    "format", "termina", "kill", "spegni", "shut down", "riavvia",
    "restart", "sposta", "move", "disinstall", "uninstall",
    // what goes to other people or costs money
    "invia", "send", "rispondi", "reply", "inoltra", "forward",
    "pubblica", "publish", "paga", "payment", "acquista", "compra", "buy",
    "checkout", "conferma ordine", "place order", "trasferisc", "transfer",
    "accedi", "login", "log in", "sign in", NULL };
  BString text(label);
  text.ToLower();
  for (int i = 0; kWords[i] != NULL; i++) {
    if (text.FindFirst(kWords[i]) >= 0)
      return true;
  }
  return false;
}
