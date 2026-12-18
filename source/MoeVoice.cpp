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
#include <Handler.h>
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
#include "MoeWake.h"
#include "MoeReminders.h"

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


// Passes the answers to one question on to the controller
class MoeAskHandler : public BHandler
{
public:
  MoeAskHandler() : BHandler("ask") {}
  virtual void MessageReceived(BMessage* msg)
  {
    Looper()->MessageReceived(msg);
  }
};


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
    fHeardShown(false),
    fWake(NULL),
    fWakeThreshold(0),
    fWakeOn(false),
    fWakePending(false),
    fFromWake(false),
    fListenAgain(false),
    fContinued(false),
    fLightOn(false),
    fReminderTimer(NULL),
    fWakeError(B_OK),
    fAsk(NULL)
{
  BMessage check(MOE_REMINDER_CHECK);
  fReminderTimer = new BMessageRunner(BMessenger(this), &check,
                                      10 * 1000000LL);
}


MoeVoiceController::~MoeVoiceController(void)
{
  delete fHideTimer;
  delete fReminderTimer;
  delete fWake;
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
MoeVoiceController::_Toggle(bool wake)
{
  if (wake && fState == SPEAKING) {
    // "Hey Moe" while she talks: stop, and listen to the new question
    moe_log("voice", "stopped by the wake word");
    _Done();
  }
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
      // One of them at a time on the microphone
      if (fWake != NULL)
        fWake->Stop();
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
      // A local model can load while the user speaks
      MoeGeminiClient::Client()->PostMessage(MOE_LOCAL_WARM);
      break;
    }

    case LISTENING:
      // Done talking before the pause was noticed
      _Heard();
      break;

    case THINKING:
      _Stop(wake ? "wake word" : "click");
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
  if (fFromWake) {
    // Whether the wake word was meant: a question follows it
    MoeWake::History(speech ? "after\tspeech" : "after\tsilence");
    fFromWake = false;
  }
  if (!speech) {
    fState = IDLE;
    _Say(B_TRANSLATE("I didn't hear anything."), true);
    _HideLater(2500000);
    return;
  }

  fState = THINKING;
  _Say(B_TRANSLATE("Let me think..."), true);

  // The answers come through a handler of this question only
  if (fAsk != NULL) {
    RemoveHandler(fAsk);
    delete fAsk;
  }
  fAsk = new MoeAskHandler();
  AddHandler(fAsk);
  BMessage ask(MOE_VOICE_ASK);
  // Only words heard right after dictated ones are dictated too
  ask.AddBool("continued", fContinued);
  fContinued = false;
  ask.AddData("pcm", B_RAW_TYPE, pcm.Buffer(), pcm.BufferLength());
  ask.AddMessenger("reply_to", BMessenger(fAsk));
  MoeGeminiClient::Client()->PostMessage(&ask);
}


void
MoeVoiceController::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case MOE_VOICE_TOGGLE:
    {
      bool wake = msg->GetBool("wake", false);
      moe_log("voice", wake ? "wake word" : "click");
      fWakePending = false;
      fFromWake = wake && fState == IDLE;
      BRect frame;
      if (msg->FindRect("mascot_frame", &frame) == B_OK)
        fMascot = frame;
      _Toggle(wake);
      break;
    }

    case MOE_VOICE_HEARD:
      _Heard();
      break;

    case MOE_WAKE_SEGMENT:
      _WakeSegment(msg);
      break;

    case MOE_WAKE_RELOAD:
      fWakeOn = MoeWake::IsEnabled();
      if (!MoeWake::Load(fWakeWords, &fWakeThreshold))
        fWakeWords.clear();
      fWakeError = B_OK;
      moe_log("wake", "%s, %d recordings, threshold %.2f",
              fWakeOn ? "on" : "off", (int)fWakeWords.size(),
              fWakeThreshold);
      break;

    case MOE_WAKE_RECORD:
      if (msg->GetBool("start", false))
        msg->FindMessenger("reply_to", &fRecordTo);
      else
        fRecordTo = BMessenger();
      fWakeError = B_OK;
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
      // A step of a longer task, while Moe works on it
      const char* step;
      if (fState == THINKING && msg->FindString("step", &step) == B_OK) {
        _Say(step, true);
        break;
      }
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
      fListenAgain = msg->GetBool("listen_again", false);
      fReminder = "";        // on the screen: it was given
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
        _AfterAnswer();
      }
      break;
    }

    case MOE_VOICE_PLAYED:
      if (fState == SPEAKING) {
        moe_log("voice", "done speaking");
        _Done();
        _HideLater(4000000);
        _AfterAnswer();
      }
      break;

    case MOE_REMINDER_CHECK:
      _CheckReminders();
      break;

    case MOE_VOICE_ERROR:
    {
      const char* error;
      if (fState != THINKING || msg->FindString("error", &error) != B_OK)
        break;
      moe_log("voice", "error: %s", error);
      fState = IDLE;
      fListenAgain = false;
      _PutBackReminder();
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
  _UpdateWake();
  _UpdateLight();
}


