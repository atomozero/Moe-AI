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

#include <Roster.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <ctime>
#include <memory>
#include <Catalog.h>
#include <DataIO.h>
#include <File.h>
#include <HttpFields.h>
#include <HttpRequest.h>
#include <HttpResult.h>
#include <HttpSession.h>
#include <LocaleRoster.h>
#include <MediaRoster.h>
#include <Application.h>
#include <Screen.h>
#include <Bitmap.h>
#include <Window.h>
#include <ctype.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <Language.h>
#include <List.h>
#include <Locale.h>
#include <OS.h>
#include <Url.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"
#include "MoeActiveWindowWatcher.h"
#include "MoeAudio.h"
#include "MoeGuideTools.h"
#include "MoeJsonHelper.h"
#include "MoeMemory.h"
#include "MoeScreenText.h"
#include "MoeSystemTools.h"
#include "MoeGeminiClient.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "GeminiClient"

using namespace BPrivate::Network;


static const char* kApiBase =
  "https://generativelanguage.googleapis.com/v1beta/models/";
// Fastest first. Each model has its own free daily quota: when one runs
// out, or is overloaded or slow, the next one answers
static const char* kDefaultModels[] = {
  "gemini-3.8-flash", "gemini-3.7-flash", "gemini-3.6-flash",
  "gemini-3.5-flash-lite", "gemini-3.1-flash-lite", "gemini-3.5-flash",
  NULL
};
static const char* kTtsModels[] = {
  "gemini-3.8-flash-tts", "gemini-3.8-flash-lite-tts",
  "gemini-3.1-flash-tts-preview", "gemini-2.5-flash-preview-tts", NULL
};
// A model that was overloaded or too slow is left alone for a while
static const bigtime_t kSlowModelPause = 10 * 60 * 1000000LL;
static const char* kDefaultVoice = "Kore";
static const size_t kMaxQuestions = 6;
// A model that has not answered by then is left for the next one
// (voice_wait, in seconds, in the settings)
static const int32 kDefaultWaitSeconds = 12;
static const int32 kTimedOut = -1;
// A model that has not answered by then is helped by the next one
static const bigtime_t kHedgeDelay = 5 * 1000000LL;
// JPEG: smaller than PNG to send over Wi-Fi
static const char* kShotArgs = "{\"max_size\":1024,\"format\":\"jpeg\"}";
// A screenshot taken while the user speaks is used for the question
static const bigtime_t kEarlyShotAge = 30 * 1000000LL;


// Dictation ends by itself after this long without words
static const bigtime_t kDictationPause = 3 * 60 * 1000000LL;

static const char* kDictationPrompt =
  "Write down exactly what the user says, in their language, with "
  "punctuation, in \"heard\". Do not answer it, do not translate it, "
  "do not add anything. If nothing is said, heard is empty.";


static const char* kVoicePrompt =
  "You are Moe, a cute and friendly desktop mascot living on Haiku OS "
  "(RenkuOS), and a guide for its user. The user talks to you by voice; "
  "each question comes with a screenshot of the screen as it is now. "
  "Reply with JSON: \"heard\" is what the user said, transcribed; "
  "\"say\" is your answer, read aloud: in the user's language, one or "
  "two short sentences, no markdown, lists or emoji. \"point\" is true "
  "only when the user asked where something is or what to click, and it "
  "is visible in the screenshot; then \"x\" and \"y\" say where, from "
  "0 to 1000 (0,0 is the top left corner, 1000,1000 the bottom right). "
  "For a greeting, small talk or a general question, \"point\" is "
  "false.";

static const char* kGuideOnly =
  " You cannot click, type or change anything: guide the user one step "
  "at a time.";

static const char* kAnswerFields =
  "\"heard\":{\"type\":\"string\"},"
  "\"say\":{\"type\":\"string\"},"
  "\"point\":{\"type\":\"boolean\"},"
  "\"x\":{\"type\":\"number\"},"
  "\"y\":{\"type\":\"number\"}";
static const char* kAnswerRequired = "\"heard\",\"say\",\"point\"";
// Typing and keys right after the action, in the same answer
static const char* kThenField =
  ",\"then\":{\"type\":\"array\",\"maxItems\":3,\"items\":{"
  "\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\","
  "\"enum\":[\"type\",\"append\",\"key\"]},\"target\":{\"type\":"
  "\"string\"}},\"required\":[\"action\",\"target\"]}}";
static const char* kThenNote =
  " When the request needs typing or keys right after the action (click "
  "a field, then type, then press Enter), put them in \"then\", in "
  "order, instead of waiting for another question; otherwise leave "
  "\"then\" out.";
static const int32 kMaxThen = 3;
// A spoken yes counts for this long after the question
static const bigtime_t kConfirmTime = 30 * 1000000LL;
// The same action this many times in a row: the task is stuck
static const int32 kMaxRepeats = 3;


static MoeGeminiClient* sClient = NULL;
// Set by Cancel(), from another thread: the question being answered is
// dropped; checked while waiting for a server and before acting
static int32 sCancel = 0;


// #pragma mark - JSON helpers


// i is just after the opening quote; returns the index after the
// closing one
static int32
_SkipString(const BString& json, int32 i)
{
  for (; i < json.Length(); i++) {
    if (json[i] == '\\')
      i++;
    else if (json[i] == '"')
      return i + 1;
  }
  return json.Length();
}


// Returns the index just after the value that starts at i
static int32
_SkipValue(const BString& json, int32 i)
{
  int32 depth = 0;
  for (; i < json.Length(); i++) {
    char c = json[i];
    if (c == '"') {
      i = _SkipString(json, i + 1) - 1;
      if (depth == 0)
        return i + 1;
    } else if (c == '{' || c == '[') {
      depth++;
    } else if (c == '}' || c == ']') {
      if (depth == 0)
        return i;
      if (--depth == 0)
        return i + 1;
    } else if (depth == 0 && c == ',') {
      return i;
    }
  }
  return json.Length();
}


// The raw value of a key of this object itself, not of a nested one
static BString
_Member(const BString& obj, const char* key)
{
  int32 i = obj.FindFirst('{');
  if (i < 0)
    return BString();
  i++;
  size_t keyLength = strlen(key);
  while (i < obj.Length()) {
    while (i < obj.Length() && obj[i] != '"' && obj[i] != '}')
      i++;
    if (i >= obj.Length() || obj[i] == '}')
      break;
    int32 keyStart = i + 1;
    int32 keyEnd = _SkipString(obj, keyStart);
    bool match = keyEnd - 1 - keyStart == (int32)keyLength
      && strncmp(obj.String() + keyStart, key, keyLength) == 0;
    i = keyEnd;
    while (i < obj.Length() && (obj[i] == ' ' || obj[i] == ':'
           || obj[i] == '\n' || obj[i] == '\r' || obj[i] == '\t'))
      i++;
    int32 end = _SkipValue(obj, i);
    if (match) {
      BString value;
      obj.CopyInto(value, i, end - i);
      value.Trim();
      return value;
    }
    i = end;
    while (i < obj.Length() && obj[i] != ',' && obj[i] != '}')
      i++;
    if (i < obj.Length() && obj[i] == ',')
      i++;
  }
  return BString();
}


static BString
_MemberString(const BString& obj, const char* key)
{
  BString raw = _Member(obj, key);
  if (raw.Length() == 0 || raw[0] != '"')
    return BString();
  BString wrapper("{\"v\":");
  wrapper << raw << "}";
  return MoeJsonHelper::FindString(wrapper, "v");
}


static BString
_ReadSetting(const char* name)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << name;
  BFile file(path.String(), B_READ_ONLY);
  BString value;
  off_t size;
  if (file.InitCheck() != B_OK || file.GetSize(&size) != B_OK
      || size <= 0 || size > 4096)
    return value;
  char* buffer = value.LockBuffer(size + 1);
  ssize_t bytes = file.Read(buffer, size);
  value.UnlockBuffer(bytes > 0 ? bytes : 0);
  value.Trim();
  return value;
}


static BString
_ApiError(const BString& response, int32 status)
{
  BString error;
  if (status == 429)
    return B_TRANSLATE("Gemini quota used up for today.");
  if (status == 0)
    return B_TRANSLATE("Could not reach Gemini. "
                       "Check the internet connection.");

  BString message = _MemberString(_Member(response, "error"), "message");
  error.SetToFormat("Gemini: HTTP %" B_PRId32, status);
  if (message.Length() > 0) {
    int32 dot = message.FindFirst(". ");
    if (dot > 0 && dot < 160)
      message.Truncate(dot + 1);
    error << " - " << message;
  }
  return error;
}


// The day as Google counts it for the free quota (Pacific time, close
// enough with UTC-8)
static BString
_Today(void)
{
  time_t now = time(NULL) - 8 * 3600;
  struct tm day;
  gmtime_r(&now, &day);
  char buffer[16];
  strftime(buffer, sizeof(buffer), "%Y-%m-%d", &day);
  return BString(buffer);
}


static void
_SendError(BMessenger& replyTo, const char* text)
{
  BMessage error(MOE_VOICE_ERROR);
  error.AddString("error", text);
  replyTo.SendMessage(&error);
}


// #pragma mark - MoeGeminiClient


MoeGeminiClient*
MoeGeminiClient::Client(void)
{
  if (sClient == NULL) {
    sClient = new MoeGeminiClient();
    sClient->Run();
  }
  return sClient;
}


bool
MoeGeminiClient::HasApiKey(void)
{
  // A local server needs no key: it reports its own problems
  if (_ReadSetting("voice_backend").Trim() == "local")
    return true;
  return _ReadSetting("gemini_api_key").Trim().Length() > 0;
}


MoeGeminiClient::MoeGeminiClient(void)
  : BLooper("MoeGeminiClient"),
    fHttpSession(new BHttpSession()),
    fGuide(new MoeGuideTools()),
    fModelIndex(0),
    fWait(kDefaultWaitSeconds * 1000000LL),
    fDictating(false),
    fDictatedAt(0),
    fDictatedLine(true),
    fListenAgain(false),
    fContinued(false)
{
  fStepCount = 0;
  fEarlyShotAt = 0;
  fConfirmAt = 0;
  fLookSum = 0;
  fLookAt = 0;
}


MoeGeminiClient::~MoeGeminiClient(void)
{
  delete fGuide;
  delete fHttpSession;
}


void
MoeGeminiClient::_LoadSettings(void)
{
  fApiKey = _ReadSetting("gemini_api_key");
  fApiKey.RemoveSet(" \t\r\n");
  fBackend = _ReadSetting("voice_backend").Trim();
  fActions = _ReadSetting("voice_actions").Trim();
  int wait = atoi(_ReadSetting("voice_wait").String());
  if (wait < 3 || wait > 300)
    wait = kDefaultWaitSeconds;
  fWait = wait * 1000000LL;

  // gemini_model: models to use, one per line, before the defaults
  BStringList models, lines;
  _ReadSetting("gemini_model").Split("\n", true, lines);
  for (int32 i = 0; i < lines.CountStrings(); i++) {
    BString model(lines.StringAt(i));
    model.Trim();
    if (model.Length() > 0 && !models.HasString(model))
      models.Add(model);
  }
  for (int32 i = 0; kDefaultModels[i] != NULL; i++) {
    if (!models.HasString(kDefaultModels[i]))
      models.Add(kDefaultModels[i]);
  }
  if (models != fModels) {
    fModels = models;
    fModelIndex = 0;
  }

  // gemini_used_up: the day, then the models whose quota is used up
  if (fUsedUpDay.Length() == 0) {
    BStringList lines;
    _ReadSetting("gemini_used_up").Split("\n", true, lines);
    if (lines.CountStrings() > 0) {
      fUsedUpDay = lines.StringAt(0);
      for (int32 i = 1; i < lines.CountStrings(); i++)
        fUsedUp.Add(lines.StringAt(i));
    }
  }

  fVoice = _ReadSetting("gemini_voice");
  if (fVoice.Length() == 0)
    fVoice = kDefaultVoice;
}


void
MoeGeminiClient::MessageReceived(BMessage* msg)
{
  switch (msg->what) {
    case MOE_VOICE_ASK:
    {
      atomic_set(&sCancel, 0);
      const void* pcm;
      ssize_t size;
      BMessenger replyTo;
      if (msg->FindData("pcm", B_RAW_TYPE, &pcm, &size) != B_OK
          || msg->FindMessenger("reply_to", &replyTo) != B_OK)
        break;
      // Dictation goes on only while Moe listens again by herself: a
      // click or the wake word in between is a new question
      fContinued = msg->GetBool("continued", false);
      if (fDictating && !fContinued) {
        moe_log("dictate", "over: a new question");
        fDictating = false;
      }
      _Ask(pcm, size, replyTo);
      break;
    }

    case MOE_LOCAL_TEST:
    {
      BMessenger replyTo;
      if (msg->FindMessenger("reply_to", &replyTo) == B_OK)
        _TestLocal(msg, replyTo);
      break;
    }

    case MOE_LOCAL_WARM:
      _ShootEarly();
      _Warm();
      break;

    case MOE_VOICE_SAY:
    {
      // A reminder that is due: said like an answer
      atomic_set(&sCancel, 0);
      const char* text;
      BMessenger replyTo;
      if (msg->FindString("text", &text) == B_OK
          && msg->FindMessenger("reply_to", &replyTo) == B_OK)
        _SayAloud(text, replyTo);
      break;
    }

    case MOE_CHAT_CLEAR:
      fHistory.clear();
      fLocalHistory.clear();
      fPending.action = "";
      fConfirm.action = "";
      fStepTask = "";
      fDictating = false;
      break;

    default:
      BLooper::MessageReceived(msg);
      break;
  }
}


// History and the current question as Gemini contents; turns of the
// same role in a row are merged into one
BString
MoeGeminiClient::_Contents(const std::vector<Turn>& current)
{
  std::vector<const Turn*> turns;
  for (size_t q = 0; q < fHistory.size(); q++) {
    for (size_t t = 0; t < fHistory[q].size(); t++)
      turns.push_back(&fHistory[q][t]);
  }
  for (size_t t = 0; t < current.size(); t++)
    turns.push_back(&current[t]);

  BString contents("[");
  for (size_t i = 0; i < turns.size(); i++) {
    if (i > 0 && turns[i - 1]->model == turns[i]->model)
      contents << ",";
    else {
      if (i > 0)
        contents << "]},";
      contents << "{\"role\":\"" << (turns[i]->model ? "model" : "user")
               << "\",\"parts\":[";
    }
    contents << turns[i]->parts;
  }
  if (turns.size() > 0)
    contents << "]}";
  contents << "]";
  return contents;
}


bool
MoeGeminiClient::_IsPaused(const BString& model)
{
  for (size_t i = 0; i < fPaused.size(); i++) {
    if (fPaused[i].first == model)
      return system_time() < fPaused[i].second;
  }
  return false;
}


void
MoeGeminiClient::_Pause(const BString& model)
{
  bigtime_t until = system_time() + kSlowModelPause;
  for (size_t i = 0; i < fPaused.size(); i++) {
    if (fPaused[i].first == model) {
      fPaused[i].second = until;
      return;
    }
  }
  fPaused.push_back(std::make_pair(model, until));
  moe_log("gemini", "%s left alone for 10 minutes", model.String());
}


