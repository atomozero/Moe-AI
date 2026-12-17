// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Talking to Moe without the chat window
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#include <algorithm>
#include <cstdio>
#include <Application.h>
#include <Catalog.h>
#include <MessageRunner.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>
#include "MoeDefs.h"
#include "MoeBubbleWindow.h"
#include "MoeDebugLog.h"
#include "MoeAudio.h"
#include "MoeGeminiClient.h"
#include "MoeVoice.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Voice"


static const float kMaxTextWidth = 260;
static const float kPadding = 8;
static const int32 kMaxLines = 9;
static const rgb_color kPaper = {255, 251, 238, 255};
static const rgb_color kInk = {40, 40, 40, 255};
static const rgb_color kStatusInk = {110, 90, 70, 255};
static const rgb_color kEdge = {150, 120, 90, 255};


// #pragma mark - MoeVoiceBalloon


class MoeBalloonView : public BView
{
public:
  MoeBalloonView(BRect frame)
    : BView(frame, "balloon", B_FOLLOW_ALL, B_WILL_DRAW),
      fStatus(false)
  {
    SetViewColor(B_TRANSPARENT_COLOR);
    BFont font(be_plain_font);
    font.SetSize(std::max(12.0f, font.Size()));
    SetFont(&font);
  }

  // Wraps the text and returns the size the balloon needs
  BRect SetText(const char* text, bool status)
  {
    fStatus = status;
    BFont font;
    GetFont(&font);
    if (status)
      font.SetFace(B_ITALIC_FACE);
    SetFont(&font);

    fLines.MakeEmpty();
    BString rest(text);
    float widest = 0;
    while (rest.Length() > 0 && fLines.CountStrings() < kMaxLines) {
      // as many words as fit
      int32 end = rest.Length();
      int32 newline = rest.FindFirst('\n');
      if (newline >= 0)
        end = newline;
      BString line;
      rest.CopyInto(line, 0, end);
      while (font.StringWidth(line.String()) > kMaxTextWidth) {
        int32 space = line.FindLast(' ');
        if (space <= 0) {
          // one long word: cut it
          while (line.CountChars() > 1
                 && font.StringWidth(line.String()) > kMaxTextWidth)
            line.TruncateChars(line.CountChars() - 1);
          break;
        }
        line.Truncate(space);
      }
      int32 used = line.Length();
      line.Trim();
      if (fLines.CountStrings() == kMaxLines - 1 && used < rest.Length())
        line << "\xe2\x80\xa6";
      fLines.Add(line);
      widest = std::max(widest, font.StringWidth(line.String()));
      rest.Remove(0, used);
      if (rest.Length() > 0 && (rest[0] == ' ' || rest[0] == '\n'))
        rest.Remove(0, 1);
    }

    font_height height;
    font.GetHeight(&height);
    fLineHeight = ceilf(height.ascent + height.descent + height.leading);
    fAscent = ceilf(height.ascent);
    return BRect(0, 0, ceilf(widest) + 2 * kPadding,
                 fLines.CountStrings() * fLineHeight + 2 * kPadding - 1);
  }

  virtual void Draw(BRect /*update*/)
  {
    BRect bounds(Bounds());
    SetHighColor(kPaper);
    FillRect(bounds);
    SetHighColor(kEdge);
    StrokeRect(bounds);
    SetHighColor(fStatus ? kStatusInk : kInk);
    SetLowColor(kPaper);
    for (int32 i = 0; i < fLines.CountStrings(); i++)
      DrawString(fLines.StringAt(i).String(),
                 BPoint(kPadding, kPadding + fAscent + i * fLineHeight));
  }

  virtual void MouseDown(BPoint /*where*/)
  {
    // A click on the balloon is a click on Moe
    be_app->PostMessage(MOE_VOICE_TOGGLE);
  }

private:
  BStringList fLines;
  bool        fStatus;
  float       fLineHeight;
  float       fAscent;
};


class MoeVoiceBalloon : public BWindow
{
public:
  MoeVoiceBalloon(void)
    : BWindow(BRect(0, 0, 50, 20), "Moe says", B_NO_BORDER_WINDOW_LOOK,
              B_FLOATING_ALL_WINDOW_FEEL,
              B_AVOID_FOCUS | B_NOT_MOVABLE | B_NOT_RESIZABLE
              | B_NOT_ZOOMABLE | B_NOT_MINIMIZABLE | B_NOT_CLOSABLE,
              B_ALL_WORKSPACES)
  {
    fView = new MoeBalloonView(Bounds());
    AddChild(fView);
  }

