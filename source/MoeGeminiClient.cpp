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

#include <cstdio>
#include <cstdlib>
#include <cstring>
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
#include <List.h>
#include <OS.h>
#include <Url.h>
#include "MoeDefs.h"
#include "MoeDebugLog.h"
#include "MoeActiveWindowWatcher.h"
#include "MoeAudio.h"
#include "MoeGuideTools.h"
#include "MoeJsonHelper.h"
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
  "gemini-2.5-flash-lite", NULL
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
static const bigtime_t kRequestTimeout = 12000000;
static const int32 kTimedOut = -1;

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
  "false. You cannot click, type or "
  "change anything: guide the user one step at a time.";

static const char* kAnswerSchema =
  "{\"type\":\"object\",\"properties\":{"
  "\"heard\":{\"type\":\"string\"},"
  "\"say\":{\"type\":\"string\"},"
  "\"point\":{\"type\":\"boolean\"},"
  "\"x\":{\"type\":\"number\"},"
  "\"y\":{\"type\":\"number\"}},"
  "\"required\":[\"heard\",\"say\",\"point\"]}";


static MoeGeminiClient* sClient = NULL;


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
  return _ReadSetting("gemini_api_key").Length() > 0;
}


MoeGeminiClient::MoeGeminiClient(void)
  : BLooper("MoeGeminiClient"),
    fHttpSession(new BHttpSession()),
    fGuide(new MoeGuideTools()),
    fModelIndex(0)
{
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
      const void* pcm;
      ssize_t size;
      BMessenger replyTo;
      if (msg->FindData("pcm", B_RAW_TYPE, &pcm, &size) != B_OK
          || msg->FindMessenger("reply_to", &replyTo) != B_OK)
        break;
      _Ask(pcm, size, replyTo);
      break;
    }

    case MOE_CHAT_CLEAR:
      fHistory.clear();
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


BString
MoeGeminiClient::_Post(const char* model, const BString& body,
                       int32* status, bigtime_t timeout)
{
  *status = 0;
  try {
    BString url(kApiBase);
    url << model << ":generateContent";
    BHttpRequest request(BUrl(url.String(), true));
    request.SetMethod(BHttpMethod(BHttpMethod::Post));
    request.SetTimeout(timeout);

    BHttpFields fields;
    fields.AddField("x-goog-api-key", fApiKey.String());
    fields.AddField("content-type", "application/json");
    request.SetFields(fields);

    auto data = std::make_unique<BMallocIO>();
    data->Write(body.String(), body.Length());
    data->Seek(0, SEEK_SET);
    request.SetRequestBody(std::move(data), "application/json",
                           body.Length());

    // Wait for the answer, but not beyond the timeout: the request's own
    // timeout does not cover a server that is slow to answer
    BHttpResult result = fHttpSession->Execute(std::move(request));
    bigtime_t deadline = system_time() + timeout;
    while (!result.HasBody()) {
      if (system_time() > deadline) {
        fHttpSession->Cancel(result);
        *status = kTimedOut;
        return BString();
      }
      snooze(50000);
    }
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


void
MoeGeminiClient::_Ask(const void* pcm, size_t size, BMessenger replyTo)
{
  bigtime_t start = system_time();
  _LoadSettings();
  if (fApiKey.Length() == 0) {
    _SendError(replyTo, B_TRANSLATE("No Gemini API key: save it in "
      "~/config/settings/Moe-AI/gemini_api_key"));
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

  // One request: the voice and the screen together, and one answer
  // with what to say and where to point
  bool isError;
  BString shot = fGuide->Call("screenshot", "{\"max_size\":1024}",
                              &isError);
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
  body << MoeJsonHelper::Escape(kVoicePrompt) << "\"}]},\"contents\":"
       << _Contents(current)
       << ",\"generationConfig\":{\"maxOutputTokens\":2048,"
          "\"responseMimeType\":\"application/json\","
          "\"responseJsonSchema\":" << kAnswerSchema << ","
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
  for (int32 n = 0; n < order.CountStrings(); n++) {
    model = order.StringAt(n);
    if (fUsedUp.HasString(model) || _IsPaused(model))
      continue;
    bigtime_t sent = system_time();
    response = _Post(model.String(), body, &status, kRequestTimeout);
    if (status == kTimedOut)
      moe_log("gemini", "%s: no answer in %.1f s, next model",
              model.String(), _Seconds(sent));
    else
      moe_log("gemini", "%s: HTTP %" B_PRId32 " in %.1f s%s",
              model.String(), status, _Seconds(sent),
              status == 429 ? " (daily quota used up)"
              : status == 503 ? " (overloaded)" : "");
    if (status == 200) {
      fLastGood = model;
      break;
    }
    if (status == 429) {
      fUsedUp.Add(model);                          // used up for today
      _SaveUsedUp();
    } else if (status == kTimedOut || status == 0 || status >= 500) {
      _Pause(model);                               // overloaded or slow
    } else {
      break;                                       // a real error
    }
  }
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

  moe_log("gemini", "answer after %.1f s (screenshot %.1f s, %s)",
          _Seconds(start), shotTime, model.String());
  moe_log("gemini", "heard: %s", heard.String());
  moe_log("gemini", "says: %s", answer.String());

  // The history keeps only the words: no audio, no images
  std::vector<Turn> kept(2);
  kept[0].model = false;
  BString keptQuestion(context);
  keptQuestion << "\n[Voice question] "
               << (heard.Length() > 0 ? heard.String() : "(not transcribed)");
  kept[0].parts << "{\"text\":\""
                << MoeJsonHelper::Escape(keptQuestion.String()) << "\"}";
  kept[1].model = true;
  kept[1].parts << "{\"text\":\"" << MoeJsonHelper::Escape(json.String())
                << "\"}";
  fHistory.push_back(kept);
  while (fHistory.size() > kMaxQuestions)
    fHistory.erase(fHistory.begin());

  BMessage reply(MOE_VOICE_REPLY);
  reply.AddString("text", answer);
  reply.AddString("heard", heard);
  replyTo.SendMessage(&reply);

  bigtime_t ttsStart = system_time();
  _Speak(answer, replyTo);
  moe_log("gemini", "voice ready after %.1f s more", _Seconds(ttsStart));
}


void
MoeGeminiClient::_Speak(const BString& text, BMessenger replyTo)
{
  BMessage audio(MOE_VOICE_AUDIO);
  if (text.Length() == 0) {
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
  for (int32 i = 0; kTtsModels[i] != NULL; i++) {
    BString model(kTtsModels[i]);
    if (fUsedUp.HasString(model) || _IsPaused(model))
      continue;
    bigtime_t start = system_time();
    response = _Post(model.String(), body, &status, 15000000);
    moe_log("tts", "%s: HTTP %" B_PRId32 " in %.1f s", model.String(),
            status, (system_time() - start) / 1000000.0);
    if (status == 200)
      break;
    if (status == 429) {
      fUsedUp.Add(model);
      _SaveUsedUp();
    } else if (status == kTimedOut || status == 0 || status >= 500) {
      _Pause(model);
    } else {
      break;
    }
  }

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
    if (mime.StartsWith("audio/L16") || mime.StartsWith("audio/pcm")) {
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
  }
  replyTo.SendMessage(&audio);
}