void
MoeGeminiClient::_SaveUsedUp(void)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << "gemini_used_up";
  BFile file(path.String(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (file.InitCheck() != B_OK)
    return;
  BString text(fUsedUpDay);
  for (int32 i = 0; i < fUsedUp.CountStrings(); i++)
    text << "\n" << fUsedUp.StringAt(i);
  text << "\n";
  file.Write(text.String(), text.Length());
}


// Sends a request; the answer arrives later in the result
BHttpResult
MoeGeminiClient::_Send(const char* model, const BString& body,
                       bigtime_t timeout)
{
  BString url(kApiBase);
  url << model << ":generateContent";
  BHttpRequest request(BUrl(url.String(), true));
  request.SetMethod(BHttpMethod(BHttpMethod::Post));
  request.SetTimeout(timeout);
  // The key, the voice and the screen go to Google only: not to
  // wherever a redirect would send them
  request.SetMaxRedirections(0);

  BHttpFields fields;
  fields.AddField("x-goog-api-key", fApiKey.String());
  fields.AddField("content-type", "application/json");
  request.SetFields(fields);

  auto data = std::make_unique<BMallocIO>();
  data->Write(body.String(), body.Length());
  data->Seek(0, SEEK_SET);
  request.SetRequestBody(std::move(data), "application/json",
                         body.Length());
  return fHttpSession->Execute(std::move(request));
}


// The text of an answer that has arrived, and its HTTP status
BString
MoeGeminiClient::_Collect(BHttpResult& result, const char* model,
                          int32* status)
{
  *status = 0;
  try {
    BHttpBody& httpBody = result.Body();
    BString response;
    if (httpBody.text.has_value())
      response = httpBody.text.value();
    *status = result.Status().code;
    return response;
  } catch (...) {
    moe_log("gemini", "request to %s failed (network)", model);
    return BString();
  }
}


BString
MoeGeminiClient::_Post(const char* model, const BString& body,
                       int32* status, bigtime_t timeout)
{
  *status = 0;
  try {
    BHttpResult result = _Send(model, body, timeout);
    // Wait for the answer, but not beyond the timeout: the request's own
    // timeout does not cover a server that is slow to answer
    bigtime_t deadline = system_time() + timeout;
    while (!result.HasBody()) {
      if (atomic_get(&sCancel) != 0 || system_time() > deadline) {
        fHttpSession->Cancel(result);
        *status = kTimedOut;
        return BString();
      }
      snooze(50000);
    }
    return _Collect(result, model, status);
  } catch (...) {
    moe_log("gemini", "request to %s failed (network)", model);
    return BString();
  }
}


static double
_Seconds(bigtime_t since)
{
  return (system_time() - since) / 1000000.0;
}


// The number for key in a JSON object, if there is one
static bool
_MemberNumber(const BString& obj, const char* key, double* value)
{
  BString raw = _Member(obj, key);
  if (raw.Length() == 0 || raw == "null")
    return false;
  char* end;
  *value = strtod(raw.String(), &end);
  return end != raw.String();
}


static bool _AsksDictation(const BString& heard);


// The lite models answer as well with the least thinking, and sooner;
// the others take only LOW
static BString
_ThinkingFor(const BString& model, const BString& body)
{
  if (model.FindFirst("-lite") < 0)
    return body;
  BString lite(body);
  lite.Replace("\"thinkingLevel\":\"LOW\"", "\"thinkingLevel\":\"MINIMAL\"",
               1);
  return lite;
}


void
MoeGeminiClient::_Ask(const void* pcm, size_t size, BMessenger replyTo)
{
  bigtime_t start = system_time();
  _LoadSettings();
  if (fBackend == "local") {
    _AskLocal(pcm, size, replyTo);
    return;
  }
  if (fApiKey.Length() == 0) {
    _SendError(replyTo, B_TRANSLATE("No Gemini API key: enter it in "
      "Settings, Assistant"));
    return;
  }
  if (fDictating && system_time() - fDictatedAt > kDictationPause) {
    moe_log("dictate", "over: nothing for a while");
    fDictating = false;
  }
  if (fDictating) {
    _DictateGemini(pcm, size, replyTo);
    return;
  }

  // What the user is looking at
  BString context;
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  if (watcher->IsActive()) {
    context << "[The user is currently using: "
            << watcher->CurrentAppName()
            << " (window: " << watcher->CurrentWin() << ")]";
  }
  watcher->Unlock();
  // The date and time: otherwise the model guesses the day from the
  // clock in the screenshot
  time_t now = time(NULL);
  struct tm local;
  char stamp[64];
  strftime(stamp, sizeof(stamp), "%A %d %B %Y, %H:%M",
           localtime_r(&now, &local));
  context << "\n[Now: " << stamp << ".]";
  BString memory = MoeMemory::Context(_FrontAppName());
  if (memory.Length() > 0)
    context << "\n" << memory;
  context << _OwnWindows();
  BString routines = MoeRoutines::Names();
  if (routines.Length() > 0) {
    context << "\n[Routines the user saved: " << routines
            << ". If they ask for one by its name, action routine.]";
  }
  if (fNoChange.Length() > 0) {
    context << "\n[After your last action, " << fNoChange
            << ", nothing changed on the screen around it: it may not "
               "have worked. If the user asks again, try another way.]";
    fNoChange = "";
  }
  BString system = MoeSystemTools::Status(false);
  if (system.Length() > 0)
    context << "\n[" << system << ".]";

  // One request: the voice and the screen together, and one answer
  // with what to say and where to point
  bool isError = false;
  BString shot;
  if (fEarlyShot.Length() > 0
      && system_time() - fEarlyShotAt < kEarlyShotAge) {
    shot = fEarlyShot;
    moe_log("gemini", "screenshot taken while listening");
  } else
    shot = fGuide->Call("screenshot", kShotArgs, &isError);
  fEarlyShot = "";
  BString imageData, imageType, shotInfo;
  if (!isError) {
    BStringList blocks;
    MoeJsonHelper::SplitObjects(MoeJsonHelper::FindArray(shot, "content"),
                                blocks);
    for (int32 i = 0; i < blocks.CountStrings(); i++) {
      BString type = _MemberString(blocks.StringAt(i), "type");
      if (type == "image") {
        imageData = _Member(blocks.StringAt(i), "data");   // quoted
        imageType = _MemberString(blocks.StringAt(i), "mimeType");
      } else if (type == "text") {
        shotInfo = _MemberString(blocks.StringAt(i), "text");
      }
    }
  }
  shot = "";
  double shotTime = _Seconds(start);
  moe_log("gemini", "question: %.1f s of audio, screenshot %s (%.1f s)",
          size / (2.0 * MoeVoiceRecorder::kRate),
          imageData.Length() > 0 ? shotInfo.String() : "missing", shotTime);

  BString audio;
  {
    BMallocIO wav;
    moe_make_wav((const int16*)pcm, size / 2, MoeVoiceRecorder::kRate, 1,
                 wav);
    moe_base64_encode(wav.Buffer(), wav.BufferLength(), audio);
  }

  _ActionNote(context);
  BString note(context);
  note << (imageData.Length() > 0 ? "\n[Screenshot of the screen now]"
                                  : "\n[No screenshot available]");
  Turn question;
  question.model = false;
  question.parts << "{\"inlineData\":{\"mimeType\":\"audio/wav\",\"data\":\""
                 << audio << "\"}},{\"text\":\""
                 << MoeJsonHelper::Escape(note.String()) << "\"}";
  if (imageData.Length() > 0)
    question.parts << ",{\"inlineData\":{\"mimeType\":\"" << imageType
                   << "\",\"data\":" << imageData << "}}";
  audio = "";
  imageData = "";
  std::vector<Turn> current;
  current.push_back(question);

  BString body("{\"systemInstruction\":{\"parts\":[{\"text\":\"");
  BString prompt = _Prompt(kVoicePrompt);
  if (fActions != "no")
    prompt << MoeSystemTools::kSimplePrompt << kThenNote;
  BString fields(kAnswerFields);
  fields << kThenField;
  body << MoeJsonHelper::Escape(prompt.String())
       << "\"}]},\"contents\":"
       << _Contents(current)
       << ",\"generationConfig\":{\"maxOutputTokens\":2048,"
          "\"responseMimeType\":\"application/json\","
          "\"responseJsonSchema\":"
       << _Schema(fields.String(), kAnswerRequired) << ","
          "\"thinkingConfig\":{\"thinkingLevel\":\"LOW\"}}}";
  question.parts = "";
  current.clear();

  // The models in order, skipping those whose daily quota is used up;
  // one that is overloaded or slow is skipped for this question only
  BString response;
  int32 status = 0;
  BString model;
  BString today = _Today();
  if (fUsedUpDay != today) {
    fUsedUpDay = today;
    fUsedUp.MakeEmpty();
  }
  // If every model left is paused, better a slow one than none
  bool anyReady = false;
  for (int32 n = 0; n < fModels.CountStrings(); n++) {
    if (!fUsedUp.HasString(fModels.StringAt(n))
        && !_IsPaused(fModels.StringAt(n)))
      anyReady = true;
  }
  if (!anyReady)
    fPaused.clear();
  // The model that answered last comes first: the ones before it were
  // used up, overloaded or slow
  BStringList order;
  if (fLastGood.Length() > 0 && fModels.HasString(fLastGood))
    order.Add(fLastGood);
  for (int32 n = 0; n < fModels.CountStrings(); n++) {
    if (fModels.StringAt(n) != fLastGood)
      order.Add(fModels.StringAt(n));
  }
  // A model that is slow to answer gets company: after kHedgeDelay the
  // next one is asked too, and the first answer wins
  struct Asked {
    BString     model;
    BHttpResult result;
    bigtime_t   sent;
  };
  std::vector<Asked> asked;
  int32 next = 0;
  bigtime_t lastSent = 0;
  bool done = false;
  status = 0;
  while (!done) {
    bool start = asked.empty()
      || (asked.size() == 1 && system_time() - lastSent > kHedgeDelay);
    while (start && next < order.CountStrings()) {
      BString candidate = order.StringAt(next++);
      if (fUsedUp.HasString(candidate) || _IsPaused(candidate))
        continue;
      try {
        lastSent = system_time();
        asked.push_back(Asked{candidate,
                              _Send(candidate.String(),
                                    _ThinkingFor(candidate, body), fWait),
                              lastSent});
        if (asked.size() > 1)
          moe_log("gemini", "%s is slow: asking %s too",
                  asked[0].model.String(), candidate.String());
      } catch (...) {
        moe_log("gemini", "request to %s failed (network)",
                candidate.String());
        continue;
      }
      break;
    }
    if (asked.empty())
      break;                                       // no model left
    if (atomic_get(&sCancel) != 0) {
      for (size_t i = 0; i < asked.size(); i++)
        fHttpSession->Cancel(asked[i].result);
      status = kTimedOut;
      break;
    }

    for (size_t i = 0; i < asked.size() && !done; i++) {
      Asked& one = asked[i];
      int32 code;
      BString text;
      if (one.result.HasBody()) {
        text = _Collect(one.result, one.model.String(), &code);
        moe_log("gemini", "%s: HTTP %" B_PRId32 " in %.1f s%s",
                one.model.String(), code, _Seconds(one.sent),
                code == 429 ? " (daily quota used up)"
                : code == 503 ? " (overloaded)" : "");
      } else if (system_time() - one.sent > fWait) {
        fHttpSession->Cancel(one.result);
        code = kTimedOut;
        moe_log("gemini", "%s: no answer in %.1f s, next model",
                one.model.String(), _Seconds(one.sent));
      } else
        continue;

      model = one.model;
      status = code;
      response = text;
      if (code == 200) {
        fLastGood = model;
        done = true;
      } else if (code == 429) {
        fUsedUp.Add(model);                        // used up for today
        _SaveUsedUp();
      } else if (code == kTimedOut || code == 0 || code >= 500
                 || code == 404) {
        _Pause(model);                             // overloaded, slow, gone
      } else {
        done = true;                               // a real error
      }
      if (done) {
        for (size_t j = 0; j < asked.size(); j++) {
          if (j != i)
            fHttpSession->Cancel(asked[j].result);
        }
      } else {
        asked.erase(asked.begin() + i);
        lastSent = 0;                              // the next one now
      }
      break;
    }
    if (!done)
      snooze(50000);
  }
  asked.clear();
  if (status == kTimedOut)
    status = 503;
  if (status != 200) {
    moe_log("gemini", "no model answered: %s",
            _ApiError(response, status).String());
    _SendError(replyTo, _ApiError(response, status).String());
    return;
  }

  BStringList candidates;
  MoeJsonHelper::SplitObjects(_Member(response, "candidates"), candidates);
  BString content = candidates.CountStrings() > 0
    ? _Member(candidates.StringAt(0), "content") : BString();
  BStringList parts;
  MoeJsonHelper::SplitObjects(_Member(content, "parts"), parts);
  BString json;
  for (int32 i = 0; i < parts.CountStrings(); i++) {
    if (_Member(parts.StringAt(i), "thought") != "true")
      json << _MemberString(parts.StringAt(i), "text");
  }
  BString heard = _MemberString(json, "heard");
  BString answer = _MemberString(json, "say");
  heard.Trim();
  answer.Trim();
  if (answer.Length() == 0) {
    BString reason = candidates.CountStrings() > 0
      ? _MemberString(candidates.StringAt(0), "finishReason")
      : _MemberString(_Member(response, "promptFeedback"), "blockReason");
    BString text(B_TRANSLATE("Gemini gave no answer"));
    if (reason.Length() > 0)
      text << " (" << reason << ")";
    _SendError(replyTo, text.String());
    return;
  }

  // Where to point: 0..1000 in the screenshot -> its pixels
  double x, y, width, height;
  if (_Member(json, "point") == "true"
      && _MemberNumber(json, "x", &x) && _MemberNumber(json, "y", &y)
      && _MemberNumber(shotInfo, "width", &width)
      && _MemberNumber(shotInfo, "height", &height)) {
    BString args;
    args.SetToFormat("{\"x\":%.0f,\"y\":%.0f}", x / 1000 * width,
                     y / 1000 * height);
    bool failed;
    moe_log("gemini", "points at %.0f,%.0f of 1000", x, y);
    fGuide->Call(MoeGuideTools::kPointAtName, args, &failed);
  }

  if (!_AnswerConfirm(heard, answer)) {
    // Asked in so many words, dictation starts whatever the model said
    if (!fDictating && _AsksDictation(heard)
        && _MemberString(json, "action").Trim() != "dictate") {
      moe_log("dictate", "asked for: started without the model");
      answer = B_TRANSLATE("Dictation: speak and I will write. Say \"stop "
                           "dictation\" when you are done.");
      _TakeAction("{\"action\":\"dictate\",\"target\":\"\"}", heard,
                  shotInfo, answer);
    } else {
      _TakeAction(json, heard, shotInfo, answer);
    }
  }
  moe_log("gemini", "answer after %.1f s (screenshot %.1f s, %s)",
          _Seconds(start), shotTime, model.String());
  moe_log("gemini", "heard: %s", heard.String());
  moe_log("gemini", "says: %s", answer.String());

  // The history keeps only the words: no audio, no images; and not a
  // password or a code said aloud, that would go out again with every
  // question after it
  bool secret = MoeMemory::LooksSecret(heard)
    || MoeMemory::LooksSecret(_MemberString(json, "say"))
    || MoeMemory::LooksSecret(_MemberString(json, "target"));
  if (secret)
    moe_log("gemini", "a password or a code: not kept in the history");
  std::vector<Turn> kept(2);
  kept[0].model = false;
  BString keptQuestion(context);
  keptQuestion << "\n[Voice question] "
               << (secret ? "(not kept: it had a password or a code)"
                   : heard.Length() > 0 ? heard.String()
                   : "(not transcribed)");
  kept[0].parts << "{\"text\":\""
                << MoeJsonHelper::Escape(keptQuestion.String()) << "\"}";
  kept[1].model = true;
  kept[1].parts << "{\"text\":\""
                << MoeJsonHelper::Escape(secret ? "{\"say\":\"(not kept)\"}"
                                                : json.String())
                << "\"}";
  fHistory.push_back(kept);
  while (fHistory.size() > kMaxQuestions)
    fHistory.erase(fHistory.begin());

  _QuickActionFirst(answer);
  // Several actions: done first, the answer may have to ask for a yes
  bool chain = !fThen.empty();
  if (chain)
    _RunChain(answer);
  _Reply(replyTo, answer, heard);

  // A single action is done while the voice is made
  bigtime_t ttsStart = system_time();
  _Speak(answer, replyTo, !chain);
  moe_log("gemini", "voice ready after %.1f s more", _Seconds(ttsStart));
  fNoChange = "";
  _Outcome();
}


void
MoeGeminiClient::_Speak(const BString& text, BMessenger replyTo,
                        bool runAction)
{
  BMessage audio(MOE_VOICE_AUDIO);
  if (text.Length() == 0) {
    if (runAction)
      _RunAction();
    replyTo.SendMessage(&audio);
    return;
  }

  // Only the words to say: a style instruction in front of them is
  // sometimes read aloud too
  BString prompt(text);
  BString body("{\"contents\":[{\"role\":\"user\",\"parts\":[{\"text\":\"");
  body << MoeJsonHelper::Escape(prompt.String())
       << "\"}]}],\"generationConfig\":{\"responseModalities\":[\"AUDIO\"],"
          "\"speechConfig\":{\"voiceConfig\":{\"prebuiltVoiceConfig\":"
          "{\"voiceName\":\"" << MoeJsonHelper::Escape(fVoice.String())
       << "\"}}}}}";

  // The voice models in order, each with its own daily quota
  int32 status = 0;
  BString response;
  bool tried = false;
  for (int32 i = 0; kTtsModels[i] != NULL && atomic_get(&sCancel) == 0;
       i++) {
    BString model(kTtsModels[i]);
    if (fUsedUp.HasString(model) || _IsPaused(model))
      continue;
    tried = true;
    bigtime_t start = system_time();
    const bigtime_t timeout = 15000000;
    status = 0;
    response = "";
    try {
      BHttpResult result = _Send(model.String(), body, timeout);
      // The action is done while the server makes the voice
      if (runAction) {
        _RunAction();
        runAction = false;
      }
      while (!result.HasBody()) {
        if (atomic_get(&sCancel) != 0
            || system_time() - start > timeout) {
          fHttpSession->Cancel(result);
          status = kTimedOut;
          break;
        }
        snooze(50000);
      }
      if (status != kTimedOut)
        response = _Collect(result, model.String(), &status);
    } catch (...) {
      moe_log("tts", "request to %s failed (network)", model.String());
    }
    moe_log("tts", "%s: HTTP %" B_PRId32 " in %.1f s", model.String(),
            status, (system_time() - start) / 1000000.0);
    if (status == 200)
      break;
    if (status == 429) {
      fUsedUp.Add(model);
      _SaveUsedUp();
    } else if (status == kTimedOut || status == 0 || status >= 500
               || status == 404) {
      _Pause(model);
    } else {
      break;
    }
  }
  if (runAction)
    _RunAction();             // no voice was asked for
  // Every voice used up for today: say so, not "no connection"
  if (!tried && fUsedUp.HasString(kTtsModels[0]))
    status = 429;

  // The audio is a long base64 string: find it and decode it where it
  // is rather than copying it through the JSON helpers
  int32 inlineData = response.FindFirst("\"inlineData\"");
  int32 key = inlineData >= 0 ? response.FindFirst("\"data\"", inlineData)
                              : -1;
  int32 open = key >= 0 ? response.FindFirst('"', key + 6) : -1;
  int32 close = open >= 0 ? response.FindFirst('"', open + 1) : -1;
  BMallocIO data;
  if (status == 200 && close > open
      && moe_base64_decode(response.String() + open + 1, close - open - 1,
                           data)) {
    // "mimeType" comes before or after "data"
    BString mime = MoeJsonHelper::FindString(
      BString(response.String() + inlineData, key - inlineData), "mimeType");
    if (mime.Length() == 0)
      mime = MoeJsonHelper::FindString(
        BString(response.String() + close, 200), "mimeType");
    // Some models write "audio/L16", others "audio/l16"; anything that
    // is not a WAV already is taken as raw samples
    mime.ToLower();
    if (mime.StartsWith("audio/l16") || mime.StartsWith("audio/pcm")
        || data.BufferLength() < 4
        || memcmp(data.Buffer(), "RIFF", 4) != 0) {
      // Raw samples: wrap them in a WAV header
      uint32 rate = 24000;
      int32 r = mime.FindFirst("rate=");
      if (r >= 0)
        rate = atoi(mime.String() + r + 5);
      BMallocIO wav;
      moe_make_wav((const int16*)data.Buffer(), data.BufferLength() / 2,
                   rate, 1, wav);
      audio.AddData("wav", B_RAW_TYPE, wav.Buffer(), wav.BufferLength());
    } else {
      audio.AddData("wav", B_RAW_TYPE, data.Buffer(), data.BufferLength());
    }
  } else {
    moe_log("tts", "failed: %s", _ApiError(response, status).String());
    // No voice from Gemini: the voice of this computer, if there is one
    BMallocIO wav;
    if (atomic_get(&sCancel) == 0 && _SpeakOffline(text, wav))
      audio.AddData("wav", B_RAW_TYPE, wav.Buffer(), wav.BufferLength());
  }
  replyTo.SendMessage(&audio);
}


// The voice of this computer, eSpeak NG, for when Gemini has none left:
// less pleasant, but Moe is not silent. The text goes through a file,
// never through a shell.
bool
MoeGeminiClient::_SpeakOffline(const BString& text, BMallocIO& wav)
{
  static const char* kPaths[] = {
    "/boot/system/bin/espeak-ng",
    "/boot/system/non-packaged/bin/espeak-ng",
    "/boot/home/config/non-packaged/bin/espeak-ng", NULL
  };
  const char* program = NULL;
  for (int32 i = 0; kPaths[i] != NULL && program == NULL; i++) {
    if (access(kPaths[i], X_OK) == 0)
      program = kPaths[i];
  }
  if (program == NULL)
    return false;

  BString language("en");
  BMessage languages;
  if (BLocaleRoster::Default()->GetPreferredLanguages(&languages) == B_OK) {
    BString first = languages.GetString("language", "en");
    language.SetTo(first.String(), 2);
  }
  for (int32 i = 0; i < language.Length(); i++) {
    if (!isalpha((uint8)language[i]))
      language = "en";
  }

  char textPath[] = "/tmp/moe_voice_XXXXXX";
  int fd = mkstemp(textPath);
  if (fd < 0)
    return false;
  write(fd, text.String(), text.Length());
  close(fd);

  bigtime_t start = system_time();
  int pipeFds[2];
  if (pipe(pipeFds) != 0) {
    unlink(textPath);
    return false;
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, pipeFds[1], STDOUT_FILENO);
  posix_spawn_file_actions_addclose(&actions, pipeFds[0]);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  const char* argv[] = { program, "-v", language.String(), "-s", "165",
                         "--stdout", "-f", textPath, NULL };
  pid_t pid;
  int error = posix_spawn(&pid, program, &actions, NULL,
                          (char* const*)argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(pipeFds[1]);
  if (error == 0) {
    char buffer[16384];
    ssize_t got;
    while ((got = read(pipeFds[0], buffer, sizeof(buffer))) > 0)
      wav.Write(buffer, got);
    int status;
    waitpid(pid, &status, 0);
  }
  close(pipeFds[0]);
  unlink(textPath);
  bool ok = error == 0 && wav.BufferLength() > 44;
  moe_log("tts", "espeak-ng (%s): %s in %.1f s", language.String(),
          ok ? "ok" : "failed", _Seconds(start));
  return ok;
}


// #pragma mark - Local server


// For a server on the local network (llama.cpp, Ollama, LocalAI...):
// the question is transcribed first, so it can be shown at once
static const char* kLocalPrompt =
  "You are Moe, a cute and friendly desktop mascot living on Haiku OS "
  "(RenkuOS), and a guide for its user. The user asks by voice; the "
  "question comes transcribed, with a screenshot of the screen as it is "
  "now. Reply with JSON only: \"say\" is your answer, read aloud: in the "
  "user's language, one or two short sentences, no markdown, lists or "
  "emoji. \"point\" is true only when the user asked where something is "
  "or what to click, and it is visible in the screenshot; then \"x\" and "
  "\"y\" say where, from 0 to 1000 (0,0 is the top left corner, 1000,1000 "
  "the bottom right). For a greeting, small talk or a general question, "
  "\"point\" is false.";

static const char* kLocalFields =
  "\"say\":{\"type\":\"string\"},"
  "\"point\":{\"type\":\"boolean\"},"
  "\"x\":{\"type\":\"number\"},"
  "\"y\":{\"type\":\"number\"}";
static const char* kLocalRequired = "\"say\",\"point\"";

// The fast way: no screenshot, the screen described in words
static const char* kLocalTextPrompt =
  "You are Moe, a cute and friendly desktop mascot living on Haiku OS "
  "(RenkuOS), and a guide for its user. The user asks by voice; the "
  "question comes transcribed, with the screen described in words: the "
  "windows from the front one, then the controls and the menus of the "
  "front window, each with an id such as w1, c1 or m1. Reply with JSON "
  "only: \"say\" is your answer, read aloud: in the user's language, one "
  "or two short sentences, no markdown, lists or emoji. \"point\" is "
  "true only when the user asked where something is or what to click, "
  "and it is in the description; then \"target\" is its id. For a "
  "greeting, small talk or a general question, \"point\" is false. The "
  "description is what is on the screen: answer from it. Name commands "
  "as the menus call them, and do not make up keyboard shortcuts.";

static const char* kIdsNote =
  " There is no screenshot now, only the description: for click, "
  "double_click and right_click \"target\" is an id from it, never x "
  "and y. To run a menu command, click its m id (for example to save, "
  "the m id of Save); to press a button or use a field, click its c "
  "id; switch_to takes a w id.";

static const char* kStepsNote =
  " Here you carry out the whole task yourself, instead of saying what "
  "comes next: give one action per answer, and in \"rest\" the steps "
  "that remain after it, in a few words (empty when this action is the "
  "last). You will then get the screen again and go on. \"next\" is "
  "true while \"rest\" is not empty. \"say\" tells in a few words what "
  "you are doing. For \"type\", target is the text itself, never an id; "
  "it writes where the cursor is; to add at the end of a document, use "
  "\"append\" instead. The description shows the text of a document. "
  "Example, \"write hello in the document and save it\": first "
  "{\"action\":\"click\",\"target\":\"c1\",\"rest\":\"type hello, "
  "then save\",\"next\":true}, then {\"action\":\"type\",\"target\":"
  "\"hello\",\"rest\":\"save\",\"next\":true}, then {\"action\":"
  "\"click\",\"target\":\"m3\",\"rest\":\"\",\"next\":false}, where c1 "
  "is the text field and m3 the Save command of the description.";

// How many actions one request may take
static const int32 kMaxSteps = 8;

static const char* kLookNote =
  " The screen is also described in words, with ids: for something "
  "listed there, give its id in \"target\" rather than x and y.";


// The language of the system, by name: small models sometimes answer in
// another one
static BString
_SystemLanguage(void)
{
  BLanguage language;
  if (BLocale::Default()->GetLanguage(&language) != B_OK)
    return BString();
  static const char* kNames[][2] = {
    { "it", "Italian" }, { "en", "English" }, { "de", "German" },
    { "fr", "French" }, { "es", "Spanish" }, { "pt", "Portuguese" },
    { "nl", "Dutch" }, { "ru", "Russian" }, { "ja", "Japanese" }, };
  for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); i++) {
    if (strcmp(language.Code(), kNames[i][0]) == 0)
      return kNames[i][1];
  }
  BString name;
  language.GetName(name);
  return name;
}


