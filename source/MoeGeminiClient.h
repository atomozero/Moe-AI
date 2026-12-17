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
#include <Messenger.h>
#include <String.h>
#include <StringList.h>

class BMallocIO;
class MoeGuideTools;

namespace BPrivate {
namespace Network {
class BHttpSession;
}
}


// Answers voice questions: the recorded audio and a screenshot go to
// Gemini together, Moe points at things with point_at, and the answer
// comes back as text and then as speech (Gemini TTS).
//
// MOE_VOICE_ASK ("pcm": 16 kHz mono 16-bit samples, "reply_to") ->
//   MOE_VOICE_PROGRESS ("state"), MOE_VOICE_REPLY ("text"),
//   MOE_VOICE_AUDIO ("wav", missing if speech failed) or
//   MOE_VOICE_ERROR ("error")
//
// The conversation is kept in memory only, without audio or images.
class MoeGeminiClient : public BLooper
{
public:
  static MoeGeminiClient* Client(void);
  static bool HasApiKey(void);

  virtual void MessageReceived(BMessage* msg);

private:
  MoeGeminiClient(void);
  virtual ~MoeGeminiClient(void);

  struct Turn {
    bool    model;
    BString parts;   // part objects, comma separated, no brackets
  };

  void    _Ask(const void* pcm, size_t size, BMessenger replyTo);
  void    _Speak(const BString& text, BMessenger replyTo);
  BString _Post(const char* model, const BString& body, int32* status);
  BString _Tools(void);
  BString _Contents(const std::vector<Turn>& current);
  void    _LoadSettings(void);

  BPrivate::Network::BHttpSession* fHttpSession;
  MoeGuideTools*    fGuide;
  BString           fApiKey;
  BStringList       fModels;       // first choice, then fallbacks
  int32             fModelIndex;
  BString           fVoice;
  // Questions so far, each a list of turns
  std::vector<std::vector<Turn> > fHistory;
  int32             fShotCount;
};


#endif
