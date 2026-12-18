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

#ifndef MOE_VOICE_H
#define MOE_VOICE_H


#include <Looper.h>
#include <Rect.h>
#include <Messenger.h>
#include <String.h>
#include <vector>

class BMessageRunner;
class MoeVoiceBalloon;
class MoeVoicePlayer;
class MoeVoiceRecorder;
class MoeWakeListener;
class BHandler;


// A click on Moe (or Moe-AI --listen) starts listening; Moe answers in
// a small balloon above her head and aloud. A click while she listens
// stops listening, a click while she speaks silences her.
class MoeVoiceController : public BLooper
{
public:
  static MoeVoiceController* Controller(void);

  virtual void MessageReceived(BMessage* msg);

private:
  enum State { IDLE, LISTENING, THINKING, SPEAKING };

  MoeVoiceController(void);
  virtual ~MoeVoiceController(void);

  void _Toggle(bool wake);
  void _UpdateWake(void);
  void _WakeSegment(BMessage* msg);
  void _Stop(const char* why);
  void _Heard(void);
  void _Say(const char* text, bool status);
  void _HideLater(bigtime_t delay);
  void _Done(void);

  State             fState;
  BRect             fMascot;
  MoeVoiceRecorder* fRecorder;
  MoeVoicePlayer*   fPlayer;
  MoeVoiceBalloon*  fBalloon;
  BMessageRunner*   fHideTimer;
  int32             fHideSerial;
  BString           fAnswer;
  bigtime_t         fListenStart;
  bool              fHeardShown;   // the question is in the chat already
  // Wake word: the listener, the recordings to compare with, and the
  // record window while recording
  MoeWakeListener*  fWake;
  std::vector<std::vector<float> > fWakeWords;
  float             fWakeThreshold;
  bool              fWakeOn;
  bool              fWakePending;  // heard, the toggle is on its way
  bool              fFromWake;     // listening after the wake word
  bool              fListenAgain;  // dictating: listen after this answer
  bool              fContinued;    // this listening goes on dictating
  BString           fReminder;     // being said, put back if stopped
  void              _PutBackReminder(void);
  bool              fLightOn;      // the mascot shows she listens
  void              _UpdateLight(void);
  BMessageRunner*   fReminderTimer;
  void              _CheckReminders(void);
  void              _AfterAnswer(void);
  status_t          fWakeError;
  BMessenger        fRecordTo;
  // Receives the answers to the question asked last; replaced or
  // removed when that question is stopped
  BHandler*         fAsk;
};


#endif