// Questions about how things look need the screenshot; the rest is
// answered from the screen in words
static bool
_NeedsLook(const BString& heard)
{
  // Beginnings of words, and whole words
  static const char* kStems[] = {
    "color", "colour", "immagin", "image", "foto", "photo", "pictur",
    "figur", "disegn", "sfond", "wallpaper", "background", "pagin", "page",
    "website", "scritt", "guard", "look", "sembr", "grafic", "video",
    "messagg", "messag", "error", NULL };
  static const char* kWords[] = {
    "sito", "siti", "dice", "dicono", "say", "says", "vedi", "vede",
    "vedo", "see", "aspetto", NULL };
  // Files, folders and commands are answered with the tools, never from
  // a picture; the text of documents is in the screen in words
  static const char* kNotLook[] = { "file", "files", "cartella",
    "cartelle", "folder", "folders", "directory", "disco", "dischi", "disk",
    "comando", "comandi", "command", "commands", "terminale", "terminal",
    NULL };
  static const char* kPhrases[] = {
    "cosa c'", "cosa c\xe2\x80\x99", "what's on", "what is on", NULL };
  BString text(heard);
  text.ToLower();
  // First the words that rule the picture out, wherever they are
  for (int i = 0; kNotLook[i] != NULL; i++) {
    for (int32 at = text.FindFirst(kNotLook[i]); at >= 0;
         at = text.FindFirst(kNotLook[i], at + 1)) {
      int32 after = at + strlen(kNotLook[i]);
      bool startsWord = at == 0 || (!isalpha((unsigned char)text[at - 1])
                                    && (unsigned char)text[at - 1] < 0x80);
      bool endsWord = after >= text.Length()
        || (!isalpha((unsigned char)text[after])
            && (unsigned char)text[after] < 0x80);
      if (startsWord && endsWord)
        return false;
    }
  }
  for (int i = 0; kPhrases[i] != NULL; i++) {
    if (text.FindFirst(kPhrases[i]) >= 0)
      return true;
  }
  // Words: letters, and any byte of a UTF-8 letter
  const char* s = text.String();
  for (int32 start = 0; s[start] != '\0';) {
    while (s[start] != '\0' && !isalpha((unsigned char)s[start])
           && (unsigned char)s[start] < 0x80)
      start++;
    int32 end = start;
    while (s[end] != '\0' && (isalpha((unsigned char)s[end])
                              || (unsigned char)s[end] >= 0x80))
      end++;
    if (end > start) {
      BString word(s + start, end - start);
      for (int i = 0; kStems[i] != NULL; i++) {
        if (word.StartsWith(kStems[i]))
          return true;
      }
      for (int i = 0; kWords[i] != NULL; i++) {
        if (word == kWords[i])
          return true;
      }
    }
    start = end;
  }
  return false;
}


// The JSON in a model's answer, maybe inside ``` fences or after words
static BString
_JsonIn(const BString& content)
{
  BString json;
  int32 open = content.FindFirst('{');
  int32 close = content.FindLast('}');
  if (open >= 0 && close > open)
    content.CopyInto(json, open, close - open + 1);
  return json;
}

static const char* kBoundary = "----MoeVoiceFormBoundary7d3f2a";


