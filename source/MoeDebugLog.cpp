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

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/time.h>
#include <Autolock.h>
#include <Button.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <Clipboard.h>
#include <Directory.h>
#include <File.h>
#include <LayoutBuilder.h>
#include <Locker.h>
#include <ScrollView.h>
#include <StringList.h>
#include <TextView.h>
#include <Window.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "DebugLog"


static const int32 kKeptLines = 2000;
static const int32 kShownBytes = 400000;

enum {
  kMsgLogLine = 'MlgL',
  kMsgClear   = 'MlgC',
  kMsgCopy    = 'MlgY',
  kMsgFollow  = 'MlgF'
};


class MoeDebugWindow;

static BLocker sLock("MoeDebugLog");
static BStringList sLines;
static MoeDebugWindow* sWindow = NULL;
static bool sEnabled = false;


static void
_WriteSetting(bool enabled)
{
  create_directory(MOE_CONFIG_DIRECTORY, 0755);
  BString path(MOE_CONFIG_DIRECTORY);
  path << "debug_window";
  BFile file(path.String(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (file.InitCheck() == B_OK)
    file.Write(enabled ? "1" : "0", 1);
}


static bool
_ReadSetting(void)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << "debug_window";
  BFile file(path.String(), B_READ_ONLY);
  char c = '0';
  if (file.InitCheck() == B_OK)
    file.Read(&c, 1);
  return c == '1';
}


// #pragma mark - MoeDebugWindow


class MoeDebugWindow : public BWindow
{
public:
  MoeDebugWindow(void)
    : BWindow(BRect(60, 60, 700, 420), B_TRANSLATE("Moe-AI activity"),
              B_TITLED_WINDOW, B_AUTO_UPDATE_SIZE_LIMITS
              | B_ASYNCHRONOUS_CONTROLS, B_ALL_WORKSPACES),
      fFollow(true)
  {
    fText = new BTextView("log");
    fText->MakeEditable(false);
    fText->SetStylable(false);
    BFont font(be_fixed_font);
    font.SetSize(std::max(10.0f, be_plain_font->Size() - 1));
    fText->SetFontAndColor(&font);
    fText->SetWordWrap(false);
    fText->SetInsets(4, 2, 4, 2);
    BScrollView* scroll = new BScrollView("scroll", fText, 0, true, true);

    fFollowBox = new BCheckBox("follow", B_TRANSLATE("Follow new lines"),
                               new BMessage(kMsgFollow));
    fFollowBox->SetValue(B_CONTROL_ON);

    BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_HALF_ITEM_SPACING)
      .SetInsets(B_USE_HALF_ITEM_INSETS)
      .Add(scroll)
      .AddGroup(B_HORIZONTAL)
        .Add(fFollowBox)
        .AddGlue()
        .Add(new BButton(B_TRANSLATE("Copy all"), new BMessage(kMsgCopy)))
        .Add(new BButton(B_TRANSLATE("Clear"), new BMessage(kMsgClear)))
      .End()
    .End();

    // What happened before the window was opened
    BString text;
    {
      BAutolock lock(sLock);
      for (int32 i = 0; i < sLines.CountStrings(); i++)
        text << sLines.StringAt(i) << "\n";
    }
    fText->SetText(text.String());
    _ScrollToEnd();
  }

  virtual bool QuitRequested(void)
  {
    // Closing the window turns it off, as the setting does
    {
      BAutolock lock(sLock);
      if (sWindow == this) {
        sWindow = NULL;
        sEnabled = false;
      }
    }
    _WriteSetting(false);
    return true;
  }

  virtual void MessageReceived(BMessage* msg)
  {
    switch (msg->what) {
      case kMsgLogLine:
      {
        const char* line;
        if (msg->FindString("line", &line) != B_OK)
          break;
        BString add(line);
        add << "\n";
        fText->Insert(fText->TextLength(), add.String(), add.Length());
        if (fText->TextLength() > kShownBytes) {
          // drop the oldest quarter, at a line start
          int32 cut = kShownBytes / 4;
          const char* all = fText->Text();
          while (cut < fText->TextLength() && all[cut - 1] != '\n')
            cut++;
          fText->Delete(0, cut);
        }
        if (fFollow)
          _ScrollToEnd();
        break;
      }

      case kMsgClear:
        fText->SetText("");
        {
          BAutolock lock(sLock);
          sLines.MakeEmpty();
        }
        break;

      case kMsgCopy:
        if (be_clipboard->Lock()) {
          be_clipboard->Clear();
          BMessage* clip = be_clipboard->Data();
          clip->AddData("text/plain", B_MIME_TYPE, fText->Text(),
                        fText->TextLength());
          be_clipboard->Commit();
          be_clipboard->Unlock();
        }
        break;

      case kMsgFollow:
        fFollow = fFollowBox->Value() == B_CONTROL_ON;
        if (fFollow)
          _ScrollToEnd();
        break;

      default:
        BWindow::MessageReceived(msg);
        break;
    }
  }

private:
  void _ScrollToEnd(void)
  {
    fText->ScrollToOffset(fText->TextLength());
  }

  BTextView* fText;
  BCheckBox* fFollowBox;
  bool       fFollow;
};


