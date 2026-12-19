// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Gemini API client for voice questions
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#ifndef MOE_GEMINI_CLIENT_H
#define MOE_GEMINI_CLIENT_H


#include <vector>
#include <Looper.h>
#include <Rect.h>
#include <Messenger.h>
#include <String.h>
#include <StringList.h>
#include "MoeRoutines.h"

class BMallocIO;
class MoeGuideTools;

namespace BPrivate {
namespace Network {
class BHttpSession;
class BHttpResult;
}
}


// Answers voice questions in one request: the recorded audio and a
// screenshot go to Gemini together, and the answer says what to say and
// where to point; then it is spoken (Gemini TTS).
//
// MOE_VOICE_ASK ("pcm": 16 kHz mono 16-bit samples, "reply_to") ->
//   MOE_VOICE_PROGRESS ("state"), MOE_VOICE_REPLY ("text"),
//   MOE_VOICE_AUDIO ("wav", missing if speech failed) or
//   MOE_VOICE_ERROR ("error")
//
// The conversation is kept in memory only, without audio or images.
// 1 for a spoken yes, -1 for a no, 0 if the words are something else
int moe_yes_or_no(const BString& heard);


class MoeGeminiClient : public BLooper
{
public:
  static MoeGeminiClient* Client(void);
  static bool HasApiKey(void);
  // Drops the question being answered (thread safe): no more waiting,
  // no action, no voice
  static void Cancel(void);

  virtual void MessageReceived(BMessage* msg);

private:
  MoeGeminiClient(void);
  virtual ~MoeGeminiClient(void);

  struct Turn {
    bool    model;
    BString parts;   // part objects, comma separated, no brackets
  };

  void    _Ask(const void* pcm, size_t size, BMessenger replyTo);
  void    _Speak(const BString& text, BMessenger replyTo,
                 bool runAction = false);
  void    _QueueThen(const BString& json);
  BString _SelfCheck(void);
  BString _FrontAppName(void);
  BString _OwnWindows(void);
  static bool _IsHomeAddress(const struct sockaddr* address);
  void    _RunChain(BString& answer);
  BString _ActiveWindow(void);
  void    _WaitForWindow(const BString& before, bigtime_t most);
  // The same with a server on the local network
  void    _AskLocal(const void* pcm, size_t size, BMessenger replyTo);
  void    _TestLocal(BMessage* msg, BMessenger replyTo);
  // One question to a local model: the answer's text, or the server's
  // response when status is not 200
  BString _LocalModel(const BString& url, const BString& model,
                      const BString& messages, const BString& schema,
                      bool image, int32* status);
  // Ollama: which models see and which is fast, chosen once per server
  void    _DetectModels(const BString& llmUrl);
  BString _TextSchema(void);
  // Action mode: the prompt and schema for it, the permission asked the
  // first time, then the action itself, done after the reply is shown
  BString _Prompt(const char* base);
  BString _Schema(const char* fields, const char* required);
  void    _ActionNote(BString& context);
  void    _TakeAction(const BString& json, const BString& heard,
                      const BString& shotInfo, BString& answer);
  bool    _RunAction(void);
  // The answer to a local question: the model, and the next steps of a
  // task; false when an error was sent
  bool    _LocalAnswer(const BString& heard, const BString& llmUrl,
                       BString llmModel, BMessenger replyTo,
                       BString& answer);
  // The steps of a task after the first, while the model has more
  void    _Steps(BMessenger replyTo, BString& answer);
  // What the user is using, the language, a question pending
  BString _LocalContext(void);
  // A yes or no to "Shall I...?": true if heard was one, with the answer
  bool    _AnswerConfirm(const BString& heard, BString& answer);
  // Loads the local model while the user speaks
  void    _Warm(void);
  static status_t _WarmThread(void* data);
  void    _PostLocal(const BString& url, const void* body, size_t size,
                     const char* contentType, int32* status,
                     BMallocIO& out, bigtime_t wait = 0);
  BString _Post(const char* model, const BString& body, int32* status,
                bigtime_t timeout);
  BPrivate::Network::BHttpResult _Send(const char* model,
                                       const BString& body,
                                       bigtime_t timeout);
  BString _Collect(BPrivate::Network::BHttpResult& result,
                   const char* model, int32* status);
  bool    _SpeakOffline(const BString& text, BMallocIO& wav);
  // Takes the screenshot while the user speaks
  void    _ShootEarly(void);
  BString _Contents(const std::vector<Turn>& current);
  void    _LoadSettings(void);
  void    _SaveUsedUp(void);
  bool    _IsPaused(const BString& model);
  void    _Pause(const BString& model);