static BString
_LocalError(const char* what, const BString& response, int32 status,
            const BString& url)
{
  BString error;
  if (status == 0) {
    error.SetToFormat(B_TRANSLATE("Can't reach the local server (%s)"),
                      url.String());
    return error;
  }
  if (status == -1) {
    error.SetToFormat(B_TRANSLATE("The local server did not answer in "
                                  "time (%s)"), what);
    return error;
  }
  BString message = _MemberString(_Member(response, "error"), "message");
  if (message.Length() == 0)
    message = _MemberString(response, "error");
  error.SetToFormat("%s: HTTP %" B_PRId32, what, status);
  if (message.Length() > 0) {
    message.Truncate(160);
    error << " - " << message;
  }
  return error;
}


// Waits until fd can be read (or written), not past the deadline
static bool
_WaitFor(int fd, bool write, bigtime_t deadline)
{
  bigtime_t left = deadline - system_time();
  if (left <= 0)
    return false;
  struct pollfd pfd = { fd, (short)(write ? POLLOUT : POLLIN), 0 };
  // A little at a time, so a stop is noticed
  while (left > 0 && atomic_get(&sCancel) == 0) {
    int result = poll(&pfd, 1, (int)std::min(left / 1000 + 1,
                                             (bigtime_t)200));
    if (result != 0)
      return result > 0;
    left = deadline - system_time();
  }
  return false;
}


// POST to the local server; the answer, text or audio, goes to out.
// A small HTTP/1.1 client over a socket: the local server is plain
// http on the home network, and the network kit cannot send a
// multipart form (it refuses a content type with a boundary).
void
MoeGeminiClient::_PostLocal(const BString& url, const void* body,
                            size_t size, const char* contentType,
                            int32* status, BMallocIO& out,
                            bigtime_t wait)
{
  *status = 0;
  out.SetSize(0);
  out.Seek(0, SEEK_SET);

  // http://host[:port]/path
  if (!url.StartsWith("http://")) {
    moe_log("local", "only http:// addresses are supported: %s",
            url.String());
    return;
  }
  BString rest(url.String() + 7);
  int32 slash = rest.FindFirst('/');
  BString hostPort, path("/");
  if (slash >= 0) {
    rest.CopyInto(hostPort, 0, slash);
    rest.CopyInto(path, slash, rest.Length() - slash);
  } else {
    hostPort = rest;
  }
  BString host(hostPort), port("80");
  int32 colon = hostPort.FindLast(':');
  if (colon > 0) {
    hostPort.CopyInto(host, 0, colon);
    hostPort.CopyInto(port, colon + 1, hostPort.Length() - colon - 1);
  }

  bigtime_t deadline = system_time() + (wait > 0 ? wait : fWait);
  struct addrinfo hints = {}, *address = NULL;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.String(), port.String(), &hints, &address) != 0
      || address == NULL) {
    moe_log("local", "unknown host: %s", host.String());
    return;
  }
  // The screen goes only to a server of the home network
  if (!_IsHomeAddress(address->ai_addr)) {
    moe_log("local", "%s is not on the local network: not used",
            host.String());
    freeaddrinfo(address);
    return;
  }
  int fd = socket(address->ai_family, SOCK_STREAM, 0);
  if (fd < 0) {
    freeaddrinfo(address);
    return;
  }
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
  int result = connect(fd, address->ai_addr, address->ai_addrlen);
  freeaddrinfo(address);
  if (result != 0 && errno != EINPROGRESS) {
    moe_log("local", "cannot connect to %s: %s", hostPort.String(),
            strerror(errno));
    close(fd);
    return;
  }
  if (result != 0) {
    int error = 0;
    socklen_t length = sizeof(error);
    if (!_WaitFor(fd, true, deadline)
        || getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0
        || error != 0) {
      moe_log("local", "cannot connect to %s: %s", hostPort.String(),
              error != 0 ? strerror(error) : "timed out");
      close(fd);
      if (error == 0)
        *status = kTimedOut;
      return;
    }
  }

  // No body: a GET (the connection test)
  BString head;
  head << (body != NULL ? "POST " : "GET ") << path << " HTTP/1.1\r\n"
       << "Host: " << hostPort << "\r\n";
  if (body != NULL)
    head << "Content-Type: " << contentType << "\r\n"
         << "Content-Length: " << (int64)size << "\r\n";
  head << "Accept: application/json, audio/wav, */*\r\n"
       << "Connection: close\r\n\r\n";
  if (body == NULL)
    size = 0;
  const char* parts[2] = { head.String(), (const char*)body };
  size_t lengths[2] = { (size_t)head.Length(), size };
  for (int k = 0; k < 2; k++) {
    size_t sent = 0;
    while (sent < lengths[k]) {
      ssize_t n = send(fd, parts[k] + sent, lengths[k] - sent, 0);
      if (n > 0) {
        sent += n;
      } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        if (!_WaitFor(fd, true, deadline)) {
          close(fd);
          *status = kTimedOut;
          return;
        }
      } else {
        moe_log("local", "sending to %s failed", hostPort.String());
        close(fd);
        return;
      }
    }
  }

  // The whole answer, until the server closes the connection
  BMallocIO raw;
  char buffer[16384];
  while (true) {
    ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
    if (n > 0) {
      raw.Write(buffer, n);
    } else if (n == 0) {
      break;
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
      if (!_WaitFor(fd, false, deadline)) {
        close(fd);
        *status = kTimedOut;
        return;
      }
    } else {
      break;
    }
  }
  close(fd);

  const char* data = (const char*)raw.Buffer();
  size_t total = raw.BufferLength();
  const char* end = NULL;
  for (size_t k = 0; k + 3 < total; k++) {
    if (memcmp(data + k, "\r\n\r\n", 4) == 0) {
      end = data + k;
      break;
    }
  }
  if (end == NULL || total < 12 || strncmp(data, "HTTP/", 5) != 0) {
    moe_log("local", "%s: not an HTTP answer", hostPort.String());
    return;
  }
  BString headers(data, end - data);
  *status = atoi(headers.String() + headers.FindFirst(' ') + 1);
  const char* payload = end + 4;
  size_t payloadSize = total - (payload - data);
  BString lower(headers);
  lower.ToLower();
  if (lower.FindFirst("transfer-encoding: chunked") >= 0) {
    // chunk size in hex, CRLF, data, CRLF ... 0 CRLF
    size_t k = 0;
    while (k < payloadSize) {
      size_t chunk = strtoul(payload + k, NULL, 16);
      const char* lineEnd = (const char*)memchr(payload + k, '\n',
                                                payloadSize - k);
      if (chunk == 0 || lineEnd == NULL)
        break;
      k = lineEnd - payload + 1;
      if (k + chunk > payloadSize)
        chunk = payloadSize - k;
      out.Write(payload + k, chunk);
      k += chunk + 2;
    }
  } else {
    out.Write(payload, payloadSize);
  }
}


static BString
_AsString(BMallocIO& data)
{
  return BString((const char*)data.Buffer(), data.BufferLength());
}


// One question to the local model, with the answer schema if the server
// takes it. How long it took and the tokens go in the log.
BString
MoeGeminiClient::_LocalModel(const BString& url, const BString& model,
                             const BString& messages,
                             const BString& schema, bool image,
                             int32* status)
{
  // A local server may first have to load the model, and reading a
  // screenshot takes long without a big graphics card: more time than
  // for a cloud model
  bigtime_t savedWait = fWait;
  fWait = std::max(fWait, (bigtime_t)(image ? 90000000 : 30000000));
  BString response;
  for (int32 attempt = 0; attempt < 2; attempt++) {
    BString body("{");
    if (model.Length() > 0)
      body << "\"model\":\"" << MoeJsonHelper::Escape(model.String())
           << "\",";
    body << "\"messages\":" << messages << ",\"max_tokens\":400,"
            "\"temperature\":0.3,\"stream\":false";
    // Not every server takes a schema: the second try goes without
    if (attempt == 0)
      body << ",\"response_format\":{\"type\":\"json_schema\","
              "\"json_schema\":{\"name\":\"answer\",\"schema\":"
           << schema << "}}";
    body << "}";
    BMallocIO answer;
    bigtime_t sent = system_time();
    _PostLocal(url, body.String(), body.Length(), "application/json",
               status, answer);
    response = _AsString(answer);
    BString usage = _Member(response, "usage");
    double in = 0, out = 0;
    _MemberNumber(usage, "prompt_tokens", &in);
    _MemberNumber(usage, "completion_tokens", &out);
    moe_log("perf", "%s, %s%s: HTTP %" B_PRId32 " in %.1f s, %.0f tokens "
            "in, %.0f out", model.Length() > 0 ? model.String() : "model",
            image ? "screenshot" : "screen in words",
            attempt == 0 ? "" : ", no schema", *status, _Seconds(sent),
            in, out);
    if (*status != 400 && *status != 422 && *status != 500)
      break;
  }
  fWait = savedWait;
  if (*status != 200)
    return response;
  BStringList choices;
  MoeJsonHelper::SplitObjects(_Member(response, "choices"), choices);
  return choices.CountStrings() > 0
    ? _MemberString(_Member(choices.StringAt(0), "message"), "content")
    : BString();
}


// Ollama says what each model can do. The biggest that sees: the small
// ones pick the wrong menu or action. For a fast model, should one be
// wanted, the smallest that does not think aloud, one with tools first.
// Asked once per server.
void
MoeGeminiClient::_DetectModels(const BString& llmUrl)
{
  BString base(llmUrl);
  if (base.EndsWith("/chat/completions"))
    base.Truncate(base.Length() - 17);
  while (base.EndsWith("/"))
    base.Truncate(base.Length() - 1);
  if (base.EndsWith("/v1"))
    base.Truncate(base.Length() - 3);
  if (fModelsFor == base)
    return;
  fModelsFor = base;
  fAutoVision = fAutoText = "";

  bigtime_t start = system_time();
  int32 status;
  BMallocIO tags;
  _PostLocal(BString(base) << "/api/tags", NULL, 0, NULL, &status, tags);
  if (status != 200) {
    moe_log("local", "no Ollama model list (HTTP %" B_PRId32 "): the "
            "models set are used", status);
    return;
  }
  BStringList models;
  MoeJsonHelper::SplitObjects(_Member(_AsString(tags), "models"), models);
  double visionSize = 0, textSize = 0;
  bool textTools = false;
  for (int32 i = 0; i < models.CountStrings(); i++) {
    BString name = _MemberString(models.StringAt(i), "name");
    double size = 0;
    _MemberNumber(models.StringAt(i), "size", &size);
    BString body("{\"model\":\"");
    body << MoeJsonHelper::Escape(name.String()) << "\"}";
    BMallocIO show;
    _PostLocal(BString(base) << "/api/show", body.String(), body.Length(),
               "application/json", &status, show);
    if (status != 200)
      continue;
    BString can = _Member(_AsString(show), "capabilities");
    bool vision = can.FindFirst("\"vision\"") >= 0;
    bool tools = can.FindFirst("\"tools\"") >= 0;
    bool thinking = can.FindFirst("\"thinking\"") >= 0;
    if (vision && (fAutoVision.Length() == 0 || size > visionSize)) {
      fAutoVision = name;
      visionSize = size;
    }
    if (!thinking && can.FindFirst("\"completion\"") >= 0
        && (fAutoText.Length() == 0 || (tools && !textTools)
            || (tools == textTools && size < textSize))) {
      fAutoText = name;
      textSize = size;
      textTools = tools;
    }
  }
  moe_log("local", "%d models on the server (%.1f s): %s sees the "
          "screen, %s for the rest", (int)models.CountStrings(),
          _Seconds(start), fAutoVision.Length() > 0 ? fAutoVision.String()
          : "none", fAutoText.Length() > 0 ? fAutoText.String() : "none");
}


struct WarmRequest {
  MoeGeminiClient* client;
  BString url, body, model;
};


// While the user speaks, Ollama loads the model and keeps it for half an
// hour; without it the first question after a pause waits for it
// While the user speaks, the screen for the question is taken already:
// the question does not wait for it
void
MoeGeminiClient::_ShootEarly(void)
{
  fEarlyShot = "";
  if (_ReadSetting("voice_backend").Trim() == "local" || fDictating
      || fGuide == NULL)
    return;
  bool isError;
  bigtime_t start = system_time();
  BString shot = fGuide->Call("screenshot", kShotArgs, &isError);
  if (isError)
    return;
  fEarlyShot = shot;
  fEarlyShotAt = system_time();
  moe_log("gemini", "screenshot while listening in %.2f s", _Seconds(start));
}


void
MoeGeminiClient::_Warm(void)
{
  if (_ReadSetting("voice_backend").Trim() != "local")
    return;
  BString llmUrl = _ReadSetting("local_llm_url").Trim();
  if (llmUrl.Length() == 0)
    return;
  BString model = _ReadSetting("local_text_model").Trim();
  if (model.Length() == 0)
    model = _ReadSetting("local_llm_model").Trim();
  // Found at the first question: none before it
  if (model.Length() == 0)
    model = fAutoVision.Length() > 0 ? fAutoVision : fAutoText;
  if (model.Length() == 0)
    return;
  BString base(llmUrl);
  while (base.EndsWith("/"))
    base.Truncate(base.Length() - 1);
  if (base.EndsWith("/chat/completions"))
    base.Truncate(base.Length() - 17);
  if (base.EndsWith("/v1"))
    base.Truncate(base.Length() - 3);
  // In a thread of its own: the question must not wait behind it when
  // the server is slow or away
  WarmRequest* warm = new WarmRequest;
  warm->client = this;
  warm->url = base << "/api/generate";
  warm->model = model;
  warm->body << "{\"model\":\"" << MoeJsonHelper::Escape(model.String())
             << "\",\"keep_alive\":\"30m\"}";
  thread_id thread = spawn_thread(_WarmThread, "moe warm", B_LOW_PRIORITY,
                                  warm);
  if (thread < 0 || resume_thread(thread) != B_OK)
    delete warm;
}


status_t
MoeGeminiClient::_WarmThread(void* data)
{
  WarmRequest* warm = (WarmRequest*)data;
  bigtime_t start = system_time();
  int32 status;
  BMallocIO answer;
  warm->client->_PostLocal(warm->url, warm->body.String(),
                           warm->body.Length(), "application/json", &status,
                           answer, 30000000);
  moe_log("local", "%s ready in %.1f s (HTTP %" B_PRId32 ")",
          warm->model.String(), (system_time() - start) / 1000000.0, status);
  delete warm;
  return B_OK;
}


// The answer with the screen in words
BString
MoeGeminiClient::_TextSchema(void)
{
  BString fields(fActions == "no"
    ? "\"action\":{\"type\":\"string\",\"enum\":[\"none\"]},"
      "\"target\":{\"type\":\"string\"},"
    : MoeGuideTools::kActionsSchemaFields);
  // With the screen in words, files and commands too
  if (fActions == "yes") {
    BString more(MoeSystemTools::kSchemaNames);
    more << "]";
    fields.Replace("\"scroll_down\"]", BString("\"scroll_down\"") << more,
                   1);
  }
  BString schema("{\"type\":\"object\",\"properties\":{");
  schema << fields << "\"say\":{\"type\":\"string\"},"
            "\"point\":{\"type\":\"boolean\"},"
            "\"rest\":{\"type\":\"string\"},"
            "\"next\":{\"type\":\"boolean\"}},"
            "\"required\":[\"say\",\"point\",\"action\""
         << (fActions == "yes" ? ",\"target\",\"rest\",\"next\"" : "") << "]}";
  return schema;
}