// An API key that slipped into a message is not written: Google's
// begin with AIza, Anthropic's with sk-ant-. What follows is hidden.
static void
_HideKeys(char* message)
{
  static const char* kStarts[] = { "AIza", "sk-ant-", NULL };
  for (int i = 0; kStarts[i] != NULL; i++) {
    size_t prefix = strlen(kStarts[i]);
    for (char* at = strstr(message, kStarts[i]); at != NULL;
         at = strstr(at + prefix, kStarts[i])) {
      char* end = at + prefix;
      while (isalnum((unsigned char)*end) || *end == '_' || *end == '-')
        end++;
      if (end - at - prefix < 16)
        continue;                     // a word, not a key
      const char* hidden = "(hidden)";
      memmove(at + prefix + strlen(hidden), end, strlen(end) + 1);
      memcpy(at + prefix, hidden, strlen(hidden));
    }
  }
}


// #pragma mark - API


void
moe_log(const char* source, const char* format, ...)
{
  char message[1024];
  va_list args;
  va_start(args, format);
  vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  _HideKeys(message);

  struct timeval now;
  gettimeofday(&now, NULL);
  struct tm local;
  localtime_r(&now.tv_sec, &local);
  BString line;
  line.SetToFormat("%02d:%02d:%02d.%03d  %-8s %s", local.tm_hour,
                   local.tm_min, local.tm_sec, (int)(now.tv_usec / 1000),
                   source, message);
  fprintf(stderr, "%s\n", line.String());

  BAutolock lock(sLock);
  sLines.Add(line);
  if (sLines.CountStrings() > kKeptLines)
    sLines.Remove(0, sLines.CountStrings() - kKeptLines);
  if (sWindow != NULL) {
    BMessage add(kMsgLogLine);
    add.AddString("line", line);
    sWindow->PostMessage(&add);
  }
}


void
MoeDebugLog::SetWindowEnabled(bool enabled)
{
  MoeDebugWindow* window = NULL;
  {
    BAutolock lock(sLock);
    if (enabled == sEnabled)
      return;
    sEnabled = enabled;
    // the window is created without the lock held: it reads the lines
    if (!enabled) {
      window = sWindow;
      sWindow = NULL;
    }
  }
  _WriteSetting(enabled);

  if (enabled) {
    MoeDebugWindow* created = new MoeDebugWindow();
    {
      BAutolock lock(sLock);
      sWindow = created;
    }
    created->Show();
    moe_log("debug", "activity window opened");
  } else if (window != NULL) {
    if (window->Lock())
      window->Quit();
  }
}


bool
MoeDebugLog::IsWindowEnabled(void)
{
  BAutolock lock(sLock);
  return sEnabled;
}


void
MoeDebugLog::RestoreWindow(void)
{
  if (_ReadSetting())
    SetWindowEnabled(true);
}