  BPrivate::Network::BHttpSession* fHttpSession;
  MoeGuideTools*    fGuide;
  BString           fApiKey;
  BStringList       fModels;       // first choice, then fallbacks
  int32             fModelIndex;
  // Models whose free quota is used up, and the day it is for
  BString           fUsedUpDay;
  BStringList       fUsedUp;
  // Models that were overloaded or slow, and until when to skip them
  std::vector<std::pair<BString, bigtime_t> > fPaused;
  BString           fLastGood;     // the model that answered last
  BString           fBackend;      // voice_backend: gemini or local
  bigtime_t         fWait;         // per model, before the next one
  BString           fEarlyShot;    // taken while the user spoke
  bigtime_t         fEarlyShotAt;
  // Local server: the conversation as text, user then assistant
  std::vector<std::pair<bool, BString> > fLocalHistory;
  // The automatic choice of models, and the server it is for
  BString           fModelsFor;
  BString           fAutoVision;   // sees the screenshot
  BString           fAutoText;     // fast, for the screen in words
  BString           fVoice;
  // voice_actions: "yes", "no", or empty to ask the first time
  BString           fActions;
  // The action waiting for the user's yes, then the one to run
  struct Action {
    BString action, target;
    BString label;     // what the target id was then
    bool    confirmed; // the user said yes to it
    bool    hasPoint;
    double  x, y, width, height;
  };
  void    _LookBefore(const Action& action);
  void    _Record(const Action& action);
  bool    _Routine(const Action& action, BString& answer);
  bool    _RunRoutine(const BString& name, BString& answer);
  BString _Outcome(void);
  Action            fPending;
  Action            fToRun;
  // An action that cannot be undone, waiting for the user's yes
  Action            fConfirm;
  bigtime_t         fConfirmAt;    // when it was asked
  BString           fConfirmAbout; // the control under its point then
  // Typing and keys to do right after fToRun
  std::vector<Action> fThen;
  BString           fTyped;      // the text last typed, for the Terminal
  BString           fResult;     // of the last file or system action
  // To tell whether a click did something: the part of the screen
  // around it and the window in front, before it
  BRect             fLookArea;
  uint32            fLookSum;
  BString           fLookWindow;
  BString           fLookWhat;
  bigtime_t         fLookAt;
  BString           fNoChange;   // for the model's next question
  BString           fLookLabel;  // the control a click pressed
  // What Moe did lately, to save as a routine
  std::vector<std::pair<bigtime_t, MoeRoutines::Step> > fRecent;
  // A task of several steps: what was asked, the system prompt and the
  // history of its requests, what is done so far
  BString           fStepTask;
  BString           fStepPrefix;
  BString           fStepDone;
  BString           fStepModel;
  BString           fStepUrl;
  int32             fStepCount;
  BString _ConfirmQuestion(const Action& action);
  void    _AskConfirm(const Action& action);
  // Dictation: what the user says is typed where the cursor is
  bool              fDictating;
  bigtime_t         fDictatedAt;   // the last words typed, or the start
  bool              fDictatedLine; // the last ended a line: no space
  bool              fListenAgain;  // after this answer, listen at once
  bool              fContinued;    // this ask goes on dictating
  bool    _Dictation(const BString& heard, BString& answer);
  void    _DictateGemini(const void* pcm, size_t size, BMessenger replyTo);
  void    _Reply(BMessenger replyTo, const BString& text,
                 const BString& heard);
  void    _SpeakLocal(const BString& text, BMessenger replyTo);
  void    _SayAloud(const BString& text, BMessenger replyTo);
  void    _QuickActionFirst(BString& answer);
  bool    _TypeDictated(BString& answer);
  // Questions so far, each a list of turns
  std::vector<std::vector<Turn> > fHistory;
};


#endif