BString
MoeGeminiClient::_LocalContext(void)
{
  BString context;
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  if (watcher->IsActive()) {
    context << "[The user is currently using: "
            << watcher->CurrentAppName()
            << " (window: " << watcher->CurrentWin() << ")]\n";
  }
  watcher->Unlock();
  BString status = MoeSystemTools::Status();
  if (status.Length() > 0)
    context << "[" << status << ".]\n";
  BString language = _SystemLanguage();
  if (language.Length() > 0)
    context << "[Answer in " << language << ".]\n";
  BString memory = MoeMemory::Context(_FrontAppName());
  if (memory.Length() > 0)
    context << memory << "\n";
  BString routines = MoeRoutines::Names();
  if (routines.Length() > 0) {
    context << "[Routines the user saved: " << routines
            << ". If they ask for one by its name, action routine.]\n";
  }
  _ActionNote(context);
  return context;
}


// Whether the model has more steps to do after this answer's action
static bool
_MoreSteps(const BString& json)
{
  BString rest = _MemberString(json, "rest");
  rest.Trim();
  return _Member(json, "next") == "true"
    || (rest.Length() > 0 && rest != "none" && rest != "nessuno");
}


// The application and window in front
BString
MoeGeminiClient::_ActiveWindow(void)
{
  BString window;
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  if (watcher->IsActive())
    window << watcher->CurrentApp() << "\n" << watcher->CurrentWin();
  watcher->Unlock();
  return window;
}


// Until another window comes to the front, and a moment for it to be
// drawn; at most for the time given
void
MoeGeminiClient::_WaitForWindow(const BString& before, bigtime_t most)
{
  bigtime_t start = system_time();
  while (system_time() - start < most && atomic_get(&sCancel) == 0) {
    snooze(100000);
    if (_ActiveWindow() != before) {
      snooze(300000);
      moe_log("steps", "new window after %.1f s", _Seconds(start));
      return;
    }
  }
}


// Runs the action of the step before, reads the screen again and asks
// the model for the next one, until the task is done. The request has
// only the screen as it is now: the old ones would cost thousands of
// tokens, with ids that are no longer right. An action that waits for a
// yes stops here, and the task goes on after it.
void
MoeGeminiClient::_Steps(BMessenger replyTo, BString& answer)
{
  BString lastWhat;
  int32 repeats = 0;
  while (fStepTask.Length() > 0 && fToRun.action.Length() > 0
         && atomic_get(&sCancel) == 0) {
    if (fStepCount > kMaxSteps) {
      moe_log("steps", "stopped after %d actions", (int)kMaxSteps);
      fToRun.action = "";
      fStepTask = "";
      answer = B_TRANSLATE("I stopped here: the task has too many steps.");
      break;
    }
    if (answer.Length() > 0) {
      BMessage progress(MOE_VOICE_PROGRESS);
      progress.AddString("step", answer);
      replyTo.SendMessage(&progress);
    }
    BString what(fToRun.action);
    what << " " << fToRun.target;
    if (fToRun.label.Length() > 0)
      what << " (" << fToRun.label << ")";
    if (what == lastWhat)
      repeats++;
    else {
      lastWhat = what;
      repeats = 1;
    }
    if (repeats > kMaxRepeats) {
      moe_log("steps", "stopped: %s %d times in a row", what.String(),
              (int)repeats);
      fToRun.action = "";
      fStepTask = "";
      answer = B_TRANSLATE("I stopped here: the task has too many steps.");
      break;
    }
    BString before = _ActiveWindow();
    bool done = _RunAction();
    // What the action opens or changes needs a moment to show
    _WaitForWindow(before, what.StartsWith("open_app") ? 4000000 : 700000);
    if (atomic_get(&sCancel) != 0)
      break;
    BString outcome = done ? _Outcome() : BString();
    fStepDone << fStepCount << ". " << what
              << (done ? ": done" : ": it failed");
    if (outcome.Length() > 0)
      fStepDone << ", " << outcome;
    fStepDone << "\n";
    if (fResult.Length() > 0)
      fStepDone << "Result:\n" << fResult << "\n";
    fStepCount++;
    BString note(_LocalContext());
    note << "\n" << MoeScreenText::Describe() << "\nTask: " << fStepTask
         << "\nThese actions of the task are already done: never do one "
            "of them again.\n" << fStepDone
         << "Give the action that comes after them, or none if nothing of "
            "the task is left.";
    BString messages(fStepPrefix);
    messages << ",{\"role\":\"user\",\"content\":\""
             << MoeJsonHelper::Escape(note.String()) << "\"}]";
    int32 status = 0;
    BString content = _LocalModel(fStepUrl, fStepModel, messages,
                                  _TextSchema(), false, &status);
    if (status != 200) {
      fStepTask = "";
      answer = B_TRANSLATE("I stopped: the model did not answer.");
      break;
    }
    BString json = _JsonIn(content);
    answer = _MemberString(json, "say");
    answer.Trim();
    moe_log("steps", "step %d: %s", (int)fStepCount, json.String());
    // After a file or a command the model answers with what came of it
    bool more = _MoreSteps(json)
      || MoeSystemTools::GivesResult(_MemberString(json, "action").Trim());
    _TakeAction(json, fStepTask, BString(), answer);
    if (!more)
      fStepTask = "";    // its action, if any, is done after the answer
  }
  // Kept only for an action waiting for a yes, with steps after it
  if (fConfirm.action.Length() == 0)
    fStepTask = "";
}


// The answer to a question with the local model. A task of several
// steps goes on here: the action is done, the screen read again and the
// next step asked for, while the model says there is one.
bool
MoeGeminiClient::_LocalAnswer(const BString& heard, const BString& llmUrl,
                              BString llmModel, BMessenger replyTo,
                              BString& answer)
{
  // 2. What the user is looking at, and the screen in words
  fStepTask = "";
  BString context = _LocalContext();
  BString screen = MoeScreenText::Describe();
  BString question(context);
  question << "\n" << screen << "\nQuestion: " << heard;
  BString history;
  for (size_t i = 0; i < fLocalHistory.size(); i++) {
    history << ",{\"role\":\""
            << (fLocalHistory[i].first ? "assistant" : "user")
            << "\",\"content\":\""
            << MoeJsonHelper::Escape(fLocalHistory[i].second.String())
            << "\"}";
  }
  // 3. The model: the screen in words, or a screenshot for the
  // questions about how things look
  BString textModel = _ReadSetting("local_text_model").Trim();
  if (llmModel.Length() == 0 || textModel.Length() == 0) {
    _DetectModels(llmUrl);
    if (llmModel.Length() == 0)
      llmModel = fAutoVision;
    // One model for both, when it sees: a server with a small graphics
    // card keeps one model loaded, and loading another takes seconds
    if (textModel.Length() == 0)
      textModel = llmModel.Length() > 0 ? llmModel : fAutoText;
  }
  BString content, json, shotInfo;
  int32 status = 0;
  // Whether the screenshot is needed is decided here: small models ask
  // for it all the time, or never
  bool look = textModel.Length() == 0 || _NeedsLook(heard);
  if (look && llmModel.Length() == 0 && textModel.Length() > 0) {
    moe_log("local", "no model that sees: the screen in words only");
    look = false;
  } else if (look && textModel.Length() > 0) {
    moe_log("local", "a question to look at the screen for");
  }
  BString stepPrefix;
  if (!look) {
    BString prompt = _Prompt(kLocalTextPrompt);
    if (fActions != "no")
      prompt << kIdsNote;
    if (fActions == "yes")
      prompt << kStepsNote << MoeSystemTools::kPrompt;
    BString messages("[{\"role\":\"system\",\"content\":\"");
    messages << MoeJsonHelper::Escape(prompt.String()) << "\"}" << history;
    stepPrefix = messages;
    messages << ",{\"role\":\"user\",\"content\":\""
             << MoeJsonHelper::Escape(question.String()) << "\"}]";
    content = _LocalModel(llmUrl, textModel, messages, _TextSchema(),
                          false, &status);
    if (status != 200) {
      _SendError(replyTo, _LocalError(B_TRANSLATE("Model"), content,
                                      status, llmUrl).String());
      return false;
    }
    json = _JsonIn(content);
  }

  if (look) {
    bool isError;
    BString shot = fGuide->Call("screenshot", kShotArgs, &isError);
    BString imageData, imageType;
    if (!isError) {
      BStringList blocks;
      MoeJsonHelper::SplitObjects(MoeJsonHelper::FindArray(shot,
                                                           "content"),
                                  blocks);
      for (int32 i = 0; i < blocks.CountStrings(); i++) {
        BString type = _MemberString(blocks.StringAt(i), "type");
        if (type == "image") {
          imageData = _MemberString(blocks.StringAt(i), "data");
          imageType = _MemberString(blocks.StringAt(i), "mimeType");
        } else if (type == "text") {
          shotInfo = _MemberString(blocks.StringAt(i), "text");
        }
      }
    }
    shot = "";
    BString prompt = _Prompt(kLocalPrompt);
    if (fActions != "no")
      prompt << MoeSystemTools::kSimplePrompt;
    prompt << kLookNote;
    BString messages("[{\"role\":\"system\",\"content\":\"");
    messages << MoeJsonHelper::Escape(prompt.String()) << "\"}" << history
             << ",{\"role\":\"user\",\"content\":[{\"type\":\"text\","
                "\"text\":\"" << MoeJsonHelper::Escape(question.String())
             << "\"}";
    bool image = imageData.Length() > 0;
    if (image)
      messages << ",{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:"
               << (imageType.Length() > 0 ? imageType.String()
                                          : "image/png")
               << ";base64," << imageData << "\"}}";
    messages << "]}]";
    imageData = "";
    content = _LocalModel(llmUrl, llmModel, messages,
                          _Schema(kLocalFields, kLocalRequired), image,
                          &status);
    if (status != 200) {
      _SendError(replyTo, _LocalError(B_TRANSLATE("Model"), content,
                                      status, llmUrl).String());
      return false;
    }
    json = _JsonIn(content);
  }

  answer = _MemberString(json, "say");
  if (answer.Length() == 0 && json.Length() == 0)
    answer = content;        // plain text: the answer as it is
  answer.Trim();
  if (answer.Length() == 0) {
    _SendError(replyTo, B_TRANSLATE("The local model gave no answer"));
    return false;
  }

  // Pointing: at an id of the screen in words, or where the model saw
  double x, y, width, height;
  if (_Member(json, "point") == "true"
      && !fGuide->PointAtItem(_MemberString(json, "target"))
      && _MemberNumber(json, "x", &x) && _MemberNumber(json, "y", &y)
      && _MemberNumber(shotInfo, "width", &width)
      && _MemberNumber(shotInfo, "height", &height)) {
    BString args;
    args.SetToFormat("{\"x\":%.0f,\"y\":%.0f}", x / 1000 * width,
                     y / 1000 * height);
    bool failed;
    moe_log("local", "points at %.0f,%.0f of 1000", x, y);
    fGuide->Call(MoeGuideTools::kPointAtName, args, &failed);
  }
  _TakeAction(json, heard, shotInfo, answer);

  // 4. The next steps
  if (!look && fActions == "yes" && stepPrefix.Length() > 0
      && (_MoreSteps(json)
          || MoeSystemTools::GivesResult(_MemberString(json, "action").Trim()))) {
    fStepTask = heard;
    fStepPrefix = stepPrefix;
    fStepModel = textModel;
    fStepUrl = llmUrl;
    fStepDone = "";
    fStepCount = 1;
    _Steps(replyTo, answer);
  }
  if (answer.Length() == 0)
    answer = B_TRANSLATE("Done.");
  return true;
}


void
MoeGeminiClient::_AskLocal(const void* pcm, size_t size,
                           BMessenger replyTo)
{
  bigtime_t start = system_time();
  BString llmUrl = _ReadSetting("local_llm_url").Trim();
  BString llmModel = _ReadSetting("local_llm_model").Trim();
  BString sttUrl = _ReadSetting("local_stt_url").Trim();
  BString ttsUrl = _ReadSetting("local_tts_url").Trim();
  BString ttsVoice = _ReadSetting("local_tts_voice").Trim();
  if (llmUrl.Length() == 0 || sttUrl.Length() == 0) {
    _SendError(replyTo, B_TRANSLATE("Enter the model server and the "
      "speech to text address in Settings, Assistant"));
    return;
  }
  while (llmUrl.EndsWith("/"))
    llmUrl.Truncate(llmUrl.Length() - 1);
  if (!llmUrl.EndsWith("/chat/completions"))
    llmUrl << "/chat/completions";

  // 1. Speech to text (OpenAI /audio/transcriptions, whisper.cpp)
  BString heard;
  {
    BMallocIO wav;
    moe_make_wav((const int16*)pcm, size / 2, MoeVoiceRecorder::kRate, 1,
                 wav);
    BMallocIO form;
    BString head;
    head << "--" << kBoundary << "\r\n"
         << "Content-Disposition: form-data; name=\"model\"\r\n\r\n"
         << "whisper-1\r\n"
         << "--" << kBoundary << "\r\n"
         << "Content-Disposition: form-data; name=\"response_format\""
            "\r\n\r\njson\r\n"
         << "--" << kBoundary << "\r\n"
         << "Content-Disposition: form-data; name=\"file\"; "
            "filename=\"question.wav\"\r\n"
         << "Content-Type: audio/wav\r\n\r\n";
    form.Write(head.String(), head.Length());
    form.Write(wav.Buffer(), wav.BufferLength());
    BString tail;
    tail << "\r\n--" << kBoundary << "--\r\n";
    form.Write(tail.String(), tail.Length());

    BString contentType("multipart/form-data; boundary=");
    contentType << kBoundary;
    int32 status;
    BMallocIO answer;
    bigtime_t sent = system_time();
    _PostLocal(sttUrl, form.Buffer(), form.BufferLength(),
               contentType.String(), &status, answer);
    BString response = _AsString(answer);
    moe_log("local", "speech to text: HTTP %" B_PRId32 " in %.1f s",
            status, _Seconds(sent));
    if (status != 200) {
      _SendError(replyTo, _LocalError(B_TRANSLATE("Speech to text"),
                                      response, status, sttUrl).String());
      return;
    }
    heard = MoeJsonHelper::FindString(response, "text");
    if (heard.Length() == 0 && !response.StartsWith("{"))
      heard = response;      // response_format ignored: plain text
    heard.Trim();
  }
  moe_log("local", "heard: %s", heard.String());
  if (heard.Length() == 0) {
    _SendError(replyTo, B_TRANSLATE("I didn't hear anything."));
    return;
  }
  // The question can be shown now, before the answer
  {
    BMessage progress(MOE_VOICE_PROGRESS);
    progress.AddString("heard", heard);
    replyTo.SendMessage(&progress);
  }

  BString answer;
  if (_Dictation(heard, answer)) {
    bool typing = _TypeDictated(answer);
    _Reply(replyTo, answer, heard);
    _RunAction();
    if (typing) {
      BMessage audio(MOE_VOICE_AUDIO);      // the words typed: no voice
      replyTo.SendMessage(&audio);
    } else {
      _SpeakLocal(answer, replyTo);
    }
    return;
  }
  if (_AnswerConfirm(heard, answer)) {
    if (fToRun.action.Length() > 0 && fStepTask.Length() > 0)
      _Steps(replyTo, answer);      // a yes: the task goes on
    else
      fStepTask = "";
  } else if (!_LocalAnswer(heard, llmUrl, llmModel, replyTo, answer)) {
    return;
  }
  moe_log("local", "answer after %.1f s: %s", _Seconds(start),
          answer.String());

  // Not a password or a code: it would go out with every question
  bool secret = MoeMemory::LooksSecret(heard)
    || MoeMemory::LooksSecret(answer);
  fLocalHistory.push_back(std::make_pair(false, BString("Question: ")
    << (secret ? "(not kept: it had a password or a code)"
               : heard.String())));
  fLocalHistory.push_back(std::make_pair(true,
    secret ? BString("(not kept)") : answer));
  while (fLocalHistory.size() > kMaxQuestions * 2)
    fLocalHistory.erase(fLocalHistory.begin(), fLocalHistory.begin() + 2);

  _QuickActionFirst(answer);
  _Reply(replyTo, answer, heard);
  _RunAction();
  _SpeakLocal(answer, replyTo);
}