// Listening for the wake word whenever the microphone is free for it
void
MoeVoiceController::_UpdateWake(void)
{
  bool want = (fRecordTo.IsValid() || (fWakeOn && !fWakeWords.empty()))
    && fState != LISTENING && !fWakePending;
  if (!want) {
    if (fWake != NULL && fWake->IsRunning() && fState != LISTENING)
      fWake->Stop();
    return;
  }
  if (fWake == NULL)
    fWake = new MoeWakeListener(BMessenger(this));
  if (fWake->IsRunning() || fWakeError != B_OK)
    return;
  status_t status = fWake->Start();
  if (status != B_OK) {
    fWakeError = status;          // not again until something changes
    moe_log("wake", "microphone: %s", strerror(status));
  }
}


void
MoeVoiceController::_WakeSegment(BMessage* msg)
{
  const void* pcm;
  ssize_t size;
  if (msg->FindData("pcm", B_RAW_TYPE, &pcm, &size) != B_OK)
    return;
  bigtime_t start = system_time();
  MoeWake::Features features;
  MoeWake::Extract((const int16*)pcm, size / 2, features);
  double seconds = size / 2.0 / MoeVoiceRecorder::kRate;

  if (fRecordTo.IsValid()) {
    BMessage sample(MOE_WAKE_SAMPLE);
    sample.AddData("features", B_RAW_TYPE, features.data(),
                   features.size() * sizeof(float));
    fRecordTo.SendMessage(&sample);
    moe_log("wake", "recording: %.2f s", seconds);
    return;
  }
  if (fWakeWords.empty() || fState == LISTENING)
    return;

  // Like at least two of the recordings (or the only one): a single
  // close one is too easily a chance
  float best = 1e9;
  int32 close = 0;
  BString distances;
  for (size_t i = 0; i < fWakeWords.size(); i++) {
    float distance = MoeWake::Distance(features, fWakeWords[i]);
    best = std::min(best, distance);
    if (distance < fWakeThreshold)
      close++;
    distances << (i > 0 ? "," : "") << BString().SetToFormat("%.2f",
                                                             distance);
  }
  bool wake = close >= std::min((int32)fWakeWords.size(), (int32)2);
  moe_log("wake", "heard %.2f s: distance %.2f, threshold %.2f, %d of %d "
          "close%s (%.0f ms)", seconds, best, fWakeThreshold, (int)close,
          (int)fWakeWords.size(), wake ? ": it's me!" : "",
          (system_time() - start) / 1000.0);
  // seconds, threshold, distance to each recording, how many close, woke
  BString line;
  line.SetToFormat("sound\t%.2f\t%.2f\t%s\t%d\t%s", seconds,
                   fWakeThreshold, distances.String(), (int)close,
                   wake ? "wake" : "-");
  MoeWake::History(line.String());
  if (!wake)
    return;

  // As a click on Moe: the application adds where she is
  fWakePending = true;
  if (fWake != NULL)
    fWake->Stop();
  BMessage toggle(MOE_VOICE_TOGGLE);
  toggle.AddBool("wake", true);
  be_app->PostMessage(&toggle);
}


// The question being answered is dropped: Moe stops waiting, acting and
// talking
void
MoeVoiceController::_Stop(const char* why)
{
  moe_log("voice", "stopped by the %s", why);
  MoeGeminiClient::Cancel();
  fListenAgain = false;
  _PutBackReminder();
  if (fAsk != NULL) {
    RemoveHandler(fAsk);
    delete fAsk;
    fAsk = NULL;
  }
  _Done();
  _Say(B_TRANSLATE("OK, I stopped."), true);
  _HideLater(2500000);
}


// While dictating, the next words are listened to as soon as the last
// were typed, without the wake word
void
MoeVoiceController::_AfterAnswer(void)
{
  if (!fListenAgain || fState != IDLE)
    return;
  fListenAgain = false;
  moe_log("voice", "listening again");
  _Toggle(false);
  fContinued = fState == LISTENING;
}


// A reminder that is due is said aloud, when Moe is not busy with
// something else; it waits otherwise
void
MoeVoiceController::_CheckReminders(void)
{
  // Not while the wake word or a recording waits for the microphone
  if (fState != IDLE || fWakePending || fRecordTo.IsValid())
    return;
  BString what;
  if (!MoeReminders::TakeDue(time(NULL), what))
    return;
  fReminder = what.Length() > 0 ? what : BString("|");
  BString text;
  if (what.Length() > 0)
    text.SetToFormat(B_TRANSLATE("Reminder: %s"), what.String());
  else
    text = B_TRANSLATE("Time's up!");
  fState = THINKING;
  if (fAsk != NULL) {
    RemoveHandler(fAsk);
    delete fAsk;
  }
  fAsk = new MoeAskHandler();
  AddHandler(fAsk);
  BMessage say(MOE_VOICE_SAY);
  say.AddString("text", text);
  say.AddMessenger("reply_to", BMessenger(fAsk));
  MoeGeminiClient::Client()->PostMessage(&say);
}


// A reminder stopped before it was shown comes back in a minute
void
MoeVoiceController::_PutBackReminder(void)
{
  if (fReminder.Length() == 0)
    return;
  BString text(fReminder == "|" ? BString() : fReminder);
  fReminder = "";
  MoeReminders::Put(time(NULL) + 60, text);
}


// The light on Moe's hair band pulses while she listens
void
MoeVoiceController::_UpdateLight(void)
{
  bool on = fState == LISTENING;
  if (on == fLightOn)
    return;
  fLightOn = on;
  BMessage light(MOE_LISTEN_LIGHT);
  light.AddBool("on", on);
  be_app->PostMessage(&light);
}