  void Say(const char* text, bool status, BRect mascot)
  {
    if (!Lock())
      return;
    BRect size = fView->SetText(text, status);
    ResizeTo(size.Width(), size.Height());

    // Above her head; below her if there is no room, or in the corner
    // when she is hidden (fullscreen window)
    BRect screen = BScreen(this).Frame();
    BPoint where;
    if (!screen.Intersects(mascot)) {
      where.Set(screen.right - size.Width() - 10,
                screen.bottom - size.Height() - 10);
    } else {
      where.x = (mascot.left + mascot.right - size.Width()) / 2;
      where.y = mascot.top - size.Height() - 6;
      if (where.y < screen.top + 2)
        where.y = mascot.bottom + 6;
    }
    where.x = std::max(screen.left + 2,
                       std::min(where.x, screen.right - size.Width() - 2));
    where.y = std::max(screen.top + 2,
                       std::min(where.y, screen.bottom - size.Height() - 2));
    MoveTo(floorf(where.x), floorf(where.y));
    fView->Invalidate();
    if (IsHidden())
      Show();
    Unlock();
  }

  void HideBalloon(void)
  {
    if (Lock()) {
      if (!IsHidden())
        Hide();
      Unlock();
    }
  }

private:
  MoeBalloonView* fView;
};


// #pragma mark - MoeVoiceController


static MoeVoiceController* sController = NULL;


MoeVoiceController*
MoeVoiceController::Controller(void)
{
  if (sController == NULL) {
    sController = new MoeVoiceController();
    sController->Run();
  }
  return sController;
}


MoeVoiceController::MoeVoiceController(void)
  : BLooper("MoeVoiceController"),
    fState(IDLE),
    fRecorder(NULL),
    fPlayer(NULL),
    fBalloon(NULL),
    fHideTimer(NULL),
    fHideSerial(0),
    fListenStart(0),
    fHeardShown(false)
{
}


MoeVoiceController::~MoeVoiceController(void)
{
  delete fHideTimer;
  delete fRecorder;
  delete fPlayer;
  if (fBalloon != NULL && fBalloon->Lock())
    fBalloon->Quit();
}


// Whether the chat is on screen: then the voice talks there, not in a
// balloon of its own
static bool
_ChatIsOpen(void)
{
  MoeBubbleWindow* chat = MoeBubbleWindow::WindowIfExists();
  if (chat == NULL || chat->LockWithTimeout(200000) != B_OK)
    return false;
  bool open = !chat->IsHidden();
  chat->Unlock();
  return open;
}


void
MoeVoiceController::_Say(const char* text, bool status)
{
  if (_ChatIsOpen()) {
    if (fBalloon != NULL)
      fBalloon->HideBalloon();
    // The answer itself comes in the transcript
    if (status) {
      BMessage line(MOE_VOICE_STATUS);
      line.AddString("text", text);
      MoeBubbleWindow::WindowIfExists()->PostMessage(&line);
    }
    return;
  }
  if (fBalloon == NULL) {
    fBalloon = new MoeVoiceBalloon();
    fBalloon->Hide();
    fBalloon->Show();    // starts its thread, still hidden
  }
  fHideSerial++;         // a pending hide is for an older text
  fBalloon->Say(text, status, fMascot);
}


void
MoeVoiceController::_HideLater(bigtime_t delay)
{
  delete fHideTimer;
  BMessage hide(MOE_VOICE_HIDE);
  hide.AddInt32("serial", fHideSerial);
  fHideTimer = new BMessageRunner(BMessenger(this), &hide, delay, 1);
}


void
MoeVoiceController::_Done(void)
{
  if (fPlayer != NULL)
    fPlayer->Stop();
  fState = IDLE;
}


void
MoeVoiceController::_Toggle(void)
{
  switch (fState) {
    case IDLE:
    {
      if (!MoeGeminiClient::HasApiKey()) {
        moe_log("voice", "no Gemini API key");
        _Say(B_TRANSLATE("To talk to me, enter a Gemini API key in "
                         "Settings, Assistant"), true);
        _HideLater(8000000);
        return;
      }
      if (fRecorder == NULL)
        fRecorder = new MoeVoiceRecorder(BMessenger(this));
      status_t status = fRecorder->Start();
      if (status != B_OK) {
        moe_log("voice", "microphone: %s", strerror(status));
        BString text(B_TRANSLATE("I can't use the microphone"));
        text << " (" << strerror(status) << ")";
        _Say(text.String(), true);
        _HideLater(5000000);
        return;
      }
      fState = LISTENING;
      fListenStart = system_time();
      fHeardShown = false;
      moe_log("voice", "listening");
      _Say(B_TRANSLATE("I'm listening..."), true);
      break;
    }

    case LISTENING:
      // Done talking before the pause was noticed
      _Heard();
      break;

    case THINKING:
      break;

    case SPEAKING:
      moe_log("voice", "stopped by a click");
      _Done();
      if (fBalloon != NULL)
        fBalloon->HideBalloon();
      break;
  }
}