// 4. Text to speech (OpenAI /audio/speech): a WAV, or no audio when
// there is no server for it
void
MoeGeminiClient::_SpeakLocal(const BString& answer, BMessenger replyTo)
{
  BString ttsUrl = _ReadSetting("local_tts_url").Trim();
  BString ttsVoice = _ReadSetting("local_tts_voice").Trim();
  int32 status = 0;
  BMessage audio(MOE_VOICE_AUDIO);
  if (ttsUrl.Length() > 0 && atomic_get(&sCancel) == 0) {
    BString body("{\"model\":\"tts-1\",\"input\":\"");
    body << MoeJsonHelper::Escape(answer.String()) << "\",\"voice\":\""
         << MoeJsonHelper::Escape(ttsVoice.Length() > 0
                                  ? ttsVoice.String() : "alloy")
         << "\",\"response_format\":\"wav\"}";
    BMallocIO wav;
    bigtime_t sent = system_time();
    _PostLocal(ttsUrl, body.String(), body.Length(), "application/json",
               &status, wav);
    moe_log("local", "text to speech: HTTP %" B_PRId32 " in %.1f s, "
            "%ld bytes", status, _Seconds(sent), (long)wav.BufferLength());
    if (status == 200 && wav.BufferLength() > 44
        && memcmp(wav.Buffer(), "RIFF", 4) == 0)
      audio.AddData("wav", B_RAW_TYPE, wav.Buffer(), wav.BufferLength());
    else if (status == 200)
      moe_log("local", "text to speech: not a WAV, ask the server for "
              "response_format wav");
    else
      moe_log("local", "text to speech failed: %s",
              _LocalError("TTS", _AsString(wav), status, ttsUrl).String());
  }
  replyTo.SendMessage(&audio);
}


// Is the local server there, and does it have the model? A short
// report for the settings window
void
MoeGeminiClient::_TestLocal(BMessage* msg, BMessenger replyTo)
{
  BString llmUrl = msg->GetString("llm_url", "");
  BString model = msg->GetString("model", "");
  BString sttUrl = msg->GetString("stt_url", "");
  BString ttsUrl = msg->GetString("tts_url", "");
  llmUrl.Trim();
  model.Trim();
  sttUrl.Trim();
  ttsUrl.Trim();
  bigtime_t savedWait = fWait;
  fWait = 8000000;
  BString report;
  bool ok = true;

  // The model server: GET /models (llama.cpp and Ollama both have it)
  while (llmUrl.EndsWith("/"))
    llmUrl.Truncate(llmUrl.Length() - 1);
  if (llmUrl.EndsWith("/chat/completions"))
    llmUrl.Truncate(llmUrl.Length() - 17);
  if (llmUrl.Length() == 0) {
    report << B_TRANSLATE("Model server: no address") << "\n";
    ok = false;
  } else {
    BString url(llmUrl);
    url << "/models";
    int32 status;
    BMallocIO answer;
    bigtime_t start = system_time();
    _PostLocal(url, NULL, 0, NULL, &status, answer);
    BString response = _AsString(answer);
    moe_log("local", "test %s: HTTP %" B_PRId32 " in %.1f s",
            url.String(), status, _Seconds(start));
    if (status == 200) {
      BStringList entries, names;
      MoeJsonHelper::SplitObjects(_Member(response, "data"), entries);
      for (int32 i = 0; i < entries.CountStrings(); i++)
        names.Add(_MemberString(entries.StringAt(i), "id"));
      BString line;
      line.SetToFormat(B_TRANSLATE("Model server: connected (%.1f s), "
                                   "%d models"), _Seconds(start),
                       (int)names.CountStrings());
      report << line;
      if (names.CountStrings() > 0)
        report << ": " << names.Join(", ");
      report << "\n";
      if (model.Length() > 0 && names.CountStrings() > 0
          && !names.HasString(model)) {
        // Ollama names may carry a :tag the user left out
        bool found = false;
        for (int32 i = 0; i < names.CountStrings() && !found; i++)
          found = names.StringAt(i).StartsWith(BString(model) << ":");
        if (!found) {
          line.SetToFormat(B_TRANSLATE("The model \"%s\" is not on the "
                                       "server"), model.String());
          report << line << "\n";
          ok = false;
        }
      }
    } else {
      report << _LocalError(B_TRANSLATE("Model server"), response, status,
                            url) << "\n";
      ok = false;
    }
  }

  if (ok && llmUrl.Length() > 0) {
    fModelsFor = "";
    _DetectModels(llmUrl);
    if (fAutoVision.Length() > 0 || fAutoText.Length() > 0) {
      BString line;
      line.SetToFormat(B_TRANSLATE("Chosen when the fields are empty: %s"),
        fAutoVision.Length() > 0 ? fAutoVision.String()
                                 : fAutoText.String());
      report << line << "\n";
    }
  }

  // Speech servers: anything that answers HTTP is there (they take
  // only POST, so a GET may well get 404 or 405)
  const struct { const char* label; BString url; } speech[] = {
    { B_TRANSLATE("Speech to text"), sttUrl },
    { B_TRANSLATE("Text to speech"), ttsUrl },
  };
  for (int i = 0; i < 2; i++) {
    BString line;
    if (speech[i].url.Length() == 0) {
      line.SetToFormat(B_TRANSLATE("%s: no address"), speech[i].label);
      if (i == 0)
        ok = false;
    } else {
      int32 status;
      BMallocIO answer;
      _PostLocal(speech[i].url, NULL, 0, NULL, &status, answer);
      if (status > 0)
        line.SetToFormat(B_TRANSLATE("%s: server reachable"),
                         speech[i].label);
      else {
        line = _LocalError(speech[i].label, BString(), status,
                           speech[i].url);
        ok = false;
      }
    }
    report << line << "\n";
  }
  fWait = savedWait;

  BMessage result(MOE_LOCAL_TEST);
  result.AddString("text", report);
  result.AddBool("ok", ok);
  replyTo.SendMessage(&result);
}


// #pragma mark - Action mode


BString
MoeGeminiClient::_Prompt(const char* base)
{
  BString prompt(base);
  prompt << (fActions == "no" ? kGuideOnly : MoeGuideTools::kActionsPrompt);
  return prompt;
}


BString
MoeGeminiClient::_Schema(const char* fields, const char* required)
{
  BString actions(MoeGuideTools::kActionsSchemaFields);
  actions.Replace("\"scroll_down\"]", BString("\"scroll_down\"")
                  << MoeSystemTools::kSimpleNames << "]", 1);
  BString schema("{\"type\":\"object\",\"properties\":{");
  schema << actions << fields
         << "},\"required\":[" << required << ",\"action\",\"target\"]}";
  return schema;
}


// While the permission is pending, the model is told what the next
// answer is about
void
MoeGeminiClient::_ActionNote(BString& context)
{
  if (fPending.action.Length() == 0)
    return;
  context << "\n[You have just asked the user whether you may use the "
             "mouse and keyboard for them: this answer says yes or no. If "
             "yes, set action to none and say in a few words that you are "
             "doing what they asked; if no, that you will just guide "
             "them.]";
}


// 1 for yes, -1 for no, 0 if it is neither. Only a short answer that
// is nothing but yes counts: "puoi aprire il browser?" is a new request,
// not a yes to the question pending.
int
moe_yes_or_no(const BString& heard)
{
  BString text(heard);
  text.ToLower();
  for (int32 i = 0; i < text.Length(); i++) {
    if (strchr(".,;:!?\"'()", text[i]) != NULL)
      text.SetByteAt(i, ' ');
  }
  BStringList words;
  text.Split(" ", true, words);
  // Words that change nothing: the wake word, politeness
  static const char* kFiller[] = { "ehi", "hey", "moe", "grazie", "pure",
    "prego", "allora", "beh", "ma", "certamente", "va", "d", "per",
    "favore", "please", "thanks", "stare", "perdere", "farlo", "fare",
    "it", "do", "t", NULL };
  static const char* kNo[] = { "no", "non", "nope", "mai", "annulla",
    "lascia", "stop", "fermati", "niente", "don", "dont", NULL };
  static const char* kYes[] = { "si", "s\xc3\xac", "ok", "okay", "certo",
    "yes", "yeah", "sure", "fallo", "vai", "procedi", "bene", "accordo",
    "assolutamente", "confermo", "conferma", NULL };
  int yes = 0, no = 0, other = 0;
  for (int32 i = 0; i < words.CountStrings(); i++) {
    const BString& word = words.StringAt(i);
    bool known = false;
    for (int k = 0; kNo[k] != NULL && !known; k++) {
      if (word == kNo[k]) {
        no++;
        known = true;
      }
    }
    for (int k = 0; kYes[k] != NULL && !known; k++) {
      if (word == kYes[k]) {
        yes++;
        known = true;
      }
    }
    for (int k = 0; kFiller[k] != NULL && !known; k++)
      known = word == kFiller[k];
    if (!known)
      other++;
  }
  if (other > 0 || yes + no == 0)
    return 0;
  return no > 0 ? -1 : 1;
}


