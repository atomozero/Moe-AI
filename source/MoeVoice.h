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
#include <String.h>

class BMessageRunner;
class MoeVoiceBalloon;
class MoeVoicePlayer;
class MoeVoiceRecorder;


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

  void _Toggle(void);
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
};


#endif