void
MoeVoiceController::_Heard(void)
{
  if (fState != LISTENING || fRecorder == NULL)
    return;

  BMallocIO pcm;
  bool speech = fRecorder->Finish(pcm);
  moe_log("voice", "listened %.1f s, %.1f s of audio, %s",
          (system_time() - fListenStart) / 1000000.0,
          pcm.BufferLength() / (2.0 * MoeVoiceRecorder::kRate),
          speech ? "speech" : "nothing heard");
  if (!speech) {
    fState = IDLE;
    _Say(B_TRANSLATE("I didn't hear anything."), true);
    _HideLater(2500000);
    return;
  }

  fState = THINKING;
  _Say(B_TRANSLATE("Let me think..."), true);

  BMessage ask(MOE_VOICE_ASK);
  ask.AddData("pcm", B_RAW_TYPE, pcm.Buffer(), pcm.BufferLength());
  ask.AddMessenger("reply_to", BMessenger(this));
  MoeGeminiClient::Client()->PostMessage(&ask);
}


void
MoeVoiceController::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case MOE_VOICE_TOGGLE:
    {
      moe_log("voice", "click");
      BRect frame;
      if (msg->FindRect("mascot_frame", &frame) == B_OK)
        fMascot = frame;
      _Toggle();
      break;
    }

    case MOE_VOICE_HEARD:
      _Heard();
      break;

    case MOE_VOICE_CANCEL:
      // A double click (the chat opens): forget what was recorded
      if (fState == LISTENING) {
        BMallocIO discarded;
        fRecorder->Finish(discarded);
        fState = IDLE;
        moe_log("voice", "listening cancelled (double click)");
      }
      // The chat opens: the voice goes on there
      if (fBalloon != NULL)
        fBalloon->HideBalloon();
      break;

    case MOE_VOICE_PROGRESS:
    {
      const char* heard;
      if (fState == THINKING && msg->FindString("heard", &heard) == B_OK) {
        // Transcribed before the answer (local server): show it now
        BMessage transcript(MOE_VOICE_TRANSCRIPT);
        transcript.AddString("heard", heard);
        be_app->PostMessage(&transcript);
        fHeardShown = true;
        break;
      }
      const char* tool;
      if (fState != THINKING || msg->FindString("tool", &tool) != B_OK)
        break;
      if (strcmp(tool, "point_at") == 0)
        _Say(B_TRANSLATE("Look here..."), true);
      else if (strncmp(tool, "screenshot", 10) == 0)
        _Say(B_TRANSLATE("Let me look at the screen..."), true);
      break;
    }

    case MOE_VOICE_REPLY:
    {
      const char* text;
      if (fState != THINKING || msg->FindString("text", &text) != B_OK)
        break;
      fState = SPEAKING;
      fAnswer = text;
      {
        // Written down in the chat too
        BMessage transcript(*msg);
        transcript.what = MOE_VOICE_TRANSCRIPT;
        if (fHeardShown)
          transcript.RemoveName("heard");
        be_app->PostMessage(&transcript);   // the chat is made there
      }
      _Say(text, false);
      break;
    }

    case MOE_VOICE_AUDIO:
    {
      if (fState != SPEAKING)
        break;
      const void* wav;
      ssize_t size;
      status_t status = B_ERROR;
      if (msg->FindData("wav", B_RAW_TYPE, &wav, &size) == B_OK) {
        if (fPlayer == NULL)
          fPlayer = new MoeVoicePlayer(BMessenger(this));
        status = fPlayer->Play(wav, size);
        if (status != B_OK)
          moe_log("voice", "cannot play: %s", strerror(status));
        else
          moe_log("voice", "speaking (%ld bytes of audio)", (long)size);
      }
      if (status != B_OK) {
        // No voice: leave the text up long enough to be read
        _HideLater(std::max((bigtime_t)5000000,
                            (bigtime_t)fAnswer.CountChars() * 70000));
        fState = IDLE;
      }
      break;
    }

    case MOE_VOICE_PLAYED:
      if (fState == SPEAKING) {
        moe_log("voice", "done speaking");
        _Done();
        _HideLater(4000000);
      }
      break;

    case MOE_VOICE_ERROR:
    {
      const char* error;
      if (fState != THINKING || msg->FindString("error", &error) != B_OK)
        break;
      moe_log("voice", "error: %s", error);
      fState = IDLE;
      _Say(error, true);
      _HideLater(7000000);
      break;
    }

    case MOE_VOICE_HIDE:
    {
      int32 serial;
      if (msg->FindInt32("serial", &serial) == B_OK
          && serial == fHideSerial && fBalloon != NULL
          && (fState == IDLE || fState == SPEAKING))
        fBalloon->HideBalloon();
      break;
    }

    default:
      BLooper::MessageReceived(msg);
      break;
  }
}