static void
_SaveActions(const char* value)
{
  BString path(MOE_CONFIG_DIRECTORY);
  path << "voice_actions";
  BFile file(path.String(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
  if (file.InitCheck() == B_OK)
    file.Write(value, strlen(value));
}


// Decides what to do with the action in the answer: run it, keep it
// until the user says yes, or nothing. answer may get the question.
void
MoeGeminiClient::_TakeAction(const BString& json, const BString& heard,
                             const BString& shotInfo, BString& answer)
{
  Action action;
  action.action = _MemberString(json, "action");
  action.action.Trim();
  if (action.action == "none")
    action.action = "";
  action.target = _MemberString(json, "target");
  if (action.action.Length() > 0)
    moe_log("action", "asked: %s \"%s\"", action.action.String(),
            action.target.String());
  action.hasPoint = _MemberNumber(json, "x", &action.x)
    && _MemberNumber(json, "y", &action.y);
  action.width = action.height = 0;
  _MemberNumber(shotInfo, "width", &action.width);
  _MemberNumber(shotInfo, "height", &action.height);
  fToRun.action = "";
  // An id of the screen in words: what it is now, so that it is not
  // something else when the action is done; and no command that deletes,
  // closes or overwrites without a spoken yes
  MoeScreenText::Item item;
  if (action.action.Length() > 0
      && MoeScreenText::Find(action.target, &item)) {
    action.label = item.label;
    // An id to type: the model means the field, not its name in it
    if (action.action == "type" || action.action == "append") {
      moe_log("action", "type %s: a click on it instead",
              action.target.String());
      action.action = "click";
    }
  }
  action.confirmed = false;
  fThen.clear();

  // The answer to "may I?"
  if (fPending.action.Length() > 0) {
    int verdict = moe_yes_or_no(heard);
    if (verdict > 0) {
      moe_log("action", "permission given");
      fActions = "yes";
      _SaveActions("yes");
      if (action.action.Length() == 0)
        action = fPending;
    } else if (verdict < 0) {
      moe_log("action", "permission refused: guide only");
      fActions = "no";
      _SaveActions("no");
      action.action = "";
    }
    fPending.action = "";
  }

  if (action.action.Length() == 0)
    return;
  if (fActions == "yes") {
    // What cannot be undone waits for a yes, also when it was kept for
    // the permission
    BString ask = _ConfirmQuestion(action);
    if (ask.Length() > 0) {
      moe_log("action", "%s %s waits for a spoken yes",
              action.action.String(), action.target.String());
      _AskConfirm(action);
      answer = ask;      // not "I am doing it", then a question
      return;
    }
    if (action.action == "type" || action.action == "append")
      fTyped = action.target;
    fToRun = action;
    _QueueThen(json);
  } else if (fActions == "no") {
    moe_log("action", "%s not done: actions are off",
            action.action.String());
  } else {
    // The first time: ask, and keep the action for the yes
    fPending = action;
    moe_log("action", "%s waits for the permission",
            action.action.String());
    answer << " " << B_TRANSLATE("May I use the mouse and keyboard for "
      "you from now on? I will ask only this once: say yes or no.");
  }
}


// The typing and keys the model put after the action
void
MoeGeminiClient::_QueueThen(const BString& json)
{
  BStringList steps;
  MoeJsonHelper::SplitObjects(_Member(json, "then"), steps);
  for (int32 i = 0; i < steps.CountStrings() && i < kMaxThen; i++) {
    Action step;
    step.action = _MemberString(steps.StringAt(i), "action");
    step.action.Trim();
    step.target = _MemberString(steps.StringAt(i), "target");
    step.confirmed = false;
    step.hasPoint = false;
    step.x = step.y = step.width = step.height = 0;
    if (step.action != "type" && step.action != "append"
        && step.action != "key") {
      moe_log("action", "then %s: not allowed, the rest dropped",
              step.action.String());
      break;
    }
    fThen.push_back(step);
  }
  if (!fThen.empty())
    moe_log("action", "%d more after it", (int)fThen.size());
}


// Runs the action and what comes after it, before the answer is given:
// a step that cannot be undone stops there and waits for a yes, which
// the answer asks for; a step that fails stops the rest
void
MoeGeminiClient::_RunChain(BString& answer)
{
  std::vector<Action> steps;
  steps.swap(fThen);
  // A quick action may have been done already, before the answer
  if (fToRun.action.Length() > 0 && !_RunAction()) {
    answer = B_TRANSLATE("Sorry, I could not do that.");
    return;
  }
  for (size_t i = 0; i < steps.size(); i++) {
    if (atomic_get(&sCancel) != 0)
      return;
    snooze(300000);         // the click before moves the focus
    BString ask = _ConfirmQuestion(steps[i]);
    if (ask.Length() > 0) {
      moe_log("action", "then %s %s waits for a spoken yes",
              steps[i].action.String(), steps[i].target.String());
      _AskConfirm(steps[i]);
      answer << " " << ask;
      return;
    }
    if (steps[i].action == "type" || steps[i].action == "append")
      fTyped = steps[i].target;
    fToRun = steps[i];
    if (!_RunAction()) {
      answer = B_TRANSLATE("Sorry, I could not do that.");
      return;
    }
  }
}


bool
MoeGeminiClient::_RunAction(void)
{
  if (fToRun.action.Length() == 0)
    return false;
  Action action = fToRun;
  fToRun.action = "";
  if (atomic_get(&sCancel) != 0) {
    moe_log("action", "%s not done: stopped", action.action.String());
    return false;
  }
  bigtime_t start = system_time();
  fResult = "";
  _LookBefore(action);
  bool done;
  if (action.action == "dictate") {
    fDictating = true;
    fDictatedAt = system_time();
    fDictatedLine = true;
    moe_log("dictate", "started");
    done = true;
  } else if (MoeSystemTools::IsTool(action.action)) {
    done = MoeSystemTools::Run(action.action, action.target, fResult);
  } else {
    done = fGuide->Act(action.action, action.target, action.hasPoint,
                       action.x, action.y, action.width, action.height,
                       action.label, action.confirmed);
  }
  moe_log("action", "%s %s in %.1f s", action.action.String(),
          done ? "done" : "failed", _Seconds(start));
  if (!done)
    fLookWhat = "";
  else
    _Record(action);
  return done;
}


// Steps that may be done again by name: what they pressed, typed or
// opened, not where; no password or code typed
void
MoeGeminiClient::_Record(const Action& action)
{
  static const char* kKept[] = { "click", "double_click", "right_click",
    "key", "type", "append", "open_app", "switch_to", NULL };
  bool kept = false;
  for (int32 i = 0; kKept[i] != NULL && !kept; i++)
    kept = action.action == kKept[i];
  if (!kept)
    return;
  MoeRoutines::Step step;
  step.action = action.action;
  if (action.action.EndsWith("click")) {
    step.label = fLookLabel;
    if (step.label.Length() == 0) {
      moe_log("routine", "%s: no control there, not kept",
              action.action.String());
      fRecent.clear();       // a routine without it would not work
      return;
    }
  } else {
    step.target = action.target;
    if (MoeMemory::LooksSecret(step.target))
      return;
  }
  bigtime_t now = system_time();
  // A task is what was done in the last minutes
  while (!fRecent.empty() && now - fRecent.front().first > 600000000)
    fRecent.erase(fRecent.begin());
  fRecent.push_back(std::make_pair(now, step));
  while ((int32)fRecent.size() > MoeRoutines::kMaxSteps)
    fRecent.erase(fRecent.begin());
}


// save_routine, routine and forget_routine; false if not one of them
bool
MoeGeminiClient::_Routine(const Action& action, BString& answer)
{
  if (action.action == "save_routine") {
    std::vector<MoeRoutines::Step> steps;
    bigtime_t now = system_time();
    for (size_t i = 0; i < fRecent.size(); i++) {
      if (now - fRecent[i].first < 600000000)
        steps.push_back(fRecent[i].second);
    }
    BString result;
    if (steps.empty()) {
      answer = B_TRANSLATE("I have done nothing in the last minutes that "
                           "I can do again.");
    } else if (MoeRoutines::Save(action.target, steps, result)) {
      answer.SetToFormat(B_TRANSLATE("Saved: ask me for \"%s\" and I'll "
                                     "do it again."),
                         action.target.String());
      fRecent.clear();
    } else
      answer = B_TRANSLATE("Sorry, I could not do that.");
    moe_log("routine", "save %s: %s", action.target.String(),
            result.String());
    return true;
  }
  if (action.action == "forget_routine") {
    BString result;
    if (!MoeRoutines::Forget(action.target, result)) {
      answer.SetToFormat(B_TRANSLATE("I don't know a routine called "
                                     "\"%s\"."), action.target.String());
    }
    moe_log("routine", "forget %s: %s", action.target.String(),
            result.String());
    return true;
  }
  if (action.action == "routine") {
    _RunRoutine(action.target, answer);
    return true;
  }
  return false;
}


// Does a routine again, each click found by its label on the screen as
// it is now: one control only, and none that deletes or sends; else Moe
// stops and says where
bool
MoeGeminiClient::_RunRoutine(const BString& name, BString& answer)
{
  std::vector<MoeRoutines::Step> steps;
  if (!MoeRoutines::Load(name, steps)) {
    answer.SetToFormat(B_TRANSLATE("I don't know a routine called "
                                   "\"%s\"."), name.String());
    return false;
  }
  moe_log("routine", "%s: %d steps", name.String(), (int)steps.size());
  for (size_t i = 0; i < steps.size(); i++) {
    if (atomic_get(&sCancel) != 0)
      return false;
    const MoeRoutines::Step& step = steps[i];
    BString before = _ActiveWindow();
    bool done;
    if (step.action.EndsWith("click")) {
      MoeScreenText::Describe(600000);
      BString found;
      int32 matches = 0;
      const char* kinds[] = { "c", "m" };
      for (int32 k = 0; k < 2; k++) {
        for (int32 n = 1; ; n++) {
          BString id;
          id.SetToFormat("%s%d", kinds[k], (int)n);
          MoeScreenText::Item item;
          if (!MoeScreenText::Find(id, &item))
            break;
          if (item.label.ICompare(step.label) == 0) {
            matches++;
            found = id;
          }
        }
      }
      if (matches != 1) {
        moe_log("routine", "step %d: %d controls \"%s\"", (int)i + 1,
                (int)matches, step.label.String());
        answer.SetToFormat(B_TRANSLATE("I stopped at step %d: I cannot "
                                       "find \"%s\" on the screen."),
                           (int)i + 1, step.label.String());
        return false;
      }
      if (MoeScreenText::IsDangerous(step.label)) {
        answer.SetToFormat(B_TRANSLATE("I stopped before \"%s\": ask me "
                                       "to press it if you want."),
                           step.label.String());
        return false;
      }
      done = fGuide->Act(step.action, found, false, 0, 0, 0, 0,
                         step.label, false);
    } else {
      done = fGuide->Act(step.action, step.target, false, 0, 0, 0, 0,
                         BString(), false);
    }
    moe_log("routine", "step %d %s %s%s: %s", (int)i + 1,
            step.action.String(), step.target.String(),
            step.label.String(), done ? "done" : "failed");
    if (!done) {
      answer.SetToFormat(B_TRANSLATE("I stopped at step %d: it did not "
                                     "work."), (int)i + 1);
      return false;
    }
    _WaitForWindow(before, step.action == "open_app" ? 4000000 : 700000);
  }
  answer = B_TRANSLATE("Done.");
  return true;
}


// A sum of the pixels of a part of the screen, to tell whether it
// changed; not the pixels of Moe's own windows, that move and blink.
// 0 if it could not be read
static uint32
_RegionSum(BRect area)
{
  std::vector<BRect> own;
  for (int32 i = 0; be_app != NULL && i < be_app->CountWindows(); i++) {
    BWindow* window = be_app->WindowAt(i);
    if (window == NULL || window->LockWithTimeout(50000) != B_OK)
      continue;
    if (!window->IsHidden())
      own.push_back(window->Frame().InsetByCopy(-2, -2));
    window->UnlockLooper();
  }
  BBitmap* shot = NULL;
  if (BScreen().GetBitmap(&shot, false, &area) != B_OK || shot == NULL) {
    delete shot;
    return 0;
  }
  uint32 sum = 2166136261u;                     // FNV-1a
  const uint8* bits = (const uint8*)shot->Bits();
  int32 rowBytes = shot->BytesPerRow();
  int32 width = shot->Bounds().IntegerWidth() + 1;
  int32 height = shot->Bounds().IntegerHeight() + 1;
  for (int32 y = 0; y < height; y++) {
    const uint32* row = (const uint32*)(bits + y * rowBytes);
    for (int32 x = 0; x < width; x++) {
      BPoint point(area.left + x, area.top + y);
      bool mine = false;
      for (size_t w = 0; w < own.size() && !mine; w++)
        mine = own[w].Contains(point);
      uint32 pixel = mine ? 0 : (row[x] & 0x00ffffff);
      sum = (sum ^ pixel) * 16777619u;
    }
  }
  delete shot;
  return sum == 0 ? 1 : sum;
}


// Before a click: the part of the screen around it, and the window in
// front. After it, _Outcome() tells whether anything changed there
void
MoeGeminiClient::_LookBefore(const Action& action)
{
  fLookWhat = "";
  fLookSum = 0;
  fLookLabel = "";
  bool click = action.action == "click" || action.action == "double_click"
    || action.action == "right_click";
  if (click) {
    MoeScreenText::Item item;
    if (!action.hasPoint || MoeScreenText::Find(action.target, &item))
      fLookLabel = action.label;
    else {
      fLookLabel = fGuide->ControlAt(action.x, action.y, action.width,
                                     action.height);
    }
  }
  if (!click && action.action != "open_app")
    return;
  fLookWindow = _ActiveWindow();
  fLookWhat << action.action << " " << action.target;
  if (action.label.Length() > 0)
    fLookWhat << " (" << action.label << ")";
  fLookAt = system_time();
  if (!click)
    return;
  BPoint point;
  MoeScreenText::Item item;
  if (action.hasPoint)
    point = fGuide->ScreenPoint(action.x, action.y, action.width,
                                action.height);
  else if (MoeScreenText::Find(action.target, &item)
           && item.frame.IsValid()) {
    point.x = (item.frame.left + item.frame.right) / 2;
    point.y = (item.frame.top + item.frame.bottom) / 2;
  } else
    return;
  // The mouse there first: a control under it looks different, and that
  // is not what the click did
  fGuide->MoveMouse(point);
  snooze(150000);
  BRect screen = BScreen().Frame();
  fLookArea.Set(point.x - 80, point.y - 60, point.x + 80, point.y + 60);
  fLookArea = fLookArea & screen;
  if (fLookArea.IsValid())
    fLookSum = _RegionSum(fLookArea);
  if (fLookSum == 0)
    moe_log("check", "cannot read the screen around %.0f,%.0f", point.x,
            point.y);
}


// Whether the last click or program changed the screen, as in
// DeskDive's checks: the window in front, or the pixels around the
// click. Empty if it cannot tell; the model is told at its next step
BString
MoeGeminiClient::_Outcome(void)
{
  if (fLookWhat.Length() == 0)
    return BString();
  BString what(fLookWhat);
  fLookWhat = "";
  // What the click opens needs a moment to be drawn
  bigtime_t waited = system_time() - fLookAt;
  if (waited < 700000)
    snooze(700000 - waited);
  if (_ActiveWindow() != fLookWindow) {
    moe_log("check", "%s: another window in front", what.String());
    return "the window in front changed";
  }
  if (fLookSum == 0)
    return what.StartsWith("open_app") ? "no new window came to the front"
                                       : BString();
  uint32 after = _RegionSum(fLookArea);
  if (after == 0)
    return BString();
  if (after != fLookSum) {
    moe_log("check", "%s: the screen around it changed", what.String());
    return "the screen around it changed";
  }
  moe_log("check", "%s: nothing changed around it", what.String());
  fNoChange = what;
  return "nothing changed on the screen around it: it may not have worked";
}


// What cannot be undone is done only after a spoken yes: commands and
// buttons that delete, close, quit, save or move, closing a window, the
// shortcuts to close or quit, and Enter in the Terminal
BString
MoeGeminiClient::_ConfirmQuestion(const Action& action)
{
  BString line;
  MoeScreenText::Item item;
  if (action.action != "switch_to"
      && MoeScreenText::Find(action.target, &item)
      && MoeScreenText::IsDangerous(item.label)) {
    line.SetToFormat(B_TRANSLATE("Shall I choose \"%s\"? Say yes or "
                                 "no."), item.label.String());
    return line;
  }
  // A click on a point of the screenshot: the control there, now
  if ((action.action == "click" || action.action == "double_click")
      && action.hasPoint && !MoeScreenText::Find(action.target, &item)) {
    BString label = fGuide->ControlAt(action.x, action.y, action.width,
                                      action.height);
    if (MoeScreenText::IsDangerous(label)) {
      line.SetToFormat(B_TRANSLATE("Shall I choose \"%s\"? Say yes or "
                                   "no."), label.String());
      return line;
    }
  }
  if (MoeSystemTools::NeedsYes(action.action, action.target)) {
    if (action.action == "open") {
      line.SetToFormat(B_TRANSLATE("Shall I start the program \"%s\"? Say "
                                   "yes or no."), action.target.String());
    } else {
      line.SetToFormat(B_TRANSLATE("Shall I run the command \"%s\"? Say "
                                   "yes or no."), action.target.String());
    }
    return line;
  }
  BString app, window;
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  if (watcher->IsActive()) {
    app = watcher->CurrentApp();
    window = watcher->CurrentWin();
  }
  watcher->Unlock();
  app.ToLower();
  if (action.action == "close_window") {
    line.SetToFormat(B_TRANSLATE("Shall I close the window \"%s\"? Say "
                                 "yes or no."), window.String());
    return line;
  }
  BString keys(action.target);
  keys.ToLower();
  keys.RemoveAll(" ");
  bool enter = action.action == "key"
    && (keys == "enter" || keys == "return");
  bool terminal = app == "application/x-vnd.haiku-terminal";
  // Quit, close, save; in Tracker, to the Trash
  if (action.action == "key"
      && (keys == "alt+q" || keys == "alt+w" || keys == "alt+s"
          || (app == "application/x-vnd.be-trak"
              && (keys == "delete" || keys == "del" || keys == "alt+t"
                  || keys == "alt+delete")))) {
    line.SetToFormat(B_TRANSLATE("Shall I press %s? Say yes or no."),
                     action.target.String());
    return line;
  }
  if (terminal && (enter || ((action.action == "type"
                              || action.action == "append")
                             && action.target.FindFirst('\n') >= 0))) {
    BString command(enter ? fTyped : action.target);
    command.RemoveAll("\n");
    command.Trim();
    if (command.Length() == 0) {
      return B_TRANSLATE("Shall I run the command in the Terminal? Say "
                         "yes or no.");
    }
    line.SetToFormat(B_TRANSLATE("Shall I run \"%s\" in the Terminal? Say "
                                 "yes or no."), command.String());
    return line;
  }
  // Enter or space may press the default or focused button: the front
  // window as it is now
  if (!terminal && action.action == "key" && (enter || keys == "space"))
    MoeScreenText::Describe(400000);
  BString button = MoeScreenText::DangerousControl();
  if (!terminal && button.Length() > 0 && action.action == "key"
      && (enter || keys == "space")) {
    line.SetToFormat(B_TRANSLATE("Shall I press %s? In this window there "
      "is \"%s\". Say yes or no."), action.target.String(),
      button.String());
    return line;
  }
  return BString();
}


// Keeps an action for the user's yes, and points at its place meanwhile
void
MoeGeminiClient::_AskConfirm(const Action& action)
{
  fConfirm = action;
  fConfirmAt = system_time();
  fConfirmAbout = "";
  if (action.hasPoint && action.width > 0 && action.height > 0) {
    if (action.action == "click" || action.action == "double_click")
      fConfirmAbout = fGuide->ControlAt(action.x, action.y, action.width,
                                        action.height);
    BString args;
    args.SetToFormat("{\"x\":%.0f,\"y\":%.0f}",
                     action.x / 1000 * action.width,
                     action.y / 1000 * action.height);
    bool failed;
    fGuide->Call(MoeGuideTools::kPointAtName, args, &failed);
  }
}


bool
MoeGeminiClient::_AnswerConfirm(const BString& heard, BString& answer)
{
  if (fConfirm.action.Length() == 0)
    return false;
  Action action = fConfirm;
  fConfirm.action = "";
  // A yes long after the question is not for it
  if (system_time() - fConfirmAt > kConfirmTime) {
    moe_log("action", "%s %s dropped: no answer in time",
            action.action.String(), action.target.String());
    return false;
  }
  int verdict = moe_yes_or_no(heard);
  if (verdict == 0) {
    moe_log("action", "%s %s dropped: a new request",
            action.action.String(), action.target.String());
    return false;
  }
  if (verdict < 0) {
    moe_log("action", "%s %s: the user said no", action.action.String(),
            action.target.String());
    answer = B_TRANSLATE("All right, I'll leave it.");
    return true;
  }
  moe_log("action", "%s %s: the user said yes", action.action.String(),
          action.target.String());
  // The place asked about must still hold the same control
  if (fConfirmAbout.Length() > 0
      && fGuide->ControlAt(action.x, action.y, action.width, action.height)
         != fConfirmAbout) {
    moe_log("action", "\"%s\" is no longer there: not done",
            fConfirmAbout.String());
    answer = B_TRANSLATE("Sorry, I could not do that.");
    return true;
  }
  action.confirmed = true;
  fToRun = action;
  answer = B_TRANSLATE("All right, I'm doing it.");
  return true;
}


void
MoeGeminiClient::Cancel(void)
{
  atomic_set(&sCancel, 1);
}


// The answer, and whether to listen again at once after it: while the
// user dictates
void
MoeGeminiClient::_Reply(BMessenger replyTo, const BString& text,
                        const BString& heard)
{
  BMessage reply(MOE_VOICE_REPLY);
  reply.AddString("text", text);
  reply.AddString("heard", heard);
  if (fListenAgain || fToRun.action == "dictate")
    reply.AddBool("listen_again", true);
  fListenAgain = false;
  replyTo.SendMessage(&reply);
}


void
MoeGeminiClient::_SayAloud(const BString& text, BMessenger replyTo)
{
  _LoadSettings();
  BMessage reply(MOE_VOICE_REPLY);
  reply.AddString("text", text);
  replyTo.SendMessage(&reply);
  if (fBackend == "local")
    _SpeakLocal(text, replyTo);
  else if (fApiKey.Length() > 0)
    _Speak(text, replyTo);
  else {
    BMessage audio(MOE_VOICE_AUDIO);
    replyTo.SendMessage(&audio);
  }
}


static bool
_HasWord(const BString& text, const char* const* words)
{
  for (int i = 0; words[i] != NULL; i++) {
    if (text.IFindFirst(words[i]) >= 0)
      return true;
  }
  return false;
}


// The words for a new line or paragraph, as said: "a capo" -> "\n"
static void
_DictatedBreaks(BString& text)
{
  static const struct { const char* said; const char* typed; } kBreaks[] = {
    { "nuovo paragrafo", "\n\n" }, { "new paragraph", "\n\n" },
    { "punto a capo", ".\n" }, { "a capo", "\n" }, { "nuova riga", "\n" },
    { "new line", "\n" }, { NULL, NULL } };
  for (int i = 0; kBreaks[i].said != NULL; i++) {
    int32 at;
    while ((at = text.IFindFirst(kBreaks[i].said)) >= 0) {
      int32 end = at + strlen(kBreaks[i].said);
      // The punctuation the speech to text put around the words goes
      while (at > 0 && (text[at - 1] == ' ' || text[at - 1] == ','))
        at--;
      while (end < text.Length() && strchr(" ,.;:!", text[end]) != NULL)
        end++;
      text.Remove(at, end - at);
      text.Insert(kBreaks[i].typed, at);
    }
  }
}


// "start dictation", "voglio dettare", not "what is dictation?"
static bool
_AsksDictation(const BString& heard)
{
  static const char* kDictation[] = { "dettatura", "dictation", NULL };
  static const char* kStartVerb[] = { "inizia", "avvia", "attiva",
    "comincia", "fammi", "start", "begin", NULL };
  static const char* kStart[] = { "dettare", "scrivi quello che dico",
    "scrivi ciò che dico", "write what i say", NULL };
  return heard.CountChars() <= 60 && (_HasWord(heard, kStart)
    || (_HasWord(heard, kDictation) && _HasWord(heard, kStartVerb)));
}


// While dictating, what the user says is typed; the words for dictation
// end it. Also starts it, without the model, when asked in so many words
// and the actions are on.
bool
MoeGeminiClient::_Dictation(const BString& heard, BString& answer)
{
  static const char* kDictation[] = { "dettatura", "dictation", NULL };
  static const char* kStop[] = { "stop", "basta", "fine", "finito",
    "termina", NULL };
  if (fDictating && system_time() - fDictatedAt > kDictationPause) {
    moe_log("dictate", "over: nothing for a while");
    fDictating = false;
  }
  if (!fDictating) {
    if (fActions != "yes" || !_AsksDictation(heard))
      return false;
    fToRun.action = "dictate";
    fToRun.target = "";
    fToRun.hasPoint = false;
    fToRun.confirmed = false;
    fToRun.label = "";
    answer = B_TRANSLATE("Dictation: speak and I will write. Say \"stop "
                         "dictation\" when you are done.");
    return true;
  }
  // The words for dictation, or a short stop: "basta", "stop."
  if (_HasWord(heard, kDictation) || fActions != "yes"
      || (heard.CountChars() <= 12 && _HasWord(heard, kStop))) {
    fDictating = false;
    moe_log("dictate", "stopped");
    answer = B_TRANSLATE("Dictation finished.");
    return true;
  }
  BString text(heard);
  text.Trim();
  _DictatedBreaks(text);
  // In the Terminal a new line would run what was dictated: never
  app_info front;
  if (be_roster->GetActiveAppInfo(&front) == B_OK
      && strcasecmp(front.signature, "application/x-vnd.haiku-terminal")
         == 0) {
    text.ReplaceAll("\n", " ");
  }
  if (text.Length() == 0)
    return false;
  if (!fDictatedLine && text[0] != '\n')
    text.Prepend(" ");
  fDictatedLine = text.EndsWith("\n");
  fToRun.action = "type";
  fToRun.target = text;
  fToRun.hasPoint = false;
  fToRun.confirmed = false;
  fToRun.label = "";
  fTyped = text;
  fDictatedAt = system_time();
  fListenAgain = true;
  answer = text;
  answer.Trim();
  moe_log("dictate", "%d characters", (int)text.CountChars());
  return true;
}


// While dictating with Gemini: only the words, no screenshot
void
MoeGeminiClient::_DictateGemini(const void* pcm, size_t size,
                                BMessenger replyTo)
{
  BString audio;
  {
    BMallocIO wav;
    moe_make_wav((const int16*)pcm, size / 2, MoeVoiceRecorder::kRate, 1,
                 wav);
    moe_base64_encode(wav.Buffer(), wav.BufferLength(), audio);
  }
  BString body("{\"systemInstruction\":{\"parts\":[{\"text\":\"");
  body << MoeJsonHelper::Escape(kDictationPrompt)
       << "\"}]},\"contents\":[{\"role\":\"user\",\"parts\":[{\"inlineData\":"
          "{\"mimeType\":\"audio/wav\",\"data\":\"" << audio << "\"}}]}],"
          "\"generationConfig\":{\"maxOutputTokens\":1024,"
          "\"responseMimeType\":\"application/json\","
          "\"responseJsonSchema\":{\"type\":\"object\",\"properties\":"
          "{\"heard\":{\"type\":\"string\"}},\"required\":[\"heard\"]},"
          "\"thinkingConfig\":{\"thinkingLevel\":\"LOW\"}}}";
  audio = "";
  int32 status = 0;
  BString response;
  for (int32 n = 0; n < fModels.CountStrings()
       && atomic_get(&sCancel) == 0; n++) {
    BString model = fModels.StringAt(n);
    if (fUsedUp.HasString(model) || _IsPaused(model))
      continue;
    response = _Post(model.String(), body, &status, fWait);
    moe_log("dictate", "%s: HTTP %" B_PRId32, model.String(), status);
    if (status == 200)
      break;
    if (status == 429) {
      fUsedUp.Add(model);
      _SaveUsedUp();
    }
  }
  if (status != 200) {
    _SendError(replyTo, _ApiError(response, status).String());
    return;
  }
  BStringList candidates, parts;
  MoeJsonHelper::SplitObjects(_Member(response, "candidates"), candidates);
  BString content = candidates.CountStrings() > 0
    ? _Member(candidates.StringAt(0), "content") : BString();
  MoeJsonHelper::SplitObjects(_Member(content, "parts"), parts);
  BString json;
  for (int32 i = 0; i < parts.CountStrings(); i++) {
    if (_Member(parts.StringAt(i), "thought") != "true")
      json << _MemberString(parts.StringAt(i), "text");
  }
  BString heard = _MemberString(json, "heard");
  heard.Trim();
  BString answer;
  if (heard.Length() == 0 || !_Dictation(heard, answer)) {
    _SendError(replyTo, B_TRANSLATE("I didn't hear anything."));
    return;
  }
  bool typing = _TypeDictated(answer);
  _Reply(replyTo, answer, heard);
  _RunAction();
  if (typing) {
    BMessage silent(MOE_VOICE_AUDIO);
    replyTo.SendMessage(&silent);
  } else {
    _Speak(answer, replyTo);
  }
}


// Volume, copy and reminders take no time: done before the answer, so
// that it does not say "done" when they failed
void
MoeGeminiClient::_QuickActionFirst(BString& answer)
{
  BString action(fToRun.action);
  if (action == "check") {
    fToRun.action = "";
    answer = _SelfCheck();
    return;
  }
  if (action.EndsWith("routine")) {
    Action routine = fToRun;
    fToRun.action = "";
    BString said(answer);
    answer = "";
    _Routine(routine, answer);
    if (answer.Length() == 0)
      answer = said;
    return;
  }
  if (!MoeSystemTools::IsTool(action) || MoeSystemTools::GivesResult(action)
      || action == "open")
    return;
  if (_RunAction())
    return;
  if (action == "remember" && fResult == "secret") {
    answer = B_TRANSLATE("I don't keep passwords or codes: better not to "
                         "say them aloud.");
  } else if (action == "unlearn") {
    answer = B_TRANSLATE("I don't remember anything like that.");
  } else if (action == "remind") {
    answer = B_TRANSLATE("Sorry, I did not understand when. Say for "
                         "example \"in 20 minutes\" or \"at 15:30\".");
  } else if (action == "forget") {
    answer = B_TRANSLATE("I found no reminder like that.");
  } else {
    answer = B_TRANSLATE("Sorry, I could not do that.");
  }
}


// The name of the program in front, for the notes about it
BString
MoeGeminiClient::_FrontAppName(void)
{
  BString name;
  MoeActiveWindowWatcher* watcher = MoeActiveWindowWatcher::Watcher();
  watcher->Lock();
  if (watcher->IsActive())
    name = watcher->CurrentAppName();
  watcher->Unlock();
  return name;
}


// "Moe, are you all right?": the microphone, Pippo, the model and the
// voice, in a few words to say aloud
BString
MoeGeminiClient::_SelfCheck(void)
{
  BString report;
  BMediaRoster* roster = BMediaRoster::Roster();
  media_node input;
  bool microphone = roster != NULL && roster->GetAudioInput(&input) == B_OK;
  if (microphone)
    roster->ReleaseNode(input);
  report << (microphone ? B_TRANSLATE("Microphone: ok.")
                        : B_TRANSLATE("Microphone: not found."));

  bool isError = true;
  fGuide->Call("get_screen_info", "{}", &isError);
  report << " " << (isError
    ? B_TRANSLATE("Screen and mouse: Pippo is not answering.")
    : B_TRANSLATE("Screen and mouse: ok."));

  BString model(fBackend == "local" ? fStepModel : fLastGood);
  if (model.Length() > 0) {
    BString line;
    line.SetToFormat(B_TRANSLATE("Model: %s."), model.String());
    report << " " << line;
  }

  if (fBackend != "local") {
    bool voiceLeft = false;
    for (int32 i = 0; kTtsModels[i] != NULL; i++) {
      if (!fUsedUp.HasString(kTtsModels[i]))
        voiceLeft = true;
    }
    if (voiceLeft)
      report << " " << B_TRANSLATE("Voice: Gemini.");
    else if (access("/boot/home/config/non-packaged/bin/espeak-ng", X_OK) == 0
             || access("/boot/system/bin/espeak-ng", X_OK) == 0) {
      report << " " << B_TRANSLATE("Voice: Gemini's is used up for today, "
                                   "I use the computer's.");
    } else
      report << " " << B_TRANSLATE("Voice: Gemini's is used up for today.");
  }
  moe_log("check", "%s", report.String());
  return report;
}


// Where Moe's own windows are, in 0..1000 of the screen: they are in the
// screenshot, but are not the user's
BString
MoeGeminiClient::_OwnWindows(void)
{
  BRect screen = BScreen().Frame();
  if (!screen.IsValid() || be_app == NULL)
    return BString();
  std::vector<BRect> places;
  for (int32 i = 0; BWindow* window = be_app->WindowAt(i); i++) {
    if (window->LockWithTimeout(50000) != B_OK)
      continue;
    BRect frame = window->Frame();
    bool shown = !window->IsHidden() && !window->IsMinimized()
      && strcmp(window->Title(), "Moe marker") != 0;
    window->UnlockLooper();
    frame = frame & screen;
    if (!shown || !frame.IsValid())
      continue;
    // Windows that touch become one place: the mascot is in slices
    bool merged = false;
    for (size_t p = 0; p < places.size() && !merged; p++) {
      if (places[p].InsetByCopy(-4, -4).Intersects(frame)) {
        places[p] = places[p] | frame;
        merged = true;
      }
    }
    if (!merged)
      places.push_back(frame);
  }
  if (places.empty())
    return BString();
  BString text("\n[Moe's own windows, the mascot and its balloon, are in "
               "the screenshot at");
  for (size_t p = 0; p < places.size() && p < 4; p++) {
    BRect r = places[p];
    text << (p > 0 ? ";" : "")
         << " x " << (int)((r.left - screen.left) * 1000 / screen.Width())
         << "-" << (int)((r.right - screen.left) * 1000 / screen.Width())
         << " y " << (int)((r.top - screen.top) * 1000 / screen.Height())
         << "-" << (int)((r.bottom - screen.top) * 1000 / screen.Height());
  }
  text << " (of 1000): they are not the user's, never click there.]";
  return text;
}


// This computer, or one of the home network: 10/8, 172.16/12,
// 192.168/16, 169.254/16; for IPv6 ::1, fe80::/10 and fc00::/7
bool
MoeGeminiClient::_IsHomeAddress(const struct sockaddr* address)
{
  if (address->sa_family == AF_INET) {
    uint32 ip = ntohl(((const struct sockaddr_in*)address)->sin_addr.s_addr);
    uint8 a = ip >> 24, b = (ip >> 16) & 0xff;
    return a == 127 || a == 10 || (a == 172 && b >= 16 && b <= 31)
      || (a == 192 && b == 168) || (a == 169 && b == 254);
  }
  if (address->sa_family == AF_INET6) {
    const uint8* ip
      = ((const struct sockaddr_in6*)address)->sin6_addr.s6_addr;
    static const uint8 kLoopback[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                         0, 0, 0, 0, 1 };
    return memcmp(ip, kLoopback, 16) == 0
      || (ip[0] == 0xfe && (ip[1] & 0xc0) == 0x80) || (ip[0] & 0xfe) == 0xfc;
  }
  return false;
}


// Types the dictated words before the answer is shown: when they could
// not be typed, the answer says so and the dictation stops
bool
MoeGeminiClient::_TypeDictated(BString& answer)
{
  if (fToRun.action != "type")
    return false;
  if (_RunAction())
    return true;
  fDictating = false;
  fListenAgain = false;
  answer = B_TRANSLATE("I could not type it: dictation stopped.");
  return false;
}
